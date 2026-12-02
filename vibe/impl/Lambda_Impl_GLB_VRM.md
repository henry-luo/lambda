# GLB and VRM — implementation plan

**Status:** planned, 2026-12-02; no milestone below is implemented by this
plan. **Design:** [Radiant_Design_GLB_VRM.md](../radiant/Radiant_Design_GLB_VRM.md).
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

- **Updated:** 2026-12-02; `/Users/henryluo/Projects/Lambda-opus`, branch
  `master`, base `dacef1860`; worktree has unrelated and prior documentation
  changes. Inspect current status before implementation; preserve those edits.
- **Settled scope:** the three goals above, including VRM export and the
  editing/round-trip workflow in the linked design. Package code is Lambda
  Script; native input/formatter code is lambda-input; rendering is Radiant.
- **State:** plan only. Current GLB support remains `scene3d.load` →
  `scene3d.asset` → native `scene3d-asset`; the viewer entry is
  `scene3d.document.render_document_file`. Native static export uses
  `format_gltf_bytes`; skin, morph and animation export are rejected and image
  URIs remain references. Neither new package exists yet.
- **Proposed, not ratified:** detailed API shape, source-document schema,
  extension-safe editing and deterministic animation ordering in §§2–4.
  Resolve the linked design's open questions before locking public interfaces.
- **Verification:** repository source and current design inspected for this
  plan; no implementation builds, fixture runs or baseline tests were run.
  No implementation failure has been investigated in this task.
- **Next:** M0: inventory and pin reference tools/fixtures, settle document and
  API contracts against the linked design, and record executable test gates.

## 1. Baseline, boundaries and compatibility

| Present component | Implementation task |
|---|---|
| `lmd/package/scene.ls`, `scene3d/asset.ls` | `scene3d.load` is a multi-format facade; retain OBJ, MTL, A3D, STL and PLY behavior. Route GLB/glTF package operations through shared code without cyclic imports or a second decoder. |
| `lmd/package/scene/document.ls`, `viewer.ls` | Reuse viewer controls and scene projection; move GLB-specific orchestration behind `scene3d.glb` while retaining compatible document entry points. |
| `lambda/main.cpp`, `lambda/runtime/lambda-eval.cpp` | Preserve `view`, `convert`, and `format(scene, 'gltf'/'glb')` contracts. CLI and builtins cross existing native boundaries; they must not import Lambda scripts into lambda-input. |
| `lambda-input/lambda/input/input-scene3d-gltf.cpp`, `input-scene3d-*` | Reuse binary decoding and bounded resource acquisition. The present scene converter is a lossy projection and cannot alone represent an editable GLB. |
| `lambda-input/lambda/format/format-gltf.cpp`, `format.h` | Extend the native formatter and document serialization entry point. Share encoding primitives; do not fork a VRM-specific GLB writer. |
| `scene3d.motion`, Radiant Scene3D animation/rendering | Reuse skeletons, tracks, retargeting and document host state. Add missing avatar behavior behind explicit scene/host interfaces. |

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
   with `scene3d.motion` via explicit humanoid-node mapping, never by assuming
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

All milestones start **not started**. Each gate needs executable commands,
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
  support under `scene3d.asset`; avoid an import cycle. Make the viewer and CLI
  dispatch reach shared GLB logic via appropriate Lambda integration layers.
- Maintain `scene3d.load`, `lambda view model.glb`, current options, error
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
  owners. Reuse `scene3d.glb` and the existing viewer. Show metadata and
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

- Map humanoid roles and rest poses to `scene3d.motion`; test retargeting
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
