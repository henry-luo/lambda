# GLB and VRM — implementation plan

**Status:** implementation started, 2026-12-02; milestones remain open unless
their gates pass. **Design:** [Radiant_Design_GLB_VRM.md](../radiant/Radiant_Design_GLB_VRM.md).
**Goal:** consolidate the Lambda-facing GLB workflow in `lambda.scene.glb`,
extend lambda-input's GLB exporter, and implement VRM loading, viewing,
animation and export in `lambda.scene.vrm` on the shared GLB foundation.

**Formal linkage:** shipped package paths and Lambda Script implementation are
governed by **D9.3.4** and **D9.3.6v2**. Native input, native formatters,
resource acquisition and Radiant rendering have separate owners under
**D9.1.1v4**, **D9.1.2v2**, **D9.1.3v2** and **D9.5.6v2**. Input-owned values
follow **D5.1.3**; pure functions follow **S12.1.1v5**. This plan applies
existing rulings; proposals that need a new or changed ruling must go through
the formal-spec and design-document process before implementation.

## Current checkpoint

- **2026-12-03 color editor in progress:** the viewer now has RGB factor
  controls and expression-aware projected updates. A basic edit/undo smoke
  passes (`color-stop-smoke.log`), as does the existing numeric editor replay
  (`color-stop-view.log`); 13 GLB/VRM package scripts pass in all three tiers
  (`commit-package-{auto,jit,interp}.log`). This change needs dedicated regression coverage for
  active expressions, all color fields, save/reopen and
  fresh aggregate gates before it can be claimed complete. The aggregate
  results below predate this edit (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 reverse spring conversion:** a bounded 1.0 profile maps direct
  chains with uniform active-joint settings to 0.x root groups, and maps
  sphere collider groups attached to one node. The 0.x traversal additionally
  simulates the leaf terminal; it is reported and the converter rejects
  terminals referenced by humanoid roles, skins, animation or colliders.
  Branches, unequal settings, capsules, ungrouped colliders and opaque fields
  are refused. A required `VRMC_springBone` becomes required legacy `VRM`.
  Converted single-joint/collider and multi-joint fixtures pass the official
  0.x schema; the collider output has zero Khronos errors and 26 warnings
  (`reverse-spring-{schema,gltf}.log`). three-vrm matches the source active
  joint rotations and world matrices for 30 steps in both fixtures
  (`reverse-spring-final-{three,multi-three}.log`); a native playback/reset replay
  passes four assertions (`reverse-spring-view.log`). All 13 GLB/VRM scripts
  pass in all tiers after sharing GLB animation-reference validation and
  adding malformed skin checks (`reverse-spring-stable-{auto,jit,interp}.log`),
  with matching selected source hashes. The post-change Lambda baseline passes
  5,248/5,248 (`reverse-spring-final-lambda.log`), and Scene3D passes 192
  viewer and 681 native cases (`reverse-spring-final-scene.log`), both with
  matching selected source hashes. The full Radiant baseline passes with
  8,262 passes, 295 partial and 20 skipped cases and no failures
  (`radiant-stable-gate.log`); selected rendering, input, package and Scene3D
  source and fixture hashes match (`radiant-stable-{before,after}.sha`)
  (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 legacy spring conversion:** the live 0.x spring adapter now also
  converts supported roots, settings and sphere colliders to 1.0. Source node
  indices stay stable; explicit terminal nodes, source-field replacement and
  potential simulation differences are listed in the acceptance plan. If the
  source requires VRM, the converted spring and projected MToon/texture
  extensions retain that requirement. Unknown legacy fields and unsafe
  hierarchies are refused. The converted fixtures pass the official VRM
  schemas and the multi-joint result has zero glTF errors and 25 warnings
  (`spring-conversion-schema.log`, `spring-conversion-gltf.log`). A one-joint
  fixture, both with and without an active sphere collision, matches pinned
  three-vrm joint rotations and world matrices within 1e-6 over 30 fixed steps
  (`spring-{single,collider}-three.log`); removing the collider changes the
  sampled result (`spring-collider-effect.log`). A two-joint chain diverges
  by up to 0.05644 in a matrix or quaternion component over the same steps
  (`spring-conversion-drift.log`): three-vrm 3.5.5 evaluates the explicit
  terminal against a stale child world matrix, while the 0.x loader uses an
  implicit terminal (`spring-conversion-lengths.log`). The converter reports
  this limitation; it does not claim trajectory parity. A native VRMA
  playback/reset replay passes four assertions (`spring-conversion-view.log`).
  All 13 GLB/VRM scripts pass in auto, JIT and interpreter modes with matching
  selected source hashes (`spring-package-final-{auto,jit,interp}.log`); the
  regenerated single-joint and collider outputs pass three-vrm and schemas
  (`spring-final-{single,collider,schema}.log`). The Lambda baseline passes
  5,248/5,248 (`spring-lambda-gate.log`), and Scene3D passes 192 viewer and
  681 native cases (`spring-scene-gate.log`), with matching selected source
  hashes. Reverse spring conversion remains open
  (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 reverse shared texture transforms:** UV0 MToon maps can now
  share one offset and scale when converting 1.0 to 0.x. Different transforms,
  rotation and other UV sets are refused. Known texture-transform extensions
  are admitted only in retained glTF data; opaque avatar extensions still
  block conversion. The source and converted fixture pass official schemas;
  the converted file has zero Khronos errors and 26 warnings
  (`reverse-transform-{schema,gltf}.log`). three-vrm agrees on material and
  expression factors and texture transforms; its 320×320 renders have identical
  RGB pixels at weights 0, 0.5 and 1 (`reverse-transform-{three,pixels}.log`).
  A native viewer expression/animation replay passes six assertions
  (`reverse-transform-view.log`). The known-field texture-transform check is
  shared with retained-document validation; all 13 GLB/VRM scripts pass in
  all tiers (`reverse-transform-shared-{auto,jit,interp}.log`), and the
  regenerated output passes schema and three-vrm checks
  (`reverse-transform-shared-{schema,three}.log`). An aggregate was interrupted
  to remove duplicate validation; the post-refactor Lambda baseline passes
  5,248/5,248 (`shared-lambda-gate.log`) with matching selected source hashes.
  The post-refactor Scene3D aggregate passes 192 viewer and 681 native cases
  (`shared-scene-gate.log`) with matching selected source hashes
  (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 reverse MToon textures:** untransformed UV0 base, shade, rim,
  MatCap, outline-width, UV-mask, normal and emissive texture references map
  to 0.x with their original indices; normal scale is retained. Other UV sets,
  transforms and unsupported texture properties are refused. Three focused
  scripts pass in all tiers (`reverse-texture-{auto,jit,interp}.log`). Source
  and converted files pass official schemas; the converted file has zero
  Khronos errors and 27 warnings (`reverse-texture-{schema,gltf}.log`).
  three-vrm matches material factors, texture presence/transforms and expression
  values (`reverse-texture-three.log`); a simple 320×320 render has identical
  RGB pixels at three expression weights (`reverse-texture-pixels.log`), and
  the native viewer passes five assertions (`reverse-texture-view.log`). The
  aggregates below precede this texture extension (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 reverse MToon:** untextured VRM 1.0 MToon factors with
  representable shading and zero queue offset map to 0.x properties; removed
  extension fields and approximate shading are reported. Textures, non-default
  matcap factors, nonzero queue offsets and opaque data are refused. Three
  affected scripts pass in all tiers (`reverse-toon-final-{auto,jit,interp}.log`).
  All 13 GLB/VRM package scripts pass in all three tiers
  (`reverse-toon-full-{auto,jit,interp}.log`). Both files pass official schemas
  and Khronos validation with zero errors and 26 warnings each, and three-vrm
  matches factors and expression weights (`reverse-toon-{schema,three}.log`,
  `reverse-toon-{source,converted}-gltf.log`). A simple 320×320 fixture yields
  identical RGB pixels at weights 0, 0.5 and 1, with 21,146 foreground pixels
  (`reverse-toon-pixels.log`); a native viewer replay passes five assertions
  (`reverse-toon-view-final.log`). The Lambda baseline passes 5,248/5,248
  with loopback access (`reverse-lambda-network.log`) and Scene3D passes 192
  viewer and 681 native cases (`reverse-scene-gate.log`); selected source
  hashes match before and after both runs. The initial sandboxed Lambda run
  failed network-dependent cases (`reverse-lambda-gate.log`). Textured reverse
  conversion and other extensions remain open (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 reverse material expressions:** supported VRM 1.0 color and
  texture-transform bindings map to legacy name-based bindings. Materials that
  share a name must all have the same binding; missing names, incomplete or
  differing bindings, unsupported color kinds and null transforms are refused.
  Three focused package scripts pass all tiers
  (`current-material-final-{auto,jit,interp}.log`). The source and converted
  fixtures pass their schemas and three-vrm agrees at expression weights 0,
  0.5 and 1 (`current-material-final-{schema,three}.log`); the converted file
  passes six native-viewer assertions (`current-material-view.log`). Reverse
  MToon, other extension conversion and post-change aggregates remain open
  (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 legacy MToon conversion:** supported 0.x MToon materials and
  material color/texture expression bindings now project to 1.0. The conversion
  plan enumerates replaced legacy and glTF material fields and reports the
  approximate shading projection; unsupported shaders and opaque data are
  refused. Projection also rejects dangling or non-object glTF texture indices.
  Three affected package scripts pass in all tiers
  (`version-mtoon-final-{auto,jit,interp}.log`). The saved fixture passes VRM
  schemas and glTF validation with zero errors (`version-mtoon-final-{schema,gltf}.log`),
  and three-vrm matches material factors and expression bindings at three weights
  (`version-mtoon-final-three.log`). In fixed 320×320 headless renders, all
  RGB pixels match at weights 0, 0.5 and 1, with 21,146–23,498 foreground pixels
  (`version-mtoon-final-pixels.log`, `version-mtoon-converted.png`). The native
  viewer passes six expression and animation assertions (`version-mtoon-view.log`).
  The full Scene3D gate passes 192/192 viewer and 681/681 native cases with
  matching selected source hashes (`conversion-scene-gate.log`,
  `conversion-scene-{before,after}.sha`). Reverse MToon conversion, other
  shaders and the post-conversion Lambda aggregate remain open
  (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 look-at conversion:** linear bone and expression gaze ranges,
  types and offsets convert both ways; the legacy Z offset is reversed. A
  VRM 0.x first-person record with no gaze type produces the bone default used
  by three-vrm, and the inferred or newly introduced default is reported in
  the loss plan. Before this fix the converted file dropped that default
  (`version-first-gaze-before.log`, `version-first-gaze-after.log`). Nonlinear
  legacy curves and inputs outside the 1.0 range are rejected. Three affected
  scripts pass in all tiers (`version-look-{auto,jit,interp}.log`); independent
  schemas and three-vrm comparisons cover bone and expression gaze at three
  angles and offset mapping (`version-look-{schema,three}.log`,
  `version-expression-look-{schema,three}.log`). Three-vrm's asymmetric
  vertical-pitch difference remains documented above; broader look-at and
  avatar-extension conversion remains open. All 13 GLB/VRM package scripts pass
  all tiers (`version-look-full-{auto,jit,interp}.log`), and eight affected
  viewer cases pass (`version-look-view.log`). Converted 0.x and 1.0 files also
  pass four-assertion real-viewer morph and VRMA gaze replays
  (`version-converted{0,1}-view.log`, `version-look-converted{0,1}-view.log`);
  post-change aggregate gates remain open
  (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 first-person conversion:** mesh visibility annotations now map
  in both directions. VRM 0.x mesh annotations expand to every referencing
  node; conversion to 0.x requires all instances of a mesh to have the same
  explicit flag. A legacy first-person bone must be the humanoid head. Three focused package tests pass in all
  tiers (`version-first-{auto,jit,interp}.log`). Both source and converted
  fixtures pass VRM schemas, and three-vrm confirms first/third-person layers
  for all three explicit visibility modes in both directions
  (`version-first-schema.log`, `version-first-three.log`). A head-weighted
  skin also retains the automatic first-person triangle mask in three-vrm in
  both directions (`version-first-auto-schema.log`, `version-first-auto-three.log`).
  Broader avatar-extension conversion remains open (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 current morph conversion:** supported VRM 1.0 preset and custom
  morph expressions now map to 0.x. Conversion requires identical bindings on
  every node sharing a mesh and refuses incomplete or unequal bindings,
  unmapped presets, material bindings and non-default overrides. Three affected
  scripts pass all tiers (`current-morph-conversion-{auto,jit,interp}.log`).
  Both source and converted fixtures pass the official schemas, and three-vrm
  matches preset expression weights and sampled morph geometry at three
  settings (`current-morph-schema.log`, `current-morph-three.log`). Broader
  expression and avatar-extension conversion remain open. All 13 GLB/VRM
  package scripts pass all tiers (`version-expression-full-{auto,jit,interp}.log`),
  seven affected viewer cases pass (`version-expression-view.log`), and final
  regenerated conversion outputs pass schemas and independent three-vrm checks
  (`version-expression-final-schema.log`, `version-final-three.log`,
  `legacy-morph-final-three.log`, `current-morph-final-three.log`). The last
  full Lambda and Scene3D aggregates predate version conversion
  (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 legacy morph conversion:** VRM 0.x preset and custom morph
  expressions now map to 1.0, expanding a mesh binding to all source nodes and
  converting percentage weights. The plan reports dropped legacy preset
  labels and other source details; reserved custom names and material bindings
  are refused. Three affected scripts pass all tiers
  (`legacy-morph-validated-{auto,jit,interp}.log`), including a shared-mesh
  fixture. The converted fixture passes the VRM schema and three-vrm matches
  its preset expression weights and sampled morph geometry at three settings
  (`legacy-morph-schema.log`, `legacy-morph-three.log`). Broader expression
  and avatar-extension conversion remain open
  (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 bounded version conversion:** `vrm.plan_version_conversion` and
  `vrm.convert_version` support a single-scene core-avatar profile in both
  directions. Callers supply validated target metadata, inspect every replaced
  metadata field and the scene-root adjustment, and explicitly accept the
  reported changes. Source indices and chunks are retained, thumb names map
  through the same table as VRMA retargeting, and a half-turn adjusts the
  forward direction. Nonlinear look-at, unmapped expression features, reverse MToon, springs,
  constraints, other extensions and opaque extras are rejected rather than dropped. Four
  affected package tests pass all tiers (`version-thumbs-{auto,jit,interp}.log`).
  The four source and converted fixtures pass the official VRM schemas
  (`version-schema.log`); converted GLBs have zero Khronos errors and 26/25
  warnings, including the legacy `VRM` extension-name warning
  (`version-gltf{0,1}.log`). Pinned three-vrm compares
  15 bone world transforms and sampled skinned vertices at three animation
  times in both directions (`version-three-animated.log`). Broader conversion
  of avatar extensions, representative real assets and post-change aggregate
  gates remain open (**D9.3.4**, **S12.1.1v5**).

- **2026-12-03 VRM 0.x expressions:** retained writing checks group names,
  preset enums, binary flags, binding arrays, morph weights and material
  binding value types. The preset table is shared with the runtime adapter;
  schema-valid custom presets and unsupported data remain retained. Three
  affected package scripts pass all tiers (`legacy-expression-final-{auto,jit,interp}.log`).
  The official 0.x schema accepts a valid output and rejects invalid enum and
  flag values (`legacy-expression-{valid,invalid}.log`); three-vrm reloads the
  valid file (`legacy-expression-three.log`). All 13 GLB/VRM package scripts
  pass all tiers (`vrm-legacy-writer-{auto,jit,interp}.log`), and six affected
  viewer cases pass (`vrm-legacy-writer-view.log`). Full 0.x schema validation
  remains open. The post-change Lambda baseline passes 5,248/5,248 with matching
  selected source hashes (`writer-lambda-gate.log`, `writer-gate-{before,after}.sha`);
  the broader post-change Scene3D gate remains open (**D9.3.4**).

- **2026-12-03 VRM 0.x secondary data:** retained writing now checks the
  legacy schema's secondary-animation arrays, spring numeric fields, named
  vector components and collider records. Legacy numeric ranges remain those
  of the 0.x schema; this source check does not impose 1.0 simulation bounds.
  Three affected package tests pass in all tiers
  (`legacy-secondary-{auto,jit,interp}.log`). The official 0.x schema accepts
  a valid saved file and rejects a wrong-type value
  (`legacy-secondary-{valid,invalid}.log`), and three-vrm reloads the valid
  file (`legacy-secondary-three.log`). Full legacy schema validation and
  post-change aggregate gates remain open (**D9.3.4**).

- **2026-12-03 VRM spring hierarchy:** retained export now checks that each
  spring joint descends from its predecessor, its center is the first joint or
  an ancestor, and its center is outside all other chains' joint descendants,
  as specified by [VRMC_springBone](https://github.com/vrm-c/vrm-specification/blob/master/specification/VRMC_springBone-1.0/README.md#center-space).
  A sibling-branch center previously serialized
  (`spring-ancestry-before.log`); it now fails explicitly. Five package tests
  pass all three tiers (`spring-ancestry-{auto,jit,interp}.log`); 12 GLB/VRM
  package scripts plus the MToon package test also pass all tiers
  (`vrm-writer-hierarchy-{auto,jit,interp}.log`, `vrm-mtoon-hierarchy-{auto,jit,interp}.log`),
  and four affected viewer cases pass (`spring-ancestry-view.log`). The pinned
  real avatar still writes, passes its extension schemas and reloads in
  three-vrm (`spring-ancestry-real-{save,schema,three}.log`). Broader
  post-change gates remain open (**D9.3.4**).

- **2026-12-03 VRM constraint writer:** retained output now checks known
  1.0 constraint axes and weights using the same rules as runtime evaluation,
  preserving optional extension payloads. An invalid aim axis and weight were
  previously serialized (`constraint-writer-before.log`); they are now
  refused. Four GLB/VRM package tests pass in all three tiers
  (`constraint-writer-{auto,jit,interp}.log`), and official extension schemas
  accept a valid output and reject both invalid values
  (`constraint-schema-valid.log`, `constraint-schema-invalid.log`). Four
  spring and constraint viewer cases pass (`spring-constraint-view.log`). Full
  schema validation and post-change aggregate gates remain open (**D9.3.4**).
- **2026-12-03 writer envelopes:** present spring and node-constraint
  extensions now require an object and text version; known 1.0 spring arrays
  and constraint alternatives reject explicit nulls and invalid structure.
  Unknown versions remain retained. Four package scripts pass all tiers
  (`spring-constraint-envelope-{auto,jit,interp}.log`), and four affected
  viewer cases pass (`spring-constraint-envelope-view.log`). The pinned
  three-vrm twist sample saves with zero errors across its 29 extension
  schemas and reloads with 57 morphs, 57 spring joints and 14 constraints
  (`real-spring-constraint-schema.log`, `real-spring-constraint-three.log`).
  Full schema validation and post-change aggregates remain open (**D9.3.4**).

- **2026-12-03 VRM spring writer:** source validation now checks present
  spring joint parameters and collider shape values using shared spring
  validation, while retaining opaque optional extensions. A `dragForce:2`
  document formerly wrote bytes (`spring-writer-invalid-before.log`); it is
  now rejected. Four focused GLB/VRM package tests pass in all three tiers
  (`spring-writer-{auto,jit,interp}.log`). The official VRM schema accepts the
  valid retained output and rejects the original invalid value
  (`spring-schema-valid.log`, `spring-schema-invalid.log`). Full VRM schema
  validation and the broader regression gates after this change remain open
  (**D9.3.4**).

- **2026-12-03 M3 point/line export:** lambda-input now emits glTF modes 0,
  1 and 3 for untextured basic buffer drawables with unit screen size. It
  rejects unsupported styling, per-vertex sizes, UVs and deformation rather than dropping them;
  geometry and mesh caches distinguish topology. The owner model suite passes
  83/83 within the passing input baseline (`temp/glb-vrm/drawable-input-network.log`);
  the sandboxed attempt could not bind its HTTP fixtures. The exported GLB has
  no Khronos validator issues (`drawable-validator-final.log`), Three.js loads
  all three modes with the authored positions and color (`drawable-three-final.log`),
  and the package golden passes all three execution tiers
  (`drawable-package-final-{auto,jit,interp}.log`). Rasterization itself depends
  on the target viewer. The Scene3D gate passes 192/192 viewer and 681/681
  native cases (`drawable-scene-gate.log`), and the Lambda baseline passes
  5,248/5,248 (`drawable-lambda-baseline.log`); the selected exporter and
  viewer source hashes agree before and after both runs. The other milestone
  gates remain open (**D9.1.1v4**, **D9.5.6v2**).

- **Updated:** 2026-12-02; `/Users/henryluo/Projects/Lambda-opus`, branch
  `master`, base `bf9a2c8cf`; package names and paths rechecked after the
  scene rename. Inspect current status before implementation; preserve any edits.
- **Latest Radiant baseline:** 8,215 passed, 295 partial and 20 skipped,
  no failures (`temp/glb-vrm/radiant-baseline-vrma-spring.log`). This includes
  the fixed-step VRMA spring viewer replay and 660 Scene3D unit cases. The
  MToon native changes followed this run and require a new baseline.
- **Latest Test262 baseline:** 40,261/40,261 passed, 2,652 skipped and no
  regressions (`temp/glb-vrm/test262-expressions.log`).
- **Latest Lambda baseline:** 5,239/5,239 passed after the source-pose spring
  scheduler and VRMA constraint integration
  (`temp/glb-vrm/lambda-baseline-spring-pose-local-network.log`). The initial
  sandboxed attempt was interrupted after loopback binding was denied; the
  successful run had local-network access. VRMA spring playback was added
  after that baseline and is covered by focused tier and viewer checks.
- **Settled scope:** the three goals above, including VRM export and the
  editing/round-trip workflow in the linked design. Package code is Lambda
  Script; native input/formatter code is lambda-input; rendering is Radiant.
- **State:** M1 started: `lambda.scene.glb.load` delegates to the shared asset
  loader, `encode` delegates to the native formatter, and the viewer calls it.
  Current generic loading remains `scene.load` →
  `scene.asset` → native `scene3d-asset` (its existing input type); the viewer entry is
  `scene.document.render_document_file`. Native static export uses
  `format_gltf_bytes`; skin export preserves authored inverse binds and infers
  absent binds from bone and mesh world transforms. PNG/JPEG
  data-URI images embed in GLB; external image URIs remain references. VRM
  specific rendering and validated VRM export are incomplete.
- **M2 in progress:** `glb-document` input, `glb.read_document` and the
  in-memory `glb.parse_document` share the native container reader.
  `glb.write_document` serializes the JSON map and
  ordered non-JSON chunks, rejecting non-JSON values and invalid chunk framing.
  Native tests cover retained unknown chunks, edited JSON and invalid records
  (`temp/glb-vrm/retained-roundtrip.log`). `glb.edit_node_transform` validates
  TRS edits on non-matrix, unextended nodes without changing indices or chunks;
  it rejects deletion, invalid quaternions and unsupported node forms. The
  edited avatar reopens in Three.js and three-vrm with zero Khronos glTF errors
  (`temp/glb-vrm/glb-node-three-transform.log`, `glb-node-three.log`,
  `glb-node-validator.log`); this is not complete VRM validation.
  `glb.edit_node_matrix` now updates an existing unextended matrix-authored
  node without changing animation or binary chunks. It accepts signed and
  zero scales, and rejects shear, perspective, animation targets and opaque
  animation extensions under the [glTF node transform rules](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#transformations).
  Shared TRS decomposition validation also serves the humanoid hierarchy
  checks. The GLB and humanoid package tests pass in all three execution
  tiers (`node-matrix-{auto,jit,interp}.log`); an edited VRM has zero glTF
  errors and zero extension-schema errors and its signed-scale node matrix
  matches Three.js (`node-matrix-validator.log`, `node-matrix-schema.log`,
  `node-matrix-three.log`). glTF reported 26 existing warnings. Explicit
  `node_matrix_to_trs` now converts a static matrix node in an
  unextended document, validating its recomposed transform and preserving
  indices and chunks. It rejects animation targets and opaque references;
  extended matrices remain open. It completes an
  orthonormal frame for zero scales; signed, rotated and zero-scale cases pass
  in three execution tiers (`matrix-trs-singular-{auto,jit,interp}.log`);
  Three.js independently composes seven singular cases and the resulting GLB
  passes Khronos validation (`singular-three.log`, `singular-validator.log`).
  Three.js confirms the world
  matrix and the Khronos validator reports no errors or warnings on the saved
  result (`matrix-trs-three.log`, `matrix-trs-validator.log`). The reverse
  `node_trs_to_matrix` conversion checks TRS and uses the same reference
  restrictions; three-tier tests and independent Three.js/Khronos checks pass
  (`trs-matrix-{auto,jit,interp,three,validator}.log`).
  Dynamic Lambda maps, including a virtual root, serialize with JSON-compatible
  text keys after the owner fix in LI-145; non-text keys are rejected.
  VRM core projection resolves external buffer and image URIs against the
  captured source; bytes require an explicit `source-uri`. The retained JSON
  remains unchanged. Local dependencies inherit the caller's security client;
  guarded remote dependencies fail pending network capability (LI-147).
  External-buffer and image fixtures independently validate as glTF, the
  buffer case matches the embedded scene, and the native viewer animates it
  (`temp/glb-vrm/external-validator.log`, `external-image-validator.log`,
  `external-tier-*.log`, `external-view.log`). Core-resource embedding and
  bounded hierarchy/material edits are described below; broader resource and
  editing support and full document validation remain open.
- **M4 in progress:** `lambda.scene.vrm.describe` and `read_document` inspect
  a VRM 1.0 metadata envelope over the retained GLB. `humanoid_nodes` checks
  required roles, node index bounds and uniqueness and returns role-to-index
  identities. `edit_metadata` supports checked name, authors, license,
  references and supported permission/description fields, preserving the
  source value, other metadata and retained chunks. Edited
  metadata round-trips through `glb.write_document` and `vrm.parse_document`
  (`temp/glb-vrm/vrm-roundtrip-*.log`). Hierarchy,
  full schema validation remain open. `edit_humanoid_nodes` updates role-to-node
  indices without renumbering source nodes, validates mapped hierarchy and
  preserves other role fields and chunks. A role-edited fixture reopens with
  the selected head node in three-vrm and has zero Khronos glTF errors
  (`temp/glb-vrm/role-edit-three.log`, `role-edit-validator.log`); this is not
  full VRM validation. The viewer now selects and edits humanoid roles, keeps
  them in undo/redo history and saves a role-edited avatar; its 29-event replay
  passes 12 assertions (`role-ui-final.log`). The saved avatar passes official
  extension schemas and Khronos validation with zero errors and 25 warnings,
  and three-vrm resolves the edited head node (`role-ui-schema.log`,
  `role-ui-validator.log`, `role-ui-three.log`). Role changes are blocked while
  native playback runs or VRMA is loaded. Unload restores source node poses and
  current expression controls; a non-rest first frame verifies restoration in
  both avatar versions (`motion-unload-{v1,v0}.log`), and its package tests pass
  in all execution tiers (`motion-rest-{auto,jit,interp}.log`). After the role
  editor and initial writer checks, the full Scene3D gate passes 192 viewer/event
  and 681 native tests with matching source hashes (`scene3d-role-gate.log`,
  `scene3d-role-{before,after}.sha`); later render-queue validation and the
  Lambda baseline remain to be qualified by a fresh aggregate run.
  `check_humanoid_hierarchy` checks the
  nearest mapped ancestry, mandatory optional parents, direct positive scales,
  and malformed or multiply parented child references; intermediate unmapped
  nodes are allowed. Matrix-authored bones must be decomposable to positive,
  orthogonal TRS; complete graph and schema validation remain open
  (`temp/glb-vrm/vrm-matrix-tier-*.log`);
  `test/scene3d/assets/vrm/metadata.vrm` is an explicitly non-renderable
  generated fixture. Positive and negative role and edit checks pass on auto,
  JIT and interpreter (`temp/glb-vrm/vrm-metadata-edit-*.log`).
  A first MToon 1.0 preview profile projects base and shade colors, shading
  shift and toony factor, core base/normal/emissive maps, and separate shade
  and shift textures with their UV transforms; it takes precedence over
  `KHR_materials_unlit`. Lit, textured boundary and shade pixels match pinned
  three-vrm 3.5.5 in a controlled directional-light fixture
  (`temp/glb-vrm/mtoon-maps-three.log`); the avatar and existing standard
  material viewer replays pass (`temp/glb-vrm/mtoon-maps-view.log`). Texture
  expression updates include both new maps and pass all three execution tiers
  (`temp/glb-vrm/mtoon-maps-tier-*.log`). The input model suite passes 78/78
  (`temp/glb-vrm/mtoon-maps-input.log`). Parametric rim color, Fresnel power,
  lift, lighting mix and sRGB rim textures now project and render; three
  controlled pixels match pinned three-vrm 3.5.5 exactly, including textured
  and light-mixed cases (`temp/glb-vrm/mtoon-rim-three.log`). The input model
  suite passes 81/81 and 12 package scripts pass in all three execution tiers
  (`mtoon-rim-input-model.log`, `mtoon-rim-package-*.log`). The viewer applies
  and restores a rim expression with 5/5 checks
  (`mtoon-rim-expression-result.json`); VRM 0.x factor conversion and rim
  expressions agree with three-vrm (`legacy-rim-three.log`). MatCap color and
  texture sampling now use generated view-space coordinates, including for
  geometry without mesh UVs. Three controlled pixels match pinned three-vrm
  exactly both before and after an offset that changes sampled texels
  (`mtoon-matcap-three.log`, `mtoon-matcap-transform-three.log`). MatCap color
  expressions and the legacy `_SphereAdd` texture match the independent
  reference; the viewer applies and resets an expression (5/5,
  `mtoon-matcap-expression-result.json`). The input model suite passes 82/82
  (`mtoon-matcap-input-model.log`); UV-transform expressions exclude MatCap as
  required by VRMC_vrm. MToon blend queues now sort opaque before masked,
  depth-writing blends before ordinary blends, then by offset and distance;
  the renderer applies the requested transparent depth writes. Four focused
  native tests pass (`mtoon-queue-native-final.log`). Three overlap pixels
  match three-vrm when explicitly using display-space blending
  (`mtoon-queue-three.log`); Radiant's default linear blending differs.
  VRM 0.x Unity queue ranks map to the corresponding MToon queues, and two
  exported legacy fixtures agree with three-vrm (`legacy-queue-three.log`,
  `legacy-queue-depth-three.log`). The 1.0 queue fixture also passes official
  schema validation and three-vrm loading (`vrm-queue-schema.log`,
  `vrm-queue-three.log`). An outline pass now extrudes deformed back faces with
  world or screen width, a green-channel width texture, color and lighting mix;
  five native MToon tests pass (`mtoon-outline-native.log`). Three controlled
  unanimated sphere widths match pinned three-vrm exactly at 10, 40 and 4 pixels
  (`mtoon-outline-three.log`). Legacy outline properties and color expressions
  project to the same material fields. Twelve package scripts pass in each
  execution tier (`mtoon-outline-{auto,jit,interp}.log`), and the input model
  suite passes 82/82 after checking non-string outline modes
  (`mtoon-outline-type-model.log`). A retained VRM with edited outline fields
  passes official extension schemas and opens with an outline pass in
  three-vrm (`vrm-outline-schema.log`, `vrm-outline-three.log`). A focused
  pixel test confirms that the outline follows both morph and explicitly bound
  skin deformation (`mtoon-outline-deform-native.log`). Frustum culling now
  bounds outline extrusion using each instance's transform and inverse; a
  regression first reproduced missing world- and screen-width edges, then
  passed with both identity and nonuniform instance scales. All seven MToon
  native tests pass (`mtoon-outline-frustum-before.log`,
  `mtoon-outline-instance.log`). Broader animated, lighting and geometry
  parity remains open. UV animation coverage, full indirect
  lighting and required-extension support remain open and the preview emits a
  diagnostic. Scene export rejects projected MToon materials because their
  extension data is incomplete; retained document export preserves it. The
  specification prose and three-vrm default shade to black, while the schema
  lists white; this profile follows the prose and pinned renderer pending
  upstream clarification.
  `edit_mtoon_factors` validates color, numerical, outline-mode and blend
  queue edits while preserving texture records and binary chunks; unsupported
  extension edits are rejected. Twelve package scripts pass in auto, JIT and
  interpreter modes (`mtoon-factor-final-*.log`). The edited avatar reopens in
  three-vrm and passes official extension schema validation
  (`vrm-outline-factor-three.log`, `vrm-outline-factor-schema.log`). An earlier
  JIT run compared a script against a golden changed during the run
  (`mtoon-factor-jit.log`); the stable-source rerun passed.
  `edit_mtoon_texture` can retarget an existing MToon texture reference while
  retaining its UV transform and extras; it validates both indices and refuses
  unknown nested extensions. The edited avatar passes official schema checks
  and reopens in three-vrm (`vrm-texture-edit-schema.log`,
  `vrm-texture-edit-three.log`). `add_mtoon_texture` references an existing
  glTF texture and `remove_mtoon_texture` removes a known reference while
  refusing opaque metadata. A saved avatar with an added rim texture and
  removed shade texture passes official schemas and reopens in three-vrm
  (`texture-add-remove-schema.log`, `texture-add-remove-three.log`); Khronos
  reports zero errors and 26 existing warnings
  (`texture-add-remove-gltf-validator.log`). The generated source previously
  duplicated `KHR_materials_unlit` in `extensionsUsed`, which caused one
  glTF error before editing; its generator and four affected avatars now avoid
  that duplication. Five affected viewer replays pass
  (`fixed-fixture-VrmMToon*.log`), as do both related package tests in all
  three execution tiers (`texture-add-remove-final-{auto,jit,interp}.log`).
  The retained VRM writer formerly accepted out-of-range MToon texture indices
  (`bad-mtoon-ref-before.log`). It now checks the six known texture slots,
  UV transform shape, factors, color ranges, outline mode and queue fields,
  sharing factor validation with editing. Unknown optional records and extras
  remain intact. Broken-reference and factor tests pass in all three tiers
  (`mtoon-write-validation-{auto,jit,interp}.log`). The real upstream sample
  still round-trips with 29 known extensions, 57 morph targets, 57 spring
  joints and 14 constraints (`mtoon-real-schema.log`, `mtoon-real-three.log`).
  This is bounded validation, not a full VRM or glTF schema check.
  The Lambda baseline then passed 5,247/5,248: adding the numeric input to a
  shared test fixture changed the input count expected by `proc_dom_engine_rows`
  (`lambda-texture-baseline.log`). The numeric test now has its own fixture;
  both affected tests pass (`input-state-fixture-isolation.log`). The fresh
  aggregate baseline passes 5,248/5,248 with unchanged scene and Lambda test
  source hashes (`lambda-fixture-baseline.log`, `lambda-fixture-{before,after}.sha`).
  Creating or deleting glTF texture records and viewer texture controls remain
  open. The final 12-script package suite passes in all
  three tiers (`mtoon-texture-final-*.log`).
  MToon UV scrolling and rotation now use the scene clock, with independent
  visual and audio clock ownership. The mask is applied before affected UV
  transforms, including outline-width sampling and masked shadows; MatCap is
  excluded. Snapshot and cached environment/shadow keys include UV motion.
  Fixed-time scroll, mask and rotation pixels match pinned three-vrm exactly
  (`mtoon-uv-final-three.log`); a separate native test checks clock reset and
  audio ownership, and another checks masked shadow coverage
  (`mtoon-uv-shadow.log`). Conditional sampler variants also preserve the
  physical four-shadow sampler budget (`mtoon-uv-sampler-native.log`). The
  input-model suite passes 82/82 (`mtoon-uv-input-model.log`). More coverage of
  transformed UV sets, long playback, and viewer controls remains open.
  GI equalization now mixes the normal-dependent ambient, hemisphere and
  image-based light with the specification's two-direction world-up/down
  average. Focused tests verify factor 0 and 1 with hemisphere and captured
  image environments (`mtoon-gi-environment.log`); the input model suite passes
  82/82 (`mtoon-gi-input-model.log`), and package tests pass in all three tiers
  (`mtoon-gi-package-*.log`). The VRM 0.x indirect-light factor maps to the
  same value as three-vrm and its saved fixture passes the official schema
  (`vrm0-gi-three.log`, `vrm0-gi-schema.log`). The pinned three-vrm shader
  declares but does not apply GI equalization, so its pixels are not used as
  an oracle for this specification-defined behavior. Its 0.x adapter also
  treats an explicit zero `_IndirectLightIntensity` as absent; Lambda maps it
  to equalization 1, following the inverse relationship used for nonzero
  values. Broader indirect-light
  parity remains open, and aggregate tests must be repeated after this change.
  The VRM 1.0 viewer now edits the numeric MToon factors by source material
  index and stores each edit in retained-document history. Undo and redo update
  the scene projection and numeric control; avatars without materials retain
  metadata history. The headless replay verifies changed pixels, exact undo,
  redo, invalid-value rejection, and save (`snapshot-wait.log`); the saved
  avatar reopens in three-vrm and passes extension schemas
  (`mtoon-ui-three.log`, `mtoon-ui-schema.log`). Focused package and input-state
  tests pass (`mtoon-ui-focused.log`). RI-317 records the numeric live-value
  synchronization fix. The full Scene3D gate passes 186 viewer and 681 native
  cases (`scene3d-mtoon-ui-gate.log`). A subsequent selector fix chooses the
  first MToon material by source index and clears stale values for other
  materials; its new 14-event viewer replay passes (`nonfirst-mtoon-final.log`).
  The full gate predates that selector fix. Color, mode, queue and texture
  viewer controls remain open.
  `check_metadata_fields` additionally checks required name/authors/license,
  supported metadata field types and permission values, references and
  thumbnail indices (`temp/glb-vrm/vrm-meta-fields-*.log`); thumbnail image
  content and the rest of the VRM schema remain unvalidated.
  `vrm.load` returns the retained document, core projection and humanoid
  role bindings. The input projection records source glTF node, skin and
  primitive indices on represented nodes; `vrm.node_bindings` exposes their
  scene IDs and distinguishes node, skin and primitive copies. This enables
  identity-based work without trusting source names. Split static primitives
  do not yet expose every generated chunk as a primitive binding. Tests pass
  in all three Lambda tiers (`temp/glb-vrm/vrm-bindings-*.log`), all 75 native
  model tests pass (`temp/glb-vrm/source-map-native.log`), and four focused
  viewer tests pass (`temp/glb-vrm/source-map-view.log`).
  `preview_core` captures a source once and projects its glTF core and the
  bounded MToon material profile from those same bytes. The generated CC0
  `avatar.vrm` includes an animated skin and 15 mapped humanoid nodes; it is
  a deliberately small loader fixture, not a full conformance avatar.
  Its source loads in three-vrm 3.5.5 (`temp/glb-vrm/vrm-requalified-oracle.log`), and
  its core preview passes package tests (`temp/glb-vrm/requalified-*.log`).
  A metadata-edited file also reopens in three-vrm, and its eight skinned
  vertices match the original at five clip times (`temp/glb-vrm/vrm-requalified-edited.log`
  and `temp/glb-vrm/vrm-requalified-compare.log`). The `.vrm` CLI dispatch now opens
  the shared viewer with an explicit core-preview label; package-level page
  construction passes (`temp/glb-vrm/vrm-view-*.log`). The offscreen native
  viewer replay passes 7/7 checks, including surface pixels and embedded glTF
  animation playback (`temp/glb-vrm/vrm-cli-native.log`). Both registered
  `Scene3dTest.VrmCoreViewer` and `Scene3dTest.GlbViewerControls` pass with
  the native offscreen host (`temp/glb-vrm/view-requalified.log`).
- **M5 in progress:** `vrm.expression_morphs` computes VRM 1.0 morph
  bindings by glTF node and primitive identity, including weight clamping,
  binary expressions and blink/mouth/look-at block and blend overrides.
  `vrm.apply_expression_morphs` applies validated updates to a mounted scene;
  the core-preview viewer exposes supported expressions as sliders and reports
  unsupported bindings (`temp/glb-vrm/expression-controls-view.log`).
  The morph-only API rejects material and texture bindings and expression
  extensions; split primitive chunks and complete expression validation remain
  open. The skinned fixture has two expressions; three-vrm 3.5.5 independently
  confirms three override cases (`temp/glb-vrm/expression-three.log`), and a
  native replay verifies visible application and reset
  (`temp/glb-vrm/expression-view.log`). Five focused Lambda goldens pass in
  auto, JIT and interpreter (11 tests per tier in
  `temp/glb-vrm/first-person-tier-*.log`). The glTF
  validator reports zero errors and 25 warnings but does not validate VRM
  (`temp/glb-vrm/expression-validator.log`). The explicit first-person
  visibility modes match three-vrm (`temp/glb-vrm/first-person-three.log`)
  and are exercised in the native scene (`temp/glb-vrm/first-person-view.log`).
  Unannotated and `auto` skins now filter head-weighted triangles, restoring
  source indices in third person; a fixed animated pose matches three-vrm's
  mask and passes native replay (`temp/glb-vrm/auto-mask-three.log`,
  `auto-mask-view.log`); the all-head case agrees with three-vrm
  (`temp/glb-vrm/auto-mask-all-head-three.log`), and focused scripts pass in
  all three tiers (`temp/glb-vrm/auto-mask-tier-*.log`). The core-preview viewer does not activate this mode.
  The VRM viewer shows metadata, a license
  link and a core-preview warning. Expression-mode look-at now maps signed
  look-at-space angles through VRM range maps and expression overrides;
  three-vrm matches fixed-angle cases (`temp/glb-vrm/look-at-three.log`),
  12 package tests pass in each tier (`temp/glb-vrm/look-at-tier-*.log`),
  and the native replay verifies visible look and reset
  (`temp/glb-vrm/look-at-view.log`). A caller-supplied live look-at-space
  matrix also maps a world target to gaze angles; Three.js independently
  checks a rotated and translated space (`temp/glb-vrm/look-target-three.log`).
  A caller-driven world-space spring joint now supports deterministic steps,
  reset by reinitialization, and sphere/capsule collisions. Two rest frames,
  fixed steps and both collider shapes match three-vrm
  (`temp/glb-vrm/spring-three.log`); a native skinned scene steps and resets
  (`temp/glb-vrm/spring-view.log`). `spring_profile` now validates VRM 1.0
  spring source identities, skipped-node ancestry, collider groups, overlap
  and defaults; `spring_world_colliders` resolves local offsets using supplied
  live node matrices. Focused profile and kernel tests pass in auto, JIT and
  interpreter tiers (`temp/glb-vrm/spring-profile-tier-*.log`). The VRM 1.0
  schema specifies omitted `dragForce` as 0.5; pinned three-vrm 3.5.5 defaults
  it to 0.4 internally, so reference comparisons set it explicitly. The
  caller-driven center-space joint API now follows moving and rotating centers;
  three-vrm confirms three fixed steps (`temp/glb-vrm/spring-center-three.log`)
  and both joint APIs pass auto/JIT/interpreter tests
  (`temp/glb-vrm/spring-center-tier-*.log`). `spring_initialize_chain` and
  `spring_step_chain` evaluate source segments in order; a host callback supplies
  the updated frames, center and collider world matrices after upstream
  rotations. A two-joint comparison matches three-vrm
  (`temp/glb-vrm/spring-chain-three.log`), and tests with a center and source
  collider pass in all tiers (`temp/glb-vrm/spring-chain-tier-*.log`). A native
  skinned viewer replay applies and resets both joints
  (`temp/glb-vrm/spring-chain-view.log`). Automatic playback and scheduling between chains remain open.
  Material expressions can now calculate additive glTF base and emissive
  factors from retained source values, including expression overrides. The
  calculation matches three-vrm (`temp/glb-vrm/material-expression-three.log`)
  and focused VRM tests pass in all tiers
  (`temp/glb-vrm/material-expression-tier-*.log`). Imported materials and
  drawable copies retain source indices; supported material updates resolve
  shared projected IDs and convert linear factors to renderer sRGB. The viewer
  preflights and applies morph and material updates together. A native replay
  checks mixed updates and reset (`temp/glb-vrm/material-mixed-view.log`);
  the actual VRM viewer slider passes with the generated shared-material
  fixture (`temp/glb-vrm/material-cli-view.log`). Khronos reports 0 glTF
  errors but does not validate the VRM extension
  (`temp/glb-vrm/material-vrm-validator.log`). Pinned three-vrm 3.5.5 applies
  a shared material binding once per mesh use; Lambda instead applies it once
  per source binding (`temp/glb-vrm/material-vrm-three.log`).
  Texture scale and offset bindings now accumulate relative to each map's
  retained source factors while preserving rotation, including zero scale.
  Three-vrm matches fixed numeric cases (`temp/glb-vrm/texture-expression-three.log`);
  the actual viewer tests the UV matrix and reset together with morph and color
  (`temp/glb-vrm/texture-cli-view.log`). The mixed fixture SHA-256 is
  `fb3f567f22a442b6abf8ce127a4940a4e10711876257a9eecdb2e313f3115f71`;
  glTF validation reports zero errors, 25 warnings and no VRM validation
  (`temp/glb-vrm/texture-vrm-validator.log`). MToon color channels and
  factors outside the renderer color range remain open.
  Node constraints now parse source identities, reject cycles and order source
  ancestor dependencies. Roll, aim and rotation evaluate against caller-provided
  frames and match pinned three-vrm (`temp/glb-vrm/constraint-three.log`);
  ordered callback evaluation and a native skinned replay pass
  (`temp/glb-vrm/constraint-view.log`). Source-node bindings now update both
  scene and skin copies while excluding primitive wrappers, with all targets
  checked before mutation; a native avatar pose and reset pass
  (`temp/glb-vrm/constraint-target-view.log`). Matrix-backed or incomplete
  node projections are rejected. `solve_constraints` derives dependency-ordered
  frames from retained local TRS and indexed pose overrides; it rejects matrix
  transforms and nonuniform world scale. A source-pose avatar replay passes
  (`temp/glb-vrm/constraint-solve-view.log`); focused tests across all tiers
  are in `temp/glb-vrm/constraint-solve-tier-*.log`. VRMA samples now solve
  constraints from the retargeted source-indexed pose before any scene edits;
  the viewer replay checks the constrained spine at seek and reset
  (`temp/glb-vrm/vrm-constraint-save-view.log`). Scheduling for native glTF
  playback and other live pose sources remains open.
  Spring chains can derive joint, collider and center frames from a
  source-indexed pose. `spring_initialize_all` and `spring_step_all` order
  chains by ancestor and collider dependencies, preserve caller-owned state,
  and reject cycles or animated spring-joint rotations. Tests cover ordered
  chains, a moving center and invalid inputs in all three Lambda tiers
  (`temp/glb-vrm/spring-all-tier-*.log`). The VRMA viewer now samples the
  retargeted pose and constraints before advancing springs in fixed 1/60 s
  steps, with at most three catch-up steps per frame. Pause retains history;
  seek, reset and clip loops reinitialize it. The real viewer replay checks
  spring movement, pause, seek and reset (`temp/glb-vrm/vrma-spring-final-view.log`);
  the synthetic fixture reopens in three-vrm and has zero glTF validator errors
  (`temp/glb-vrm/vrma-spring-three.log`, `vrma-spring-validator.log`). At a
  fixed step, its spring rotation matches pinned three-vrm for both rest and
  moving retargeted poses (`temp/glb-vrm/vrma-spring-combined-three.log` and
  `vrma-spring-oracle-tier-*.log`). Broader transform and chain profiles,
  repeated-step comparisons and live glTF playback scheduling remain open.
  Expression gaze now preflights and applies morph, material and texture
  bindings together; a native gaze/reset replay checks the UV change
  (`temp/glb-vrm/gaze-mixed-view.log`). Bone gaze maps left/right inner and
  outer angles and preserves supplied eye
  rest frames. Symmetric vertical ranges match three-vrm; for asymmetric ranges
  three-vrm 3.5.5 selects the opposite vertical map from the VRM 1.0 table,
  so Lambda follows the specification (`temp/glb-vrm/eyes-three.log`). The
  native gaze/reset replay passes (`temp/glb-vrm/eyes-view.log`); world-target
  and fixed-angle tests are covered in `temp/glb-vrm/eyes-tier-*.log`.
  VRMA 1.0 loading now validates source mappings and humanoid channel rules,
  retains required extensions, projects core glTF tracks and samples STEP,
  LINEAR and CUBICSPLINE data. Fixed samples retarget through VRMA normalized humanoid rest frames
  to two rest frames and proportions; pinned three-vrm-animation agrees on
  hips rotation (`temp/glb-vrm/vrma-retarget-three.log`). That release converts
  the cubic expression fixture into a multi-component track; Lambda preserves
  the glTF cubic interpolation (`temp/glb-vrm/vrma-core-three.log`). The small
  fixture does not represent a production T-pose. The viewer accepts a VRMA
  file path and verifies seek, play, pause, resume, reset and handoff from glTF
  playback (`temp/glb-vrm/vrma-controls-view.log`). Matrix joints, animated unmapped humanoid ancestors and unavailable target
  bindings fail explicitly. Strong shear can produce non-unit decomposed
  quaternions that the scene pose validator cannot yet apply. Automatic live gaze, springs and constraints for
  other pose sources, complete MToon and full avatar playback remain open.
- **M2 editing progress:** `glb.edit_material_factors` validates bounded PBR,
  emissive, alpha and sidedness changes without changing resources or indices;
  unknown material extensions are refused. The edited avatar reopens in
  three-vrm and has zero glTF validator errors
  (`temp/glb-vrm/material-edit-three.log`, `material-edit-validator.log`).
  `glb.edit_node_morph_weights` validates the default weights against every
  primitive without changing target indices or binary chunks; extended nodes
  and meshes are refused. Three.js reads the edited defaults
  (`temp/glb-vrm/glb-node-morph-edit-three.log`), and the glTF validator finds
  zero errors with 25 existing fixture warnings (`glb-node-morph-edit-validator.log`).
  Focused package tests pass in all three tiers (`glb-node-morph-edit-*.log`).
  `glb.reparent_node` handles static unextended single-scene graphs, checks
  all parent chains and reachability, and rejects animated, skinned, extended
  or ambiguous graphs. Its saved fixture has zero validator errors
  (`temp/glb-vrm/hierarchy-validator.log`). More general hierarchy editing
  and general dependency-aware hierarchy editing remain open. Local external
  core buffers and PNG/JPEG images can now be captured as data URIs without
  changing resource indices; the accepted captured data budget is 64 MiB and
  output is limited to the retained parser's 72 MiB envelope. Remote resources
  are rejected and extension-specific resources are not embedded. Buffer and
  image variants reopen in three-vrm with zero glTF validator errors
  (`temp/glb-vrm/vrm-embed-three.log`, `vrm-embed-validator.log`,
  `vrm-image-embed-three.log`, `vrm-image-embed-validator.log`).
- **M6 in progress:** `vrm.write_document` checks the available VRM 1.0
  envelope, metadata and humanoid hierarchy before writing retained GLB chunks.
  An edited avatar reopens in three-vrm (`temp/glb-vrm/vrm-write-three.log`)
  and the glTF validator reports zero errors, 25 warnings, and no VRM extension
  validation (`temp/glb-vrm/vrm-write-validator.log`). By default external URIs
  remain unchanged; `embed-core` captures supported local core resources as
  described above. The viewer can edit the avatar name, undo and redo those
  edits, show unsaved state relative to the last save, and atomically save to
  a user-selected path. It requires core embedding when
  the source has external core resources and leaves an existing destination
  untouched when that requirement is unmet. Both saved files reopen in
  three-vrm (`temp/glb-vrm/vrm-save-ui-three.log`,
  `temp/glb-vrm/vrm-external-save-three.log`); undo, redo and a branched edit
  pass the viewer replay (`temp/glb-vrm/vrm-undo-events.json`). Khronos reports zero glTF
  errors but does not validate VRM extensions. Independent JSON Schema checks
  now validate nine saved/edited 1.0 and 0.x exports and the upstream VRMA
  sample, including the 29 known extension objects on the real 1.0 avatar;
  all have zero schema errors, and removing required metadata is rejected
  (`temp/glb-vrm/official-vrm-schema*.log`). The reproducible harness is
  `test/scene3d/oracle/validate_vrm_schema.py`, with jsonschema 4.23.0,
  [VRM specification](https://github.com/vrm-c/vrm-specification) commit
  `94e82dd346fa6cf0337c4421728640e5252dd38e` and
  [Khronos glTF](https://github.com/KhronosGroup/glTF) commit
  `3c960bc196ba631ba4288180f39edbc1dae239df`. MToon's old texture-info
  reference is resolved to Khronos's `material.textureInfo` schema. Schema
  checks do not establish cross-reference, runtime or complete extension
  support. Extension-resource embedding, broader editing and complete VRM
  export remain open. Metadata edits can also select an existing image as the
  thumbnail; the saved GLB retains its binary chunk, rejects invalid indices,
  passes the official schema and reopens in three-vrm/GLTFLoader
  (`vrm-thumbnail-*.log`).
- **M7 started:** `lambda.scene.vrm.v0` reads and writes the retained VRM 0.0
  envelope, checks supported metadata and source bone indices, and edits
  metadata without converting legacy names or retained chunks. The synthetic
  legacy avatar and its edited output reopen in three-vrm 3.5.5
  (`temp/glb-vrm/vrm0-three.log`, `vrm0-edited-three.log`); Khronos reports
  zero glTF errors but does not validate VRM 0.x (`temp/glb-vrm/vrm0-validator.log`).
  The package can project the glTF core, and the viewer displays the 0.x
  title, author and license and plays a core clip. The shared viewer editor
  edits the legacy title with undo/redo and saves a retained 0.x file; the
  saved result and an embedded external-buffer result reopen in three-vrm
  (`temp/glb-vrm/vrm0-save-three.log`, `vrm0-external-save-three.log`), and
  their glTF validator reports contain zero errors. This is explicitly labeled
  a core preview. The viewer applies the 0.x -Z to +Z forward rotation,
  matching `VRMUtils.rotateVRM0` (`temp/glb-vrm/vrm0-orientation-three.log`).
  A bounded render-only VRM 0.x MToon adapter maps legacy gamma colors,
  shade shift/toony factors, alpha mode and texture transforms onto the 1.0
  preview without altering retained JSON. Its factors match three-vrm
  (`temp/glb-vrm/vrm0-mtoon-three.log`), and the native viewer replay passes
  (`temp/glb-vrm/vrm0-mtoon-events.json`). Legacy mesh-indexed morph expression
  bindings and preset names now map to source nodes without editing the
  retained document. Supported legacy base/emissive/shade/rim colors and texture
  transforms map by material name, with unsupported properties rejected. Fixed
  weights and material/UV values match three-vrm, including after a viewer
  save (`temp/glb-vrm/vrm0-expression-three.log`,
  `vrm0-expression-saved-three.log`, `vrm0-material-expression-three.log`);
  the real viewer applies and resets a mixed expression
  (`temp/glb-vrm/vrm0-mixed-expression-events.json`). The viewer also retargets
  VRMA clips onto legacy rigs with authored bone rest rotations;
  it converts normalized animation deltas into the 0.x basis before applying
  the target rest frames. A rotated rig matches three-vrm across 15 bones
  within 0.000007 (`v0-rotated-upstream-three.json`), and the real Orion
  avatar visibly animates on seek (5/5, `orion-vrma-motion-result.json`). The hips rotation matches
  three-vrm-animation (`temp/glb-vrm/vrm0-vrma-three.log`), and seek/play/reset
  pass in the viewer (`temp/glb-vrm/vrm0-vrma-events.json`). Blend-shape
  look-at with linear legacy degree maps matches three-vrm-animation and
  passes the viewer replay (`temp/glb-vrm/vrm0-gaze-three.log`,
  `vrm0-gaze-events.json`). Bone gaze with symmetric maps also matches
  three-vrm-animation and passes the viewer (`temp/glb-vrm/vrm0-bone-gaze-three.log`,
  `vrm0-bone-gaze-events.json`). Asymmetric vertical ranges now use up for
  negative VRMA pitch and down for positive pitch, as in the
  [VRM look-at algorithm](https://github.com/vrm-c/vrm-specification/blob/master/specification/VRMC_vrm-1.0/lookAt.md#lookat-algorithm).
  Both directions pass analytic checks in all tiers, and a pitch VRMA in the
  native 0.x viewer passes 4/4 assertions (`vrm0-asymmetric-{auto,jit,interp}.log`,
  `vrm0-asymmetric-final-view.log`). Both generated fixtures pass their
  extension schemas (`vrm0-asym-schema.log`). Pinned three-vrm 3.5.5 selects
  the up map for positive pitch (`vrm0-asymmetric-three-final.log`), so it is
  not a parity oracle for asymmetric vertical gaze. VRM 0 degree-map curves
  now use the shared Hermite sampler for expression and bone gaze, with finite
  key validation and explicit refusal of opaque extensions. The
  [VRM 0 schema](https://github.com/vrm-c/vrm-specification/blob/master/specification/0.0/schema/vrm.firstperson.degreemap.schema.json)
  defines time, value and in/out tangents; the
  [UniVRM mapping](https://github.com/vrm-c/UniVRM/issues/2452) evaluates
  the normalized input and scales its result. Quarter-point,
  endpoint, malformed and ordered-key tests pass in all execution tiers
  (`vrm0-curve-final-{auto,jit,interp}.log`). A pitch-driven viewer replay
  agrees within 1e-7 with an independently calculated Hermite rotation
  (`vrm0-curve-final-view.log`); the retained output passes the VRM 0 schema
  and reopens in three-vrm, which does not evaluate the curve
  (`vrm0-curve-schema.log`, `vrm0-curve-three.log`). Legacy spring roots and their descendants now project
  to fixed-step chains, including collider offsets and generated terminal tails.
  Playback retains state on pause and resets it on seek or reset; a native
  viewer replay passes (`temp/glb-vrm/vrm0-spring-view.log`). One step with
  the viewer's forward rotation matches three-vrm for both chain joints
  (`temp/glb-vrm/vrm0-spring-forward-three.log`); focused package tests pass
  in all three tiers (`temp/glb-vrm/vrm0-spring-play-tier-*.log`). Nonlinear
  Other legacy materials, broader spring profiles, full schema validation and
  broader version conversion remain open.
  The legacy first-person API expands mesh annotations to all nodes using each
  mesh and uses the specified first-person bone, falling back to the humanoid
  head for an absent or `-1` bone. Explicit flags, invalid/duplicate entries,
  and the differing bone masks pass in auto, JIT and interpreter tiers
  (`temp/glb-vrm/vrm0-first-person-*.log`). Shared-mesh instances are both masked in all tiers
  (`temp/glb-vrm/vrm0-shared-mesh-*.log`). The legacy annotation editor
  validates mesh identities and flags and keeps
  unrelated fields and binary chunks (`temp/glb-vrm/vrm0-first-edit-*.log`).
  A native viewer replay exercises editing, masking, undo/redo and save
  (`temp/glb-vrm/legacy-first-edit-result.json`); the registered replay and
  both visibility controls pass (`temp/glb-vrm/legacy-first-edit-registered.log`).
  The saved file reopens with
  the expected third-person layer in three-vrm
  (`temp/glb-vrm/legacy-first-edit-three.log`).
  Both viewer versions expose
  visibility controls; the 1.0 replay tests a changed annotation and pixel
  restoration (`temp/glb-vrm/first-person-viewer-result.json`). The 0.x replay
  also restores the exact surface (`temp/glb-vrm/first-person-v0-result.json`)
  after allowing its initial render to settle. An idle control showed the
  initial image changes even without interactions and becomes stable after a
  wait (`temp/glb-vrm/legacy-idle-settled-result.json`). The physical cause of
  that initial drift remains open. A retained 0.x annotation maps to the
  expected node and third-person layer in three-vrm
  (`temp/glb-vrm/legacy-first-three.log`). The VRM 0.x specification uses the
  configured first-person bone for automatic masking, whereas three-vrm 3.5.5
  uses its humanoid-head path; a differing configured bone is tested against
  the specification rather than claimed as three-vrm parity. Four registered
  viewer cases pass on executable SHA-256
  `1fd8b4d767d562708ad0b8388a1626340c6d125770294a61e69781c3526d50e3`
  (`temp/glb-vrm/first-view-registered.log`). Renderer source changed during
  that build (`first-view-build-before.sha` and `first-view-build-after.sha`),
  so these results qualify the artifact rather than a final source snapshot.
  Retained 0.x export also checks known morph/mesh, material-name, spring,
  collider and first-person references without projecting legacy materials or
  dropping opaque data. Tests pass in all three tiers
  (`temp/glb-vrm/vrm0-source-check-tier-*.log`), four save/playback viewer
  cases pass (`vrm0-source-check-view.log`), and a viewer-saved result reopens
  in three-vrm (`vrm0-source-check-three.log`). This is not full 0.x schema
  validation.
- **M6 incremental:** `edit_first_person_annotations` changes validated
  source-node annotations without replacing unrelated entries or their extras;
  duplicate, invalid and extension-bound edits fail before a document is
  returned. Retained serialization and all three execution tiers are covered
  by `temp/glb-vrm/vrm-first-person-edit-*.log`; the saved file reopens with
  the edited annotations in three-vrm (`vrm-first-person-edit-three.log`).
  `edit_look_at` validates and merges type, offset and range fields while
  retaining unedited range data. Edited range values reopen in three-vrm
  (`temp/glb-vrm/vrm-look-edit-three.log`), and the affected package tests pass
  in all three tiers (`temp/glb-vrm/vrm-look-edit-tier-*.log`).
  `edit_expression_settings` validates binary and override changes against
  the loaded projection without replacing the bindings; three-vrm reopens the
  edited settings (`temp/glb-vrm/vrm-expression-edit-three.log`), and focused
  tests pass in all tiers (`temp/glb-vrm/vrm-expression-edit-tier-*.log`).
  `edit_expression_morph_weights` retains node and morph indices while editing
  validated binding weights; three-vrm reopens the changed weight
  (`temp/glb-vrm/vrm-morph-edit-three.log`), with focused tests in all tiers
  (`temp/glb-vrm/vrm-morph-edit-tier-*.log`).
  `edit_expression_material_binding` validates edits to color and texture
  targets without changing material references. Focused tests pass in all
  tiers (`temp/glb-vrm/vrm-material-binding-edit-*.log`), and both edited
  targets reopen in three-vrm (`temp/glb-vrm/vrm-binding-three.log`).
  After these package changes, `make test-lambda-baseline` passed 5,241/5,241
  (`temp/glb-vrm/lambda-baseline-first-person.log`). Another shared build
  overlapped its setup, so this is not a clean final-source qualification;
  the executable hash observed after the run was
  `2b454f9f0b3bbcc7cad7a752028e959a5d1f85124414ebd073dd37acb725a32b`.
  `edit_spring_joint` preserves source identities while validating joint
  parameters against the spring profile. The edited parameters reopen in
  three-vrm (`temp/glb-vrm/vrm-spring-edit-three.log`), and spring tests pass
  in all tiers (`temp/glb-vrm/vrm-spring-edit-tier-*.log`).
  `edit_spring_collider` edits sphere and capsule geometry without changing
  collider identities or discarding extras. Invalid shape fields and values
  are rejected in all tiers (`temp/glb-vrm/vrm-collider-edit-*.log`); three-vrm
  reloads an edited sphere's offset and radius (`vrm-collider-three.log`).
  `edit_node_constraint` validates changed weights, sources and axes against
  the complete dependency graph; a saved weight reopens in three-vrm
  (`temp/glb-vrm/vrm-constraint-edit-three.log`) and the focused suite passes
  in all tiers (`temp/glb-vrm/vrm-constraint-edit-tier-*.log`). All 24
  registered VRM viewer scenarios pass with the existing viewer executable
  (`temp/glb-vrm/vrm-view-focused-after-edits.log`); later concurrent native
  renderer source changes are not included in that executable.
  The viewer now edits first-person mesh annotations, and document snapshots
  cover mixed-field undo/redo and the save boundary. The registered edit and
  name-save replays pass (`temp/glb-vrm/vrm-first-edit-registered.log`); a
  viewer-saved annotation reopens in three-vrm (`vrm-first-edit-view-three.log`).
  Retained VRM 1.0 export now checks morph targets across mesh primitives,
  expression material indices and first-person node references without
  discarding opaque extension objects. Broken references are rejected in all
  tiers (`temp/glb-vrm/vrm-reference-export-tier-*.log`), and three viewer
  save replays pass (`vrm-reference-export-view.log`). Export also checks known
  VRM 1.0 spring collider, joint and group indices and node-constraint source
  indices without imposing the narrower runtime simulation profile. Tests
  included retained opaque data and a center arrangement later found to violate
  the specification; that arrangement is now rejected as recorded above
  (`temp/glb-vrm/vrm-avatar-reference-tier-*.log`); four viewer
  save/motion replays pass (`vrm-avatar-reference-view.log`). Known look-at
  source fields and ranges are checked on export without interpreting opaque
  extensions (`temp/glb-vrm/vrm-look-source-tier-*.log`); the upstream avatar
  remains round-trippable. Other viewer
  editing and full VRM validation remain open. All 53 discovered Scene3D Lambda
  scripts pass with the rebuilt parent executable
  (`temp/glb-vrm/scene-package-integrated.log`); concurrent native renderer
  source changed after that executable was built.
- **Representative avatar qualification:** the upstream three-vrm v3.5.5
  `VRM1_Constraint_Twist_Sample.vrm` was downloaded only under `temp/glb-vrm/`
  from the [pinned example](https://github.com/pixiv/three-vrm/blob/v3.5.5/packages/three-vrm/examples/models/VRM1_Constraint_Twist_Sample.vrm).
  Its SHA-256 is `12c2b97e95e700783a6a550dc0eee2d7880aeedccef9ae67bc4c5a2f0f2631a2`;
  its embedded metadata credits pixiv Inc. and permits redistribution and
  modification under the [VRM Public License 1.0](https://vrm.dev/licenses/1.0/).
  Lambda reads, checks, projects and displays it with 57 face morph targets
  (`temp/glb-vrm/wide-real-avatar-load.log`, `wide-real-avatar-result.json`).
  The earlier two-target rejection is retained as historical evidence
  (`temp/glb-vrm/three-vrm-twist-lambda.log`). The viewer changes and restores
  the real avatar's happy expression (`wide-real-expression-result.json`);
  MToon and complete VRM behavior remain partial.
  The retained output reopens in three-vrm with 57 morph targets, 57 spring
  joints and 14 constraints (`temp/glb-vrm/three-vrm-twist-saved-oracle.log`);
  this independently demonstrates retained-document preservation.
  Editing one of its 57 node morph defaults preserves all seven face
  primitives, and three-vrm reads the changed weight on each
  (`temp/glb-vrm/three-vrm-twist-weights-three.log`).
  The independent VRM 0.x sample [Orion](https://github.com/madjin/vrm-samples/blob/e16eb187100149a315ad92c3c9968f1d5baa6c7d/Avatar_Orion.vrm)
  was downloaded only to `temp/glb-vrm/`. Its embedded metadata credits
  Polygonal Mind and declares CC0; SHA-256 is
  `efa262d131a6bd919c1a776f0707c2d358bfb3bf0b82e6886b43d873969574f5`.
  The legacy retained reader and writer round-trip it, and pinned three-vrm
  reopens both files with the humanoid and 16 morph targets
  (`temp/glb-vrm/orion-roundtrip.log`, `temp/glb-vrm/orion-three.log`).
  Lambda also projects and displays it (`temp/glb-vrm/wide-orion-load.log`,
  `wide-orion-view-result.json`); visual parity and full legacy animation
  remain unqualified.
  The pinned upstream [VRMA example](https://github.com/pixiv/three-vrm/blob/v3.5.5/packages/three-vrm-animation/examples/models/test.vrma)
  is retained only as temporary test evidence; its SHA-256 is
  `38d0fd12d61e896f1a970b5e358ebb41a96c8d5ee8e284496ea18f0ba1f04e7b`.
  Lambda loads and retargets it to the generated avatar, and its arm rotation
  and happy weight at 1.5 s match three-vrm-animation
  (`temp/glb-vrm/three-vrm-motion-check.log`, `three-vrm-motion-oracle.log`).
  A native viewer replay loads, seeks and resets the same upstream motion and
  checks its expression binding (`temp/glb-vrm/upstream-vrma-view.log`).
  When that motion has no hips-translation track, retargeting now leaves the
  target's authored hips position untouched instead of synthesizing a shifted
  position. The package regression passes in all tiers
  (`temp/glb-vrm/vrma-hip-preservation-*.log`), matching the independently
  sampled three-vrm hip positions (`synthetic-retarget-three.json`). VRMA now
  decomposes composed world matrices, accepts positive nonuniform rest scales,
  derives eye frames and prepares 253 edits on the real twist avatar
  (`vrma-matrix-frame.log`). Its derived eye rotations at yaw 20° and pitch -10°
  agree with three-vrm within 0.00000001 (`vrma-eyes-oracle.log`). Its 51
  sampled bones and a separate nonuniform
  rig agree with pinned three-vrm within 0.000008 (`wide-real-retarget-three.json`,
  `nonuniform-retarget-three.json`). A deliberately sheared fixture matches
  three-vrm's non-unit quaternion in the package regression. Applying such
  strongly sheared poses still fails the unit-quaternion validation. Spring
  frames use full matrices; the real avatar initializes and steps 22 chains
  (`vrma-real-spring-step.log`). On one 1/60 s step after a time jump,
  the largest quaternion component difference across 57 joints is 0.000637
  against pinned three-vrm (`vrma-real-spring-oracle.log`); full simulation
  parity across elapsed time and collisions remains unqualified. A headless
  viewer replay loads the real avatar and motion, verifies changed pixels
  after seeking, and resets (5/5, `real-vrma-motion-result.json`).
  The importer, animation mixer and renderer now carry wide morph sets together.
  The shared animation mixer and Scene3D binding adapter now keep variable-width
  vectors in owner-allocated storage, up to the existing 2,048-component track
  limit, while small values remain inline. A 57-component track is sampled,
  mixed, cloned, staged through commands and restored in focused native tests;
  57 mixer, binding and command tests pass (`temp/glb-vrm/wide-animation-staging.log`).
  The importer accepts up to 2,048 targets within a 1,572,864-component budget
  per delta stream; unsupported tangent targets are explicitly rejected.
  The geometry decoder has an opt-in target-count limit and a separately
  bounded component budget; its default remains two. Its 57-target position
  and normal streams, default rejection, smaller target budget and mismatched
  normals pass alongside the animation tests (`temp/glb-vrm/wide-geometry-focused.log`,
  49/49). The first build attempt failed in the input dependency build while
  another build was active (`wide-geometry-build.log`); a subsequent rebuild
  after that build finished succeeded (`wide-geometry-rebuild.log`).
  Wide targets are combined into the existing deformation lanes per draw,
  with independent mesh weights for shared geometry. Native pixel tests cover
  edits, animation, shared geometry and context recovery; 52 focused tests
  pass (`temp/glb-vrm/wide-render-shared-tests.log`). A generated animated
  57-target GLB imports and its sampled weights and blended vertex agree with
  Three.js (`wide-roundtrip-check.log`, `wide-roundtrip-three.log`). The input
  model suite passes 81/81 (`wide-import-model.log`). The full Scene3D unit
  suite passes 667/668; the existing RI-314 projection-generation test remains
  the sole failure (`wide-full-unit.log`). Wide-target shadow changes and
  restoration also pass along with 52 related cases
  (`temp/glb-vrm/wide-shadow-focused.log`, 53/53).
  The initial `make test-scene3d` viewer stage exposed retained-skin issue
  [RI-316](../Radiant_Issue_Ledger.md#ri-316). Separating skin bindings from
  simulation services repaired its bind refresh without enabling unsafe branch
  patches; all 185 viewer/event cases now pass (`retained-skin-view-gate.log`).
  The native gate initially passed 668/669; its stale retained-material
  projection expectation was updated to require retained resources while
  checking both camera framing and material pixels ([RI-314](../Radiant_Issue_Ledger.md#ri-314)).
  The complete `make test-scene3d` gate now passes 185 viewer/event and 669
  native tests (`temp/glb-vrm/scene3d-final-gate.log`); that run overlapped
  a spring-package change. A later stable-source `make test-scene3d` passes
  185 viewer/event and 671 native tests (`scene3d-mtoon-final.log`), with
  matching recorded source hashes (`scene3d-stable-before.sha`,
  `scene3d-stable-after.sha`). After MToon transparency changes, the complete
  gate passes 185 viewer/event and 673 native tests (`scene3d-queue-gate.log`),
  with matching source hashes (`scene3d-queue-before.sha`,
  `scene3d-queue-after.sha`). After outline work, a stable-source rerun passes
  185 viewer/event and 674/675 native cases (`scene3d-outline-gate.log`,
  `scene3d-outline-{before,after}.sha`). Its only failure is
  `Scene3dPlatform.NativeHostCleanupRetainsTheApplicationRuntime`; the isolated
  case also fails, and a minimal GLFW probe finds no monitors immediately after
  initialization, before host creation (`scene3d-platform-isolated.log`,
  `glfw-monitor-probe.cpp`). The complete gate is not green in that environment;
  the frustum-culling repair was made after this run. The subsequent complete
  Scene3D gate passes 185 viewer/event and 678 native tests with matching source
  hashes (`scene3d-uv-gate.log`, `scene3d-uv-before.sha`,
  `scene3d-uv-after.sha`).
- **Regression checkpoint:** `make test-lambda-baseline` passes 5,241/5,241
  with loopback access (`temp/glb-vrm/lambda-baseline-loopback.log`); scene
  package hashes were unchanged across that run; MToon rim and thumbnail
  editing were subsequently changed, so rerun the gate at the next milestone.
  The sandboxed attempt passed 5,224/5,241 and logged denied loopback binds
  (`lambda-baseline-after-vrma.log`). `make test262-baseline` passes all
  40,261 selected cases with 2,652 skipped (`test262-vrma-final.log`).
  A later baseline after GI changes reports 5,098/5,248: its only 150 failures
  are the cases in one worker killed after a 180-second idle timeout
  (`lambda-gi-baseline.log`), with matching scene-package source hashes
  (`lambda-gi-before.sha`, `lambda-gi-after.sha`). Its first case,
  `scene3d_midtown`, passes independently in 3.4 seconds, and the exact
  150-case worker filter passes on replay (`lambda-midtown-replay.log`,
  `lambda-batch1201-replay.log`). The aggregate remains failed; a fresh full
  baseline is still required rather than combining the replay into its result.
  After isolating the numeric-input fixture, the next Lambda baseline passes
  5,248/5,248 (`lambda-fixture-baseline.log`); the subsequent matrix and
  legacy-curve milestone also passes 5,248/5,248 with unchanged scene and
  Lambda test hashes (`lambda-curve-baseline.log`, `lambda-curve-{before,after}.sha`).
  The later Test262 baseline has zero failures/regressions, with 40,258 fully
  passing and three slow regex cases passing only on isolated retry; 2,652 are
  skipped (`test262-texture-baseline.log`). A full rerun with the same
  thresholds passes all 40,261 selected cases, with zero non-fully-passing
  cases and 2,652 skipped (`test262-curve-baseline.log`).
  The subsequent Radiant baseline reports 8,257 passed, 295 partial and 20
  skipped with no failures (`radiant-matrix-baseline.log`), including 681/681
  native Scene3D and both MToon editor viewer cases. A concurrent edit to
  `scene/viewer.ls` occurred during the build, so this aggregate does not
  qualify an unchanged source snapshot (`radiant-matrix-{mid,after}.sha`);
  both MToon cases ran after the edit.
  The input-owner baseline now exits 0, including 82/82 model tests and the
  two previously failing native DOM checks (`input-li140-baseline.log`).
  LI-140 records the owner commits that changed the epoch and detached-node
  contracts and the corrected boundary/lifetime assertions.
  After the matrix, texture and legacy gaze changes, the full Scene3D gate
  passes 189 viewer/event and 681 native cases with matching scene-package,
  renderer, input-material and fixture hashes (`scene3d-curve-gate.log`,
  `scene3d-curve-{before,after}.sha`).
- **M3 in progress:** the native exporter now builds PNG/JPEG data-URI images
  into GLB buffer views. Focused tests check both image types, reimport and
  malformed data; the owner model suite passes 64/64
  (`temp/glb-vrm/input-model-full.log`, before node-animation changes). Node
  position/quaternion/scale tracks now export with LINEAR, STEP or CUBICSPLINE;
  focused native round-trip and rejection tests pass
  (`temp/glb-vrm/animation-final.log`). Up to two morph targets and their
  weight tracks pass focused round-trip and rejection tests
  (`temp/glb-vrm/morph-final.log`). The native formatter now writes arbitrary
  sized morph sets using export-owned accessor arrays; three- and 57-target
  focused tests pass (`temp/glb-vrm/many-morph-export-focused.log`), and all
  80 input-owner model tests pass (`temp/glb-vrm/many-morph-input-model.log`). A generated
  57-target animated GLB has zero glTF validator issues and matches Three.js
  for weights and a blended vertex at t=0.5 (`many-morph-validator.log`,
  `many-morph-three.log`). The later importer and renderer changes lift the
  former two-target limit within the budgets and evidence above. The parent `make build`
  succeeded and included the formatter; the Lambda CLI also generated a
  57-target GLB with zero validator issues and a matching Three.js sample
  (`temp/glb-vrm/cli-many-morph-validator.log`, `cli-many-morph-three.log`).
  A subsequent input-only rebuild added an accessor-count overflow guard and
  passed all 80 owner model tests; the parent executable predates that guard.
  Four package and four viewer checks pass on executable SHA-256
  `42f9ca34c12db0af65124ced691909719108e24137aabd6132716fe6af9e8769`
  (`parent-integrated-package.log`, `parent-integrated-view.log`). Radiant
  `scene3d.cpp` changed again after that build, so those checks do not qualify
  the latest concurrent renderer source.
  `make test-scene3d` initially failed 18/180 viewer cases because the event
  simulator silently truncated metric snapshots; the growable collector fix
  is recorded in [RI-313](<../Radiant_Issue_Ledger (fixed).md#ri-313>).
  The viewer/event rerun passed 180/180 (`scene-gate-metrics-fixed.log`) on
  executable SHA-256
  `0591f3e1bd1ab4cf28a2f896b639d69161066ef5a203650fae33d0e1f8444cde`.
  The separate unit suite passed 659/660, with the remaining camera/material
  projection-generation mismatch tracked as [RI-314](../Radiant_Issue_Ledger.md#ri-314)
  (`scene-unit-headless.log`); the focused case still fails on the later
  rebuilt executable (`temp/glb-vrm/ri314-current.log`). Concurrent Radiant source changed after that
  executable was built, so these results do not close the final gate.
  The articulated rig exports and reloads;
  Three.js 0.186.0 independently matches all eight skinned/morphed vertices at
  five clip times (`temp/glb-vrm/oracle/rig-cli-check.log`), using
  `test/demo/js/tools/glb/rig_oracle.mjs` and `lambda convert` on
  `test/demo/scene3d/assets/loading/embedded.gltf`. Missing inverse binds use
  Radiant's shared world-transform math. Nested translations, quaternion
  rotation, nonuniform scale and singular cases pass native tests; Three.js
  matches a manually authored bind at five clip times
  (`temp/glb-vrm/inferred-three.log`). The inferred GLB has zero Khronos
  errors and two warnings (`temp/glb-vrm/inferred-validator.log`). Khronos
  glTF validator 2.0.0-dev.3.10
  reports zero errors and 25 warnings for that rig
  (`temp/glb-vrm/validator-rig.log`); warnings are mostly unused joint lanes
  and a skinned-mesh parent transform. The initial VRM fixture inherited six
  errors from its source; its replacement and metadata-edited result have
  zero glTF errors (`temp/glb-vrm/vrm-requalified-validator.log` and
  `temp/glb-vrm/vrm-requalified-edited-validator.log`). The validator does not cover
  `VRMC_vrm` itself.
  Float32 inverse-bind singularity is
  rejected by the focused tests. Geometry components and primitive sizes now
  reject float32 overflow, and large finite normals are normalized without
  intermediate overflow ([LI-141](<../Lib_Input_Issue_Ledger (fixed).md#li-141>)).
  The owner model suite passes 72/72 (`temp/glb-vrm/inferred-rotation-full.log`).
  A 256-bone GLB now reimports with animated transform-only ancestors and
  re-exports ([LI-142](<../Lib_Input_Issue_Ledger (fixed).md#li-142>)); scene
  root transforms and animation targets are retained
  ([LI-143](<../Lib_Input_Issue_Ledger (fixed).md#li-143>)). Explicit trailing
  clip duration exports as a constant hold, including Hermite tracks
  ([LI-144](<../Lib_Input_Issue_Ledger (fixed).md#li-144>)); durations that
  truncate tracks are rejected. The owner model suite then passed 75/75
  (`temp/glb-vrm/clip-hold-after.log`), and four registered GLB/VRM/palette
  viewer tests pass (`temp/glb-vrm/skin-limit-gtests.log`).
  External images and broader independent-validator qualification
  remain open.
- **Proposed, not ratified:** detailed API shape, source-document schema,
  extension-safe editing and deterministic animation ordering in §§2–4.
  Resolve the linked design's open questions before locking public interfaces.
- **Verification:** debug `lambda.exe` SHA-256 after the Lambda baseline
  `5d2236560c0492b1975efa00cd71036dc971f7c0914d2f9cbc92cd4b58af0b10`;
  after the float32 fix and rebuild,
  `4cbe3d46cf2eacd16b3ddf5f8a61ec0be12b9ef85f8f16b49b6ab90fcd1c5006`.
  After the subsequent retained-document and many-morph exporter changes,
  `make test-lambda-baseline` passed 5,241/5,241 with local HTTP enabled
  (`temp/glb-vrm/lambda-baseline-many-morph.log`); the resulting executable
  SHA-256 is `f871776922a3d0692cdfb23452797ef20ac87c77cad84a3ef1675d860ad0ba25`.
  Shared Radiant source changed during the run, so this result qualifies the
  built artifact rather than the final concurrent renderer source.
  The later `make test-radiant-baseline` reported 8,227 passed, two failed,
  295 partial and 20 skipped (`temp/glb-vrm/radiant-baseline-many-morph.log`).
  The failures are the Scene3D generation assertion
  ([RI-314](../Radiant_Issue_Ledger.md#ri-314)) and intermittent chart
  dashboard ([RI-311](../Radiant_Issue_Ledger.md#ri-311)). A concurrent build
  overlapped and `scene3d.cpp` changed between the recorded source hashes, so
  the run does not qualify a stable final snapshot.
  The later input-owner baseline ran with loopback enabled and failed the two
  known native DOM cases ([LI-140](../Lib_Input_Issue_Ledger.md#li-140)) and
  Bootstrap CSS round-trip ([LI-139](<../Lib_Input_Issue_Ledger (fixed).md#li-139>));
  its 80/80 model cases passed (`temp/glb-vrm/input-baseline-many-morph.log`).
  After fixing LI-139, the input baseline was rerun: Bootstrap and all 56 CSS
  round-trip tests pass, as do all 80 model tests; only the two LI-140 DOM
  assertions remain failing (`temp/glb-vrm/input-baseline-after-css.log`).
  `scene3d_glb_package`, `scene3d_format_result_type` and `scene3d_formats`
  pass in auto, JIT and interpreter (3/3 per tier; `temp/glb-vrm/type-*.log`).
  Three focused pre-M3 lambda-input model/export tests passed, including the
  then-expected rigged-export rejection. Those older checks
  do not qualify M0 or M1 in full. `GlbViewerControls` passes 49/49 assertions
  with the offscreen native GLFW host (`temp/glb-vrm/glb-cli-native.log`). The
  The current loopback-enabled Lambda baseline passes 5,231/5,231
  (`temp/glb-vrm/lambda-baseline-current.log`), before the later look-at,
  automatic-mask and spring package changes. An earlier baseline also passed
  before the VRM fixture was replaced; its package tests pass on all three execution tiers with the
  replacement (`temp/glb-vrm/requalified-*.log`).
  After M2 reader changes, five focused native model tests pass and GLB/VRM
  package goldens pass on auto/JIT/interpreter (`temp/glb-vrm/vrm-*.log`).
- **Format result:** the compiler result-type defect is fixed and covered by
  the Lambda and Test262 baselines. See [the archived Lambda issue](<../Lambda_Issue_Ledger (fixed).md#glb-format-result-has-an-incorrect-static-type>).
- **Fixture inventory:** `test/scene3d/assets/viewer.glb` SHA-256
  `eb614cd5fe93563edb3751738de386c14265d80d7f064719312c8e636159e02b`;
  `test/demo/scene3d/assets/loading/articulated.gltf` SHA-256
  `18b2b2118ef1a0204cbaff8940852bf6e13399e2347dbed3af4914ab47c6c84d`
  is generated CC0 per its sibling README. The generated metadata-only VRM
  fixture has SHA-256 `bfa52b8697dd638f70eafeca2c80bb70b05340f6dfb207b42eded70220083019`;
  it is not a renderable conformance model. Obtain or generate separately
  licensed VRM and VRMA avatar fixtures for the remaining milestones. The
  CC0 `avatar.vrm` loader fixture has SHA-256
  `e9077d81ac5798c0e05c4c86568af42a7e512004981ddf2b831f890a8c67a3d3`.
  Both fixtures have explicit permissive VRM metadata. The external-buffer
  VRM and binary hashes are `41a1d97a59cd9f07c4a6a4d92c793a59028bd8b1f55e8711314294f8dc81e20a`
  and `fb8a5f2a2082a94888ba22d62662c5b1840b666196b5db89dac0981c2e641fdb`;
  the external-image VRM and PNG hashes are
  `58f4fca8021f9b152a87d11f037404467e6e1ff166ee585b8be6932b0575ecd1` and
  `bc3dd2496ab5917561afbcbbf8537c1bacd17230a4822f042b75c9b55daec533`.
  The head-weighted skin fixture is
  `c04dd0a80dbf95f6ecdc0a576d795bbe66b5267ff7e80ed527d8e25eab9f6bbb`;
  the all-head fixture is
  `24ada72870cef9b378baeaa2d0dccbaeb940d4bbe91d80e5195bb5ee1dbffc79`.
- **Independent loader:** Three.js 0.186.0 was extracted from the local npm
  cache; its archive SHA-256 is
  `61eeff9d7616005c9a481c796f52287d81fbbbc0d55eaca5565322924252c1aa`.
  It is distinct from the repository's 0.186.1 pin; the fixture replay and
  scripts are under `temp/glb-vrm/oracle/`. The separate VRM oracle uses
  three-vrm 3.5.5 and Three.js 0.180.0, installed under
  `temp/glb-vrm/three-vrm-oracle/`; its npm lock SHA-256 is
  `f91cea8be51485b8f1afd4a3096dbe36da788b0ef811fe53b816b6881a52db31`.
  The Khronos validator lock SHA-256 is
  `e0472988d7e2982abffd65a65a90ec424ef0623b6707186a5d636dc150a7a16e`.
- **Test262:** the current `make test262-baseline` passed 40,261/40,261,
  with 2,652 skipped and no baseline regressions
  (`temp/glb-vrm/test262-current.log`). The later integrated run after the
  exporter and CSS changes also passed 40,261/40,261, with 2,652 skipped and
  zero regressions (`temp/glb-vrm/test262-many-morph.log`); selected runtime,
  renderer and input source hashes match before and after, and the release
  executable SHA-256 is
  `9dd781a0c8b99a37f5d9b2e82159e3a4f8e3f3aa9647ab75c5e71b4e121d5000`.
- **Input baseline:** the initial build failed on a stale CSS test field;
  [LI-137](<../Lib_Input_Issue_Ledger (fixed).md#li-137>) fixes it. The rerun
  reached the suite but failed nine HTTP tests with sandbox-denied loopback,
  four physics tests using the retired root tag (now fixed and focused green
  in [LI-138](<../Lib_Input_Issue_Ledger (fixed).md#li-138>)), and the known
  Bootstrap CSS round-trip defect ([LI-139](<../Lib_Input_Issue_Ledger (fixed).md#li-139>)).
  Two GLB tests were built against an older archive while sources changed;
  rebuilding and rerunning them passes (`temp/glb-vrm/container-focused.log`).
  A subsequent loopback-enabled run used matching source and passed all 70
  model tests, but still failed Bootstrap CSS and two native DOM tests
  ([LI-140](../Lib_Input_Issue_Ledger.md#li-140)); the aggregate remains
  failed (`temp/glb-vrm/input-baseline-loopback.log`). The current native
  aggregate has the same three failures (`temp/glb-vrm/input-native-current.log`).
  The later loopback-enabled input baseline after the outline changes again
  reports only the two LI-140 DOM failures (`input-outline-baseline.log`);
  it precedes the additional outline-mode type check.
  The root `make test-input`
  target later stopped on the documented 12 AsciiDoc/man/Typst prose
  round-trip failures (31/43 script-format checks pass;
  `temp/glb-vrm/input-baseline-current.log`, `doc/Script_Formats_Support.md`).
  The current focused owner model suite passes 77/77, and 12 package tests
  pass in each tier (`temp/glb-vrm/external-final-native.log`,
  `external-final-tier-*.log`); five viewer replays pass
  (`temp/glb-vrm/external-final-view.log`).
- **Radiant baseline:** the current aggregate reported 8,207 passes, 295
  partials, 20 skips and one failure in the new automatic-mask replay
  (`temp/glb-vrm/radiant-baseline-current.log`). That replay sought the clip,
  which disables automatic ticking, without re-enabling it. The corrected
  replay explicitly resumes the scheduler and passes its animation-continuity
  assertion (`temp/glb-vrm/auto-mask-continuity.log`); rerun the aggregate.
  The earlier offscreen native run reported 8,202 passes,
  295 partials, 20 skips and one failed chart-dashboard view test
  (`temp/glb-vrm/radiant-baseline.log`). Its immediate focused replay passed;
  the cause remains unconfirmed ([RI-311](../Radiant_Issue_Ledger.md#ri-311)).
  The run predates the float32 export and inferred-bind fixes. Since the
  shared math extraction, 35 animation unit tests, 660 Scene3D unit tests and
  three GLB/VRM/imported-asset viewer tests pass
  (`temp/glb-vrm/shared-animation-test.log`,
  `temp/glb-vrm/inferred-scene-units-native.log`,
  `temp/glb-vrm/inferred-view-tests.log`).
- **Next:** finish retained-document editing and broaden skin/export coverage.
  Continue M0/M1 qualification and VRM rendering/animation; revisit the aggregate
  gates. `humanoid_nodes` now recognizes only the canonical role list while
  retaining unknown `humanBones` properties. The inferred-bind regression
  failed before the fix (`temp/glb-vrm/inferred-before.log`) and now passes.

## 1. Baseline, boundaries and compatibility

| Present component | Implementation task |
|---|---|
| `lmd/package/scene.ls`, `scene/asset.ls` | `scene.load` is a multi-format facade; retain OBJ, MTL, A3D, STL and PLY behavior. Route GLB/glTF package operations through shared code without cyclic imports or a second decoder. |
| `lmd/package/scene/document.ls`, `viewer.ls` | Reuse viewer controls and scene projection; move GLB-specific orchestration behind `scene.glb` while retaining compatible document entry points. |
| `lambda/main.cpp`, `lambda/runtime/lambda-eval.cpp` | Preserve `view`, `convert`, and `format(scene, 'gltf'/'glb')` contracts. CLI and builtins cross existing native boundaries; they must not import Lambda scripts into lambda-input. |
| `lambda-input/lambda/input/input-scene3d-gltf.cpp`, `input-scene3d-*` | Reuse binary decoding and bounded resource acquisition. The present scene converter is a lossy projection and cannot alone represent an editable GLB. |
| `lambda-input/lambda/format/format-gltf.cpp`, `format.h` | Extend the native formatter and document serialization entry point. Share encoding primitives; do not fork a VRM-specific GLB writer. |
| `scene.motion`, Radiant Scene3D animation/rendering | Reuse skeletons, tracks, retargeting and document host state. Add missing avatar behavior behind explicit scene/host interfaces. |

Package consolidation means a **single Lambda-facing GLB owner**, not moving
native codecs or Radiant into a Lambda package. Existing public paths stay
compatible and delegate to shared operations; callers of all supported asset
formats must continue to work. A failed migration must leave the old operation
and its errors intact, not substitute a silent fallback. The native code must
not depend on the Lambda runtime (**D9.1.3v2**). Use `lambda.scene.glb` and
`lambda.scene.vrm` as the shipped package paths (**D9.3.4**).

## 2. Proposed data and API contracts

The exact names and signatures below are implementation targets, not existing
APIs or settled language rulings. Resolve the design's open decisions and
document the actual signatures before publishing them.

1. **Document layer.** A retained GLB/glTF document holds source JSON
   structure, typed buffer content and resource identities, extras, unknown
   extension payloads, source version and provenance. Keep distinct identities
   for nodes, meshes, skins, materials, accessors and animation records even
   when names repeat. Own decoded data under the Input owner (**D5.1.3**).
   Validate GLB headers, chunk order/length, declared ranges, alignment,
   indices and dependency sizes before constructing a usable document.
2. **Scene projection.** `glb.scene(document, options)^` is the proposed
   conversion into existing `<scene>`/group values. Return a source-to-scene
   identity map and diagnostics with the projection, or define an equivalent
   structured result. Do not claim the scene alone retains all document data.
3. **Package facade.** Proposed operations: `glb.open(source, options)^`,
   `glb.validate(document)^`, `glb.scene(document, options)^`,
   `glb.edit(document, edits)^`, and `glb.encode(document, options)^`.
   Reuse normal input/output services rather than introducing a new network
   path; keep pure value transformations and effects within existing rules.
   Explicitly document accepted URL, binary and in-memory inputs after testing
   the existing service contracts.
4. **Editing and identity.** An edit creates a new validated value or a
   structured error. Deletion/reordering must update every known reference,
   reject dangling references, and account for shared resources. Unsupported
   opaque extension data may be retained only when the operation can establish
   that its embedded references remain valid; otherwise fail explicitly.
   No silent data loss for unsupported required or optional extensions.
5. **Serialization modes.** Preserve a compatible `scene` export path for
   existing callers and add a document-backed GLB path for faithful edits.
   Explicitly select embedded versus external resources and source versus
   target version. A self-contained GLB embeds image and buffer bytes, with
   MIME types, buffer views, padding and lengths validated. Missing resources
   fail with identity and source context. Unchanged inputs need semantic, not
   byte-identical, round trips.
6. **VRM facade.** Proposed `vrm.open`, `validate`, `scene`, `pose`,
   `expression`, `edit` and `encode` operations wrap the same GLB document;
   return version, metadata, supported profile and diagnostics. Interoperate
   with `scene.motion` via explicit humanoid-node mapping, never by assuming
   authored node names identify VRM roles. Saving a VRM is separate from
   saving a generic `.glb` and validates the requested VRM version.

## 3. Reference implementations and evidence

The normative format authorities are [glTF 2.0](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html),
[VRM 1.0](https://github.com/vrm-c/vrm-specification/tree/master/specification/VRMC_vrm-1.0),
and [VRM 0.x](https://github.com/vrm-c/vrm-specification/tree/master/specification/0.0).
Use [pixiv/three-vrm](https://github.com/pixiv/three-vrm) as a behavioral and
visual reference for the loader, humanoid, expressions, look-at, spring bones,
constraints and MToon. Its [examples](https://github.com/pixiv/three-vrm/blob/dev/packages/three-vrm/examples/index.html)
and [VRM animation example](https://github.com/pixiv/three-vrm/blob/dev/packages/three-vrm-animation/examples/loader-plugin.html)
provide concrete scenarios. Its documented loader is a Three.js `GLTFLoader`
plugin; this plan does **not** assume it supplies a VRM exporter. Validate
export with the format schemas, an independent GLB validator and an independent
VRM authoring/validation tool that can actually save and reopen VRM.

Before qualification, pin exact three-vrm/Three.js commits or releases,
validator and reference-tool versions, fixture revisions, licenses and hashes.
Reference JS belongs only in test tooling (**D9.3.6v2**). Native Lambda/VRM
runtime must not require three-vrm, Node or LambdaJS. Do not alter vendored
dependencies. Record any differences from reference behavior and whether the
spec permits them; don't turn a visual mismatch into an unsupported claim of
parity.

## 4. Milestones and gates

M1–M7 are started; no milestone gate has passed in full. Each gate needs executable commands,
inputs, tested build/commit, logs and pass/fail counts in this record. A later
milestone does not retroactively close an earlier failing gate.

### M0 — Contracts, inventory and baseline

- Inventory current import/export, native limits, public callers, existing
  fixture licenses and exact capabilities of reference tools. Record baseline
  outputs for representative static, rigged and animated models, including
  existing failure diagnostics and resource references.
- Resolve the linked design's document shape, source-to-scene mapping,
  editing/reference policy, effect boundaries, export options and VRM version
  semantics. Identify any missing normative decision before coding.
- Pin self-contained fixtures and reference tools; establish a repository-local
  temporary and evidence directory under `temp/` and independent comparison
  harnesses. Do not download or redistribute models without suitable terms.

**Gate:** contract and fixture inventory reviewed against current code; an
automated baseline demonstrates current success and rejection paths, and the
selected independent exporter/validator is shown to support VRM output.

### M1 — Consolidate the Lambda GLB surface

- Add `lmd/package/scene/glb.ls` and factor shared asset/viewer code so the
  GLB path and facade are the single package-level owner. Keep generic asset
  support under `scene.asset`; avoid an import cycle. Make the viewer and CLI
  dispatch reach shared GLB logic via appropriate Lambda integration layers.
- Maintain `scene.load`, `lambda view model.glb`, current options, error
  behavior, camera controls and animation controls. Keep generic glTF JSON
  loading and all non-glTF formats functional. Document explicit compatibility
  wrappers and how callers migrate.

**Gate:** package import and compatibility tests exercise GLB, glTF JSON and
each existing non-glTF format; compare viewer framing, controls and clip
playback before/after. No second GLB parser or duplicate formatter is added.

### M2 — Retained document and resources

- Add a lambda-input native document parser/serializer interface backed by
  shared GLB and glTF validation rather than projecting immediately to a scene.
  Preserve all supported core records, image/buffer payloads, identities,
  `extras` and opaque extension objects. Track source-to-projection references.
- Implement bounded data/external resource acquisition, diagnostics and
  resource embedding using existing Input ownership and host policy. Establish
  valid GLB framing, alignment, buffer views and MIME types. Define explicit
  handling for unknown chunks/extensions and unsupported required features.
- Add minimally useful validated document edits for transforms, hierarchy,
  materials and metadata. Reconcile indices consistently; fail safely on
  opaque references that cannot be remapped.

**Gate:** original → document → GLB → independent validator → reopen compares
scene graph, resources, bytes, extras, extensions and references for static
fixtures. Test two nodes with duplicate names and shared resources, PNG/JPEG
embedding, external resources and absent/oversized/malformed inputs. Verify
errors rather than lossy export for unsafe edits and unknown references.

### M3 — Complete the animated GLB export profile

- Extend `format-gltf.cpp` or shared lambda-input writer primitives to emit
  skins, joint hierarchies, inverse-bind matrices, JOINTS/WEIGHTS, morph target
  deltas/weights, animation samplers, channels and supported interpolation,
  including STEP, LINEAR and CUBICSPLINE tangents. Write valid accessor
  component types, strides, indices, bounds and alignment.
- Cover multiple scenes/nodes/meshes, material assignments, images, cameras,
  lights and currently supported extensions; share resources where appropriate.
  Document exact point/line, compression and extension support. Preserve the
  original data when possible; if the scene projection lacks it, export via
  the retained document or report the loss explicitly.
- Preserve `format(scene, 'glb')` compatibility while removing only those
  rejections for which the relevant representation is complete. Do not fake
  animation by exporting a single posed frame.

**Gate:** static and animated fixtures independently validate, reload in both
Lambda and an independent glTF viewer, and compare hierarchy, materials,
embedded textures, skins and morphs. At rest and multiple fixed times, compare
world transforms and skinned/morphed vertices with an independent evaluator;
include cubic endpoints and midpoints, quaternion normalization, duplicate
names, shared skins and multiple clips. Existing deliberate rejections remain
tested until actually supported.

### M4 — VRM 1.0 document, validation and viewer

- Add `lambda.scene.vrm` atop M2/M3; recognize VRM content by its versioned
  extensions, not the file suffix alone. Parse and validate `VRMC_vrm`:
  metadata/license, humanoid roles and required ancestry, first-person,
  expressions and look-at. Retain `VRMC_materials_mtoon`,
  `VRMC_springBone` and `VRMC_node_constraint` data, with explicit capability
  diagnostics until the corresponding runtime support lands.
- Add `.vrm` to CLI view dispatch and MIME/input handling through the proper
  owners. Reuse `scene.glb` and the existing viewer. Show metadata and
  warnings, frame the avatar, and preserve viewing state; distinguish generic
  preview from complete VRM behavior. Add an editable metadata/role view with
  validation and preserve the original version.
- Implement MToon rendering in Radiant according to the
  [MToon specification](https://github.com/vrm-c/vrm-specification/tree/master/specification/VRMC_materials_mtoon-1.0):
  shade, lighting, outline, rim, maps, UV animation, transparency and ordering.
  Publish exact rendering support and diagnostics for any missing features.

**Gate:** valid and invalid VRM 1.0 samples, direct CLI view, metadata and
humanoid inspection, and MToon fixture images are tested. Compare fixed camera,
lighting and texture settings with pinned three-vrm; report numeric pixel
criteria and unsupported features. A generic glTF fallback cannot count as an
MToon or VRM pass.

### M5 — VRM animation and interaction

- Map humanoid roles and rest poses to `scene.motion`; test retargeting
  across distinct proportions and rest frames. Implement preset/custom
  expression bindings, override rules, blink, gaze and first-person behavior.
- Implement node constraints and spring chains/colliders. Define and test the
  actual evaluation order of authored clips, retargeting, expressions, look-at,
  constraints and spring steps against the VRM specs and pinned reference.
  Deterministic fixed steps, pause, resume, seek/reset, time discontinuities,
  teardown and re-render state must be explicit. Do not claim exact parity
  where the specification permits different simulations.
- Support VRM Animation (`.vrma`) through a versioned extension profile and
  the shared animation pipeline, including humanoid, expression and look-at
  tracks when supported. Provide viewer controls and a Lambda example.

**Gate:** fixed-time joint transforms, expression weights and morph/material
results compare with an independent reference; compare spring behavior using
documented tolerances and identical frame steps. Test expression overrides,
blink/look-at conflicts, constraint cycles, collider behavior, clip mixing,
seek and repeated runs. Exercise VRMA on two different avatars, including
retargeting and malformed/missing roles. Test interactions in the real viewer.

### M6 — VRM export and round-trip editing

- Serialize VRM 1.0 extension records and references into the GLB document;
  save metadata, humanoid mapping, first-person, expressions, look-at, MToon,
  constraints and springs without baking transient preview state into the
  source. Embed required resources under the chosen policy.
- Support validated edits of those fields and existing GLB scene data; retain
  undo/redo and a clear dirty/save boundary in the viewer. Ensure changes to
  shared nodes, materials, textures and morph targets update all VRM references
  or fail precisely. Preserve license metadata; display it without asserting
  that the tool enforces usage terms.

**Gate:** load → edit → export → independent schema/VRM validation → reopen
in an independent VRM tool → reload in Lambda; compare all relevant structured
fields and binary resources. Render and animate the exported avatar, compare
key poses and expressions, and check MToon and springs. Test unchanged and
edited assets, embedded textures, unknown extensions, broken references and
explicit refusal of lossy export. A renamed GLB is not a VRM export pass.

### M7 — VRM 0.x and version conversion

- Implement version-specific VRM 0.x loading, rendering/animation adapters,
  metadata and export using its own schema and coordinate conventions. Keep
  source version by default; provide explicit 0.x ↔ 1.0 conversion only when
  mapped fields are validated and every unsupported or lossy difference is
  reported. Do not silently downgrade metadata, materials or rig semantics.

**Gate:** independent 0.x fixtures load, animate, export and reopen in a tool
that supports that version. Exercise both conversion directions, document
non-equivalent cases and verify explicit diagnostics; verify that 1.0 behavior
and round trips remain unchanged.

## 5. Cross-cutting verification and completion

- **Test levels:** focused lambda-input model tests, Lambda package scripts
  with paired golden files, native Scene3D units, real viewer/event tests and
  independent validators/renderers. Test boundary ownership and lifetimes,
  malformed sizes and references, cycles, resource limits and error messages.
  Include tests for saved output from actual viewer edit actions.
- **Regression:** run focused checks per milestone; at major milestones and
  session end run `make test-lambda-baseline`, `make test262-baseline` when
  Lambda runtime changes, and `make test-radiant-baseline` when Radiant changes.
  Use `make test-scene3d` for affected viewer/rendering behavior and the
  repository's input-test gate for lambda-input changes. Report focused and
  aggregate results separately; qualify platform and graphics availability.
- **Independent evidence:** preserve tool versions, commands, fixture hashes,
  validation output and captured images under the task's evidence directory.
  Compare semantic structures and animated transforms as well as pixels.
  Use generated or redistributable fixtures with provenance and licenses.
- **Documentation:** update the linked design, package/CLI/format references
  and support matrix only as each capability is implemented and verified.
  Update formal rulings and regenerate the index if a ruling actually changes.
  Record owner-local defects in the appropriate issue ledger.
- **Completion:** all milestones have passing gates or explicitly listed open
  defects; claimed profiles match actual test evidence. Partial VRM or static
  GLB support is not reported as complete animated round-trip support.

## 6. Dependencies and risks

M1 can precede M2, but M3 depends on the retained-document/resource decisions
in M2 for lossless workflows. M4 depends on the retained extension model;
M5 depends on the avatar model and native rendering contracts. M6 requires
M3–M5 for end-to-end claims. M7 follows versioned M4–M6, although 0.x fixtures
should inform M0. Other practical risks are shared index remapping across
unknown extensions, complex MToon transparency, spring state across seeks,
texture lifetime and memory bounds, and differences between spec-required
behavior and reference-specific behavior. Track actual defects in the owning
ledger instead of weakening validation or hiding them in this plan.
