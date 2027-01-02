# GLB and VRM in Lambda Scene

**Status:** implementation in progress, 2026-12-02. Existing behavior and
remaining proposed capabilities are identified separately.
**Scope:** loading, viewing, animation, editing and export of binary glTF and
VRM avatars through Lambda packages and Radiant. This record refines the
[Scene3D asset design](Radiant_Design_WebGL.md#15-asset-loading-into-native-scenes);
it does not revise a formal ruling. The proposed delivery milestones and gates
are in the [GLB and VRM implementation plan](../impl/Lambda_Impl_GLB_VRM.md).

**Spec linkage:** **D9.3.4** governs shipped package paths; **D9.1.1v4** and
**D9.1.2v2** assign native input, resource acquisition and rendering ownership;
**D9.5.6v2** governs the Lambda–Radiant contract; **D5.1.3** governs Input-owned
data; **S12.1.1v5** governs pure functions. Package and demo runtime code stays
in Lambda Script (**D9.3.6v2**). The detailed interfaces below are a proposal,
not a claim that these formal rulings mandate a specific API.

## 1. Goal and format relationship

Provide a coherent Lambda workflow to load, inspect, view, animate, edit and
export GLB and VRM while preserving the information needed for a reliable
round trip. GLB is the binary container for glTF 2.0. VRM uses that container
with avatar-specific extensions; a generic glTF rendering of a VRM does not
by itself implement VRM behavior. Target VRM 1.0 first and plan explicit VRM
0.x import and export compatibility; do not silently treat the two extension
schemas or coordinate conventions as interchangeable.

Primary format authorities are the [glTF 2.0 specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html),
the [VRM 1.0 extension](https://github.com/vrm-c/vrm-specification/tree/master/specification/VRMC_vrm-1.0),
and the [VRM 0.x specification](https://github.com/vrm-c/vrm-specification/tree/master/specification/0.0).
The profile supported by an implementation must identify versions and
extensions, rather than claiming complete support from file extension alone.

## 2. Present support and ownership

`lambda.scene.glb` currently exposes loading, scene export and a preliminary
retained-document reader and writer. `lambda.scene.vrm` can inspect a VRM 1.0
metadata envelope; it does not yet validate or render a complete avatar.
A bounded TRS edit preserves node indices and chunks for unextended nodes;
reference-aware hierarchy and material editing remain planned.
GLB support is shared across these existing components:

| Component | Current responsibility |
|---|---|
| [`lambda.scene`](../../lmd/package/scene.ls) | Public `load` delegates to `lambda.scene.asset`; constructs and validates scenes. |
| [`lambda.scene.glb`](../../lmd/package/scene/glb.ls) | `load(source, options)` delegates to the shared asset loader; `encode(scene)` uses the native GLB formatter; `read_document(source)` and `parse_document(bytes)` retain the JSON map and ordered non-JSON chunks, and `write_document(document)` serializes them. The viewer uses the loader. |
| [`lambda.scene.asset`](../../lmd/package/scene/asset.ls) | Calls `input` with `scene3d-asset` (the existing native input type), then prefixes IDs and builds a scene group. |
| [`lambda.scene.document`](../../lmd/package/scene/document.ls) | Builds the viewer document, framing and controls; CLI dispatches `.glb` to `render_document_file` and `.vrm` to the explicitly labelled glTF core preview. An offscreen native replay covers core-preview pixels and glTF animation playback. |
| `lambda-input` | Native scene asset acquisition and GLB/glTF conversion; native glTF/GLB formatter. |
| Radiant | Native Scene3D rendering, interaction and animation playback. |
| [`lambda.scene.motion`](../../lmd/package/scene/motion.ls) | Character motion and humanoid role mapping, including VRM-named roles; this is not a VRM file loader. |
| [`lambda.scene.vrm`](../../lmd/package/scene/vrm.ls) | `read_document`, `parse_document` and `describe` expose a VRM 1.0 metadata envelope. `humanoid_nodes` checks required role presence and distinct in-range node indices; `check_metadata_fields` checks required metadata, scalar types and permissions without validating thumbnail content. `edit_metadata` updates supported description and permission fields while preserving other data. `write_document` checks metadata, humanoid hierarchy, expression and first-person references, spring indices and node-constraint sources before serializing retained chunks. It preserves external URIs by default, can embed supported local core resources on request, and is not full VRM schema validation. `preview_core` loads the generic glTF projection from captured bytes; the hierarchy check covers mapped ancestry and direct positive scales. Morph expression calculation and mounted-scene application support the subset described below. |

`vrm.load` returns the retained document, projected scene, role-to-source-node
indices and role bindings. `vrm.node_bindings` resolves a source node index to
projected IDs, identifying scene nodes, skin copies and represented mesh
primitives. These identities come from the importer and do not depend on
authored names. Split static primitives do not yet expose every generated
chunk as a primitive binding. The current projection is a glTF core preview;
the viewer applies supported morph, material color and texture-transform
expression bindings through sliders. Retained expression binary settings,
overrides and morph binding weights can be edited after projection checks.
Source-level `expression_material_colors` calculates base, emissive, MToon
shade, rim and MatCap factors; projected material updates use source identities and
preflight all targets together with morph and texture updates. Original texture
scale, offset and rotation are retained for expression evaluation. MatCap uses
generated coordinates and is excluded from expression UV transforms. Unsupported
material colors and unsafe texture projections are rejected. Look-at-space yaw and pitch can
drive supported expression bindings with the VRM range maps and expression overrides;
a world-space target can use a caller-supplied live look-at-space matrix.
Bone gaze supports both eye range maps with caller-supplied rest frames, and
can use a world target through a live look-at-space matrix. Retained look-at
fields and individual range settings can be edited with validation. Automatic
host tracking remains open. The first-person visibility API
handles explicit annotations and filters head-weighted triangles for imported
skins. Retained-document annotation edits validate mesh identities and preserve
other annotation fields. The viewer offers manual first- and third-person
visibility controls. The VRM 0.x API maps mesh-indexed annotations to every
node that uses the mesh and uses the legacy first-person bone for automatic
masking. The legacy viewer can edit those annotations and save them without
converting versions. Viewer pixel restoration passes after the initial surface
settles; independent comparison of automatic masking remains open. A
caller-driven world-space spring-joint step supports sphere
and capsule collision. `spring_profile` validates source chain identities,
collider groups and ancestry; `spring_world_colliders` resolves collider
offsets from caller-provided world transforms. Caller-driven joint steps also
accept a live center transform, and a host callback can supply updated frames
for an ordered source chain. Automatic playback and cross-chain scheduling
are currently limited to the VRMA path described below. Node constraint
profiles can be ordered and evaluated through caller-supplied live frames or
source-indexed local pose overrides, then applied to supported source-node
projection copies. Constraint source, weight and axis edits are revalidated
against the dependency graph. Matrix-backed nodes are explicitly rejected;
spring frames use composed world matrices for positive nonuniform scale. VRMA 1.0 source mappings and
glTF tracks can be loaded, sampled and retargeted using decomposed world rest
frames; the viewer offers path-based VRMA loading, play, pause, seek and reset.
Positive nonuniform rest scales are sampled, but strongly sheared frames can
yield non-unit rotations that the scene pose validator cannot apply. Matrix rest
joints and animated unmapped humanoid ancestors are rejected. Bone look-at
derives its eye rest frames from the retained document.
Supported node constraints are solved after retargeting each VRMA pose; their
automatic scheduling for other animation sources remains open.
MToon preview currently supports base and shade colors, shading shift and
toony factor under direct lighting, parametric rim color, Fresnel power, lift
and lighting mix, MatCap color, core base/normal/emissive maps, and shade, shift,
rim and MatCap textures with their transforms. Indirect light supports GI
equalization using the MToon specification's two-direction approximation for
hemisphere and image-based light. Outlines support world and
screen widths, a green-channel width texture, color and lighting mix, using
deformed geometry in a back-face pass. Controlled unanimated width comparisons
match pinned three-vrm, and a focused test exercises morph and skin deformation;
broader animation and lighting coverage remain under
verification. Blend queue offsets and optional
transparent depth writes follow the MToon ordering rules; legacy Unity queues
are mapped to relative MToon queues. It takes precedence over the unlit
fallback. UV scrolling and rotation use the scene clock and optional mask,
including outline width and alpha-tested shadow sampling. Controlled
half-second samples match pinned three-vrm; broader timing and UV-transform
coverage remains under verification. Outline and indirect lighting coverage remain incomplete;
the default linear blending also differs from display-space previews.
The loader emits a diagnostic. Projected MToon scenes refuse native GLB export
because they omit extension data; retained-document export preserves it.
Spring chains can be initialized and stepped from source-indexed local poses,
with dependency ordering and caller-owned simulation history. Existing spring
joint parameters can be edited without renumbering nodes or colliders. Animated spring
joint rotations and cyclic chain dependencies are currently rejected. During
VRMA playback the viewer advances supported chains after retargeting and
constraints at 1/60 s, with up to three catch-up steps per frame. Pause retains
history; seeking, resetting or looping resets it. Other playback sources do not
yet schedule springs automatically.
Core external buffers and PNG/JPEG images can be embedded as data URIs without
renumbering; extension-specific resources remain outside that operation.
The viewer can edit an avatar name, VRM 1.0 humanoid role mappings and first-person mesh annotations,
undo and redo retained-document edits, and save the VRM to an explicit path.
Role changes require playback to be paused and a loaded VRMA to be unloaded;
unloading restores authored transforms and the expression controls' current
weights before a mapping can change.
The retained GLB package also edits matrix-authored nodes with validated
decomposable matrices; animation targets and opaque animation extensions are
refused under the glTF node-transform rules (D9.3.4). Explicit
`node_matrix_to_trs` converts matrix nodes in an unextended
document, provided recomposition retains the transform; it refuses animated
targets and opaque extensions. Signed and zero scales are supported.
`node_trs_to_matrix` performs the reverse conversion under the same restrictions;
extended cases remain open.
It requires core embedding when the source
has external core resources; this does not embed resources referenced only by
extensions. Metadata edits can select an existing image as the thumbnail without
rewriting the retained image payload. The package can edit validated MToon
colors, numeric factors, outline mode and blend queues while retaining texture
records and binary chunks. The VRM 1.0 viewer edits numerical MToon factors by
source material index and projects each change immediately; undo and redo
restore both the retained document and rendered factor. Existing MToon texture
references can be retargeted without discarding their transforms or extras.
The package can add a reference to an existing texture or remove a supported
reference, refusing removal when it would discard opaque metadata. Creating or
deleting glTF texture records and viewer controls for other MToon edits remain
planned.
Retained VRM 1.0 export validates known MToon factors and texture references;
it preserves opaque optional extension records and is not a complete schema validator.
`lambda.scene.vrm.v0` retains VRM 0.0 metadata and legacy bone names, supports
bounded metadata edits and retained export, checks known legacy references,
secondary-animation field types and expression group/binding fields,
and projects the glTF core. The
viewer labels this as a core preview and displays its title, author and license;
it can edit and save the title with undo/redo and optional core embedding. It
rotates the 0.x forward direction for the viewer, while the package load keeps
the source orientation unless the caller supplies a transform. A bounded
render-only adapter maps VRM 0.x MToon colors, shading and texture transforms
to the current preview without changing the retained source. Mesh-indexed
legacy morph expressions map to source nodes and are available in the viewer;
supported base/emissive/shade/rim colors and texture transforms map by material
name, and unsupported material expression properties are rejected. VRMA
retargeting supports legacy rigs with authored bone rest rotations and
blend-shape or bone gaze with degree maps, including finite Hermite curves.
Legacy spring roots and
descendants use the same fixed-step viewer playback, with terminal tails and
colliders projected from the retained source. Asymmetric vertical bone gaze
uses the corresponding up and down maps. Malformed curves and opaque degree-map
extensions are rejected. For
positive VRMA pitch, pinned three-vrm 3.5.5 uses the up map instead of the
VRMA down convention. Other legacy materials and avatar behavior remain open.

Explicit `vrm.plan_version_conversion` and `vrm.convert_version` now cover a
bounded core-avatar profile in both directions. The caller supplies target
metadata and must accept the reported metadata replacement and scene-root
adjustment. One scene, humanoid roles, glTF core data and
`KHR_materials_unlit` are supported; source indices and binary chunks are
retained, thumb roles are mapped, and a half-turn adjusts the avatar forward
direction. Preset and custom morph expressions also convert both ways: 0.x
mesh bindings expand to every referencing node, and conversion to 0.x requires
matching bindings across all nodes sharing a mesh. First-person mesh
annotations use the same rule; a 0.x first-person bone must be the humanoid
head. Linear bone/expression look-at ranges and offsets convert both ways;
inferred legacy gaze defaults are reported. Legacy MToon and supported material
color/texture expressions project to 1.0 with explicit source-field and shading
loss reports. Supported 1.0 material expressions map to 0.x when every material
sharing a name has matching bindings. A bounded 1.0 MToon profile with UV0
textures and a shared, unrotated transform also maps to 0.x, with representable shading factors and zero queue offset;
the plan reports the approximation. Nonlinear legacy look-at curves, out-of-range inputs, unmapped
material or expression features, differing or rotated texture transforms and unrepresentable reverse MToon, unsupported spring profiles, constraints,
other extensions and opaque extras are refused until their semantics can be mapped.
The bounded 0.x-to-1.0 spring conversion expands roots into chains, maps sphere
colliders and adds explicit terminal nodes. It reports each source-field and
graph change and warns that multi-joint simulation can differ. In three-vrm
3.5.5, the added terminal's world matrix can be stale while its parent joint
steps, producing a measurable difference from the legacy implicit terminal.
The reverse conversion accepts direct chains with uniform active-joint settings,
unreferenced leaf terminals and sphere collider groups on a single node.
Legacy traversal simulates each terminal as an additional joint; that change is
reported, and referenced terminals and unrepresentable chains are rejected.
Ordinary edits preserve the source version. The metadata check does not assert
license rights (**D9.3.4**, **S12.1.1v5**).

Retained-document editing also supports node morph defaults, bounded material-factor changes and
source-index-preserving reparenting in a static, unextended single scene.
Unknown material extensions and animated, skinned or extended hierarchy edits
are rejected until their dependencies can be preserved safely.

The retained GLB reader accepts files up to 72 MiB. It checks container framing
and the glTF version, and copies its JSON and chunks into Input-owned values
(**D5.1.3**). It does not yet validate all glTF references or resolve external
resources. Empty chunks have no `data` attribute because empty binary values
are not admitted (**S2.2.2v2**).
The writer rejects non-JSON values, invalid chunk kinds, duplicate BIN chunks
and unaligned chunk data. It preserves unknown chunks and extension data but
does not validate references or guarantee that arbitrary edits produce a valid
glTF asset.

The [current import profile](#current-gltf-and-glb-import-profile)
includes a bounded set of glTF geometry, materials, skins, morphs and clips.
The [current export profile](#gltf-and-glb-export)
supports node transforms, skinning and multiple morph targets, subject to the
bind and instancing limits below. Scene import and rendering admit up to 2,048
morph targets per primitive, with at most 4,194,304 scalar components in each
position or normal delta stream (16 MiB of native floats per stream). Targets beyond two are blended per mesh
before drawing, including for shared geometry. Morph tangent targets are
explicitly rejected by scene import.
GLB embeds PNG/JPEG data-URI images; external image URIs remain references.
A renderable scene conversion is therefore not an editable, lossless GLB
document. VRM-specific loading, behavior and retained export currently cover
only the bounded profiles described above; full VRM support remains planned.

### Current glTF and GLB import profile

The following profile applies to glTF 2.0 JSON and GLB v2 scene conversion.
The shared asset-loading API and other formats are described in [WebGL §15](Radiant_Design_WebGL.md#15-asset-loading-into-native-scenes).

| Format | Native scene conversion | Explicit limits / omitted data |
|---|---|---|
| glTF 2.0 JSON / GLB v2 | Selected scene, node hierarchy and TRS/matrices, multiple primitives, triangles/strips/fans and selected unlit point/line modes 0/1/3, normals, UV0/UV1, RGB/RGBA colors, perspective/orthographic cameras, standard metallic-roughness factors (glTF defaults both to 1), base-color/metal-rough/normal/occlusion/emissive maps, normal scale, occlusion strength, opaque/blended/masked alpha with cutoff, tangents, skinning, inverse-bind matrices, relative position/normal morph targets, clips and channels. Extensions: `KHR_mesh_quantization`, `KHR_materials_unlit` (basic), `EXT_meshopt_compression`, `KHR_texture_transform` (independent per map, including its `texCoord` override), core `emissiveFactor` with `KHR_materials_emissive_strength`, `KHR_materials_clearcoat`, `KHR_materials_sheen`, `KHR_materials_transmission`, `KHR_materials_ior` (IOR ≥1), `KHR_materials_volume`, and `KHR_lights_punctual` (intensity divided by π). | Other required extensions are rejected; other optional extensions use the core fallback with warnings. UV sets beyond 0/1, line loops and point/line deformation, Draco and other `KHR_materials_*` shading extensions are unsupported. Unlit materials omit normal/emissive maps with a warning. Camera nodes keep stable occurrence IDs and node transforms; an explicit viewport camera ID overrides their default selection. Omitted perspective `zfar` remains infinite. GLB validates its JSON/BIN chunks and reuses this same conversion profile. Float `COLOR_0` components outside [0,1] are clamped, with one warning per asset, as MTL diffuse colors are (ruled 2026-11-20: exporters write facet multipliers slightly above 1, which Three.js draws unclamped). Application-specific `_NAME` vertex attributes (glTF 2.0 §3.7.2.1) of static triangle primitives import as the geometry's shader `attributes` entry `NAME`, unflipped, at most six (SH9); other primitives, invalid GLSL names, matrices and extra streams stay ignored with a warning. |

glTF buffer/image URIs resolve against the glTF URL. The VRM loader preserves
the captured document and resolves core resource URIs in a temporary projection;
binary callers must provide `source-uri` for external resources. Guarded remote
model dependencies are rejected pending a network capability (LI-147). Nested
local dependencies retain the caller's IO authority (**D11.1.2**, **D11.2.1**).
The loader uses the existing input and image services. Data URIs use the shared
base64 decoder. Missing dependencies produce input errors (**D9.1.2v2**).

**D10.1.12 (2027-01-02)** limits GLB and glTF textures to formats decoded by
the shared Lambda and Radiant image service. This keeps a model-specific
transcoder out of the release executable. Core image buffer views use PNG or
JPEG and become data URIs for the shared decoder. URI images use the same
codec registry. Radiant generates mipmaps when the sampler requires them.

Basis Universal and KTX2 are unsupported. If `KHR_texture_basisu` is required,
import fails even when a fallback exists. If it is optional, the loader warns
and reads the core `texture.source`. A referenced texture with no core source
fails. Re-export affected models with PNG or JPEG textures and remove
`KHR_texture_basisu` from `extensionsRequired`.

The glTF decoder supports little-endian signed/unsigned byte/short, unsigned
int and float components, normalized integer attributes, accessor/view offsets,
interleaved strides, and sparse overrides. It validates reference indices,
component encodings, declared buffer lengths, accessor bounds and increasing
sparse indices. Required `KHR_mesh_quantization` enables integer positions,
normalized signed byte/short normals, signed or unnormalized UVs, and signed
position/normal morph displacements. Dequantization uses the existing node or
skin transforms and copies decoded values into the destination Input (**D5.1.3**).
`KHR_texture_transform` remains per textureInfo: geometry UVs are not baked.
Both streams flip from glTF's top origin into native lower-origin coordinates.
The affine matrix is conjugated by that flip (`F · T · R · S · F`), including
rotation, negative/zero scale and offset. The transform's `texCoord` overrides
the core selector. See the [Khronos definition](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_texture_transform).
Authored tangents remain usable for unrotated/unscaled UV0 normal maps; other
normal-map frames come from the actual transformed UV derivatives. Without
normals, tangents are ignored and flat normals are generated. These are
Input-owned descriptions under **D5.1.3 / D5.5.2**, with native projection
ownership unchanged (**D5.5.1**).
`EXT_meshopt_compression` views decode once, before any accessor reads them, through a bounds-checked implementation of the extension's attribute, triangle and index codecs and its octahedral, quaternion and exponential filters (`lambda-input/lambda/input/input-meshopt.cpp`). Decoded bytes are loader scratch; accessors copy their values into the destination Input as before (**D5.1.3**). Fallback buffers are never read, so an optional meshopt extension still decodes the compressed data. Only bitstream version 0 attributes and version 1 index streams, the versions this extension defines, are accepted.

Resource limits include 64 MiB per glTF buffer or HTTP scene-asset response,
8,388,608 decoded components per accessor, 1,048,576 source vertices and
8,388,608 source indices. Static primitives split into draws of at most 262,144
vertices and 1,572,864 indices, retaining every triangle and attribute seam.
Missing static glTF normals produce flat per-face normals (glTF §3.7.2.1),
with zero-area faces omitted. Polygon corners remain bounded at 4,096,
glTF nodes at 4,096 and hierarchy depth at 64. Native deformation retains 256 bones per
skeleton (including joint ancestors; a float palette texture since 2026-10-21, Lambda_Pkg_Motion.md
§9.1), four normalized influences per vertex, and two relative morph targets. A clip holds at most
1,024 tracks. A glTF source clip admits at most 1,024 authored channels; channels
expanded to scene nodes, skeleton copies or morph primitives count separately
against the native track limit. Both limits are checked before appending their
respective records, with no channel or generated track dropped. An animation
state retains at most 1,048,576 decoded numeric components (8 MiB of doubles);
bit-identical immutable times, values and tangents share storage within that
source generation, while track bindings and playback remain independent.
Oversized animated primitives report a limit error. Singular matrices and zero-scale poses
are unsupported by the native transform path. These limits are separate from
whether their raw data maps naturally into Lambda.

It is a supported-profile loader, not a complete glTF schema
validator. Raster sampling honors glTF wrap and min/mag filters, generates
mipmaps when requested, and accounts for their GPU storage. glTF's top-origin
UVs convert to the native raster convention; OBJ UVs already use that convention.
Materials carry `alpha-mode: 'opaque'`, `'blend'` or `'mask'`; glTF's default
`OPAQUE` ignores factor, texture and vertex alpha, `BLEND` uses the ordered transparent
pass, and `MASK` tests their multiplied alpha before opaque output and discards fragments below `alphaCutoff` (default 0.5). A zero
glTF cutoff becomes opaque in the native profile. See the
[glTF alpha-coverage specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#alpha-coverage).

The importer remaps glTF joint indices to native skeleton preorder and includes
joint ancestors, retaining their animation channels. This avoids replacing an
authored bind with a guess from the current hierarchy.

Per the [Khronos glTF 2.0 specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html),
`STEP` maps to shared discrete sampling, `LINEAR` to linear/vector or quaternion
SLERP, and `CUBICSPLINE` to shared Hermite sampling. Hermite tangents are
derivatives per second; the sampler multiplies them by the segment duration
and normalizes sampled quaternion results. Native `hermite` tracks carry one
`in-tangents` / `out-tangents` value per value component, unlike Bezier's absolute
time/value pairs. The evaluator, mixer, actions, scheduler, seek, and context-loss
lifetime are the existing SVG/native animation machinery from [WebGL §8](Radiant_Design_WebGL.md); only the
native draw path consumes the resulting bone matrices and morph weights.

### glTF and GLB export

`format(scene, 'gltf')` returns a glTF 2.0 JSON string with its geometry buffer in a data URI; `format(scene, 'glb')` returns GLB 2.0 bytes as a binary value. `lambda convert model.obj -t glb -o model.glb` loads any supported model through `scene3d-asset` (`-f` names the source format) and writes the result. The exporter lives in `lambda-input/lambda/format/format-gltf.cpp`, below the runtime and Radiant (**D9.1.1v4**), and reads the same vocabulary the renderer draws. Box and plane geometry come from the shared generator in `lib/mesh_primitive.h`, and buffer geometry without normals receives the renderer's area-weighted normals, so an exported scene shades as it rendered.

| Scene element | glTF |
|---|---|
| `<scene>` / any other root element | A scene with an `id` or transform becomes a root node; otherwise its children are root nodes. Other elements become a root node. |
| `<group>`, `<rigid-body>` | Nodes with TRS or `matrix`; Euler XYZ becomes a quaternion |
| `<mesh>` and its geometry/material | Node with one mesh primitive (POSITION, NORMAL, TEXCOORD_0/1 flipped to top-origin, linear RGB/RGBA COLOR_0, optional TANGENT with handedness preserved, `uint16`/`uint32` indices, and each shader `attributes` stream as `_NAME`); shared geometry/material pairs share a mesh. Relative position/normal morph targets and node weights import and render within the budgets above; the exporter also writes multiple targets. |
| `<points>`, `<line-segments>`, `<line>` | Buffer geometry with an untextured basic material and default unit screen size exports as modes 0, 1 and 3 respectively. Positions, optional normals and vertex colors, and indices are retained; shared geometry is cached separately for each topology. glTF does not specify identical point and line rasterization across viewers. |
| `<skeleton>`, `<bone>`, `<bone-group>` and skin attributes | A skin with preorder bone joints, inverse-bind matrices, `JOINTS_0` and `WEIGHTS_0`. Transform-only `bone-group` nodes retain their hierarchy and animation without consuming palette entries. An omitted inverse bind is inferred from the authored bone and mesh world transforms, matching Radiant. Skinned meshes share one skin when their skeleton and stored float32 inverse binds are equal; inferred binds differ between meshes with different world transforms, which then keep separate skins. The loader accepts at most 16 skins per file. |
| `instances` | One child node per instance matrix |
| Physical / standard / Lambert / basic material | Standard `pbrMetallicRoughness` factors; Lambert exports metalness 0/roughness 1, basic also uses `KHR_materials_unlit`. Linear base color and opacity; `OPAQUE`, `BLEND` or `MASK` with cutoff; automatic transparency if no alpha mode is set |
| Standard material maps | `metallicRoughnessTexture`, `normalTexture` with scale, `occlusionTexture` with strength, `emissiveTexture`, alongside base color |
| Physical transmission / IOR / volume | `KHR_materials_transmission`, `KHR_materials_ior` (IOR ≥1) and represented volume properties/maps; omitted attenuation distance remains infinite |
| Physical clearcoat / sheen | `KHR_materials_clearcoat` / `KHR_materials_sheen`, factors and all five maps with their own UV coordinates; native sheen factor folds into linear sheen color |
| `emissive` × `emissive-intensity` | `emissiveFactor`, with `KHR_materials_emissive_strength` above 1 |
| `<texture>` | PNG/JPEG data-URI images become GLB buffer views; other images use the `src` URI. Authored sampler and per-map `texCoord` / `KHR_texture_transform` are retained; affine shear is diagnosed because glTF texture transforms encode TRS |
| `<camera>` | Perspective (`yfov` in radians, omitted `zfar` for `infinite-far`) or orthographic camera; a `target` becomes a look-at rotation |
| Directional, point, spot `<light>` | `KHR_lights_punctual`, intensity multiplied by π; aimed lights get a look-at rotation; spot `angle`/`penumbra` become outer/inner cones |
| `<animation-clip>` tracks | Position, quaternion, scale and morph-weight tracks become node channels with LINEAR, STEP or CUBICSPLINE interpolation; targets must be unique exported nodes. A longer explicit duration adds a constant final segment; a duration that ends before a track is rejected. Transform tracks require TRS rather than matrix transforms. Quaternion values must be normalized and times remain strictly increasing after float32 conversion. |

Ambient lights, resource subtrees (including environments kept there), physics, colliders and joints have no glTF node and are left out, as are invisible subtrees. Scene tone mapping and shadow settings are not encoded. Hemisphere lights and environment elements outside resources are unsupported and raise errors. Singular inferred binds, instanced skins or morph targets, motion controllers, unsupported animation tracks and depth-only materials are also refused with an error naming the construct. Back-side materials export double-sided, since glTF cannot cull front faces only. GLB embeds PNG/JPEG data-URI images in binary buffer views. Other image URIs remain references; models loaded from files may therefore retain absolute `file:` URLs. glTF JSON retains image URIs.

Point and line UVs, tangents, per-vertex point sizes, skinning, morphs, textured or non-basic materials,
non-unit or world-space sizes, and sprites are refused; their native styling is
not representable by this export profile. The topology remains subject to the
target renderer's point sizes, line widths and joins (**D9.1.1v4**, **D9.5.6v2**).

When glTF joint ancestors would exceed the 256-bone palette, import represents
non-joint ancestors as `<bone-group>` nodes inside the skeleton. Their
transforms and animation channels are retained, but only `<bone>` nodes
occupy palette slots. Smaller imports retain their existing representation for
compatibility. Both forms use the existing scene animation and rendering
boundary (**D9.5.6v2**).

### Current glTF and GLB verification

`test/scene3d/imported-assets.ls` exercises the OBJ, glTF and A3D mesh formats; `test/lambda/scene3d/formats.ls` covers `tetra.stl`, `pyramid.ply` and `lit.gltf`, a meshopt-compressed panel with a texture transform, emission and two punctual lights, plus export. Its CC0
assets and dependency files are under `test/demo/scene3d/assets/loading/`, with a reproducible
Python standard-library generator. The glTF fixture includes an external buffer
and an equivalent data-URI version, an interleaved vertex stream, normalized
byte colors/weights, a sparse morph target, reversed joint order, authored bind
matrices, a transformed mesh node, static quaternion/matrix markers, and STEP,
LINEAR and CUBICSPLINE playback. The A3D fixture exercises two-bone actions.
An alpha-bearing embedded texture verifies default glTF OPAQUE rendering
against an explicit BLEND rendering of the same material.
`test/scene3d/assets/pbr/pbr.gltf` and `formats.ls` cover standard factors,
all material maps, alpha masks, tangent handedness and shared UV transforms
through import/export.

### Current GLB viewer

`lambda view model.glb` opens the light Scene3D viewer through the bundled
`lambda.scene` package (**D9.3.4**, **D9.5.6v2**). Drag to orbit, Shift-drag
to pan, scroll to zoom, and press **R** to fit the model. The right panel
exposes display and lighting settings, with skeleton, point size, imported
lights, and animation controls available when the model contains them.
Checked animation clips play and loop together. **Play all** starts every clip
from its first frame. The [CLI reference](../../doc/Lambda_CLI.md) describes the
command and related preview options.

## 3. Proposed package boundaries

Under **D9.3.4**, introduce two shipped Lambda Script packages:

| Package | Proposed responsibility |
|---|---|
| `lambda.scene.glb` | Open and inspect glTF/GLB documents; build editable values, validate, project to Scene3D, and serialize GLB. |
| `lambda.scene.vrm` | Interpret and validate VRM extensions over the shared GLB document; expose avatar editing, expression and humanoid controls, and VRM export. |

These packages use shared functionality rather than copy the decoder, resource
resolution, viewer, animation system or formatter. Existing `scene.load`
and direct GLB viewing remain compatible entry points; any migration delegates
to common code and preserves their established contracts. Native codecs and
formatters belong to lambda-input; package logic is Lambda Script; Radiant
owns rendering and interactive state (**D9.1.1v4**, **D9.3.6v2**). Neither
package introduces a LambdaJS runtime dependency.

The intended operations, with exact signatures and errors to be settled during
implementation, are:

| Operation | GLB | VRM |
|---|---|---|
| Load and inspect | Parse a document and report its resources, scene graph, clips, extensions and diagnostics. | Identify and validate its VRM version, metadata, humanoid and avatar extensions. |
| View | Project a selected scene to the existing viewer; retain source-document identity. | Use the same viewer with avatar-specific controls and diagnostics. |
| Animate | Play and inspect clips, skins and morph targets. | Add humanoid pose, expressions, gaze and spring behavior; integrate compatible motion. |
| Edit | Edit graph, transforms, geometry, materials, resources, skins and clips through validated operations. | Edit avatar metadata, humanoid mapping, expressions, materials and secondary motion. |
| Export | Serialize an edited document as GLB, preserving admitted content. | Emit a validated VRM of an explicitly selected supported version. |

## 4. Document model and round trips

Separate the **editable asset document** from its **renderable Scene3D
projection**. The document retains the glTF graph, indices or stable identities,
binary data, referenced resources, extras and extension payloads; projection
creates ordinary scene values with an explicit source-to-scene mapping. The
renderer may have a smaller profile than the document editor. A preview that
omits an effect must report that limitation and must not erase its source data.
Input-owned objects and resource lifetimes follow **D5.1.3**; acquisition uses
the existing input service (**D9.1.2v2**).

Editing produces a new validated document value or an explicit edit result;
pure transformations obey **S12.1.1v5**, while file output and interactive
state use the appropriate effectful interfaces. Define referential integrity
for node, skin, accessor, animation and extension references: deletion or
reordering must update references or fail with a diagnostic. Preserve authored
names independently of internal IDs, including duplicate names.

An unchanged supported document must survive load → export → reload with
equivalent represented data, including animation, skinning, materials, images,
metadata, and admitted extensions; byte-for-byte identity is not required.
For unknown extensions and extras, retain data only when references remain
valid after edits. If validity cannot be established, refuse export with a
specific diagnostic instead of silently discarding or corrupting it. Required
unknown extensions cannot be advertised as implemented. Report all lossy
conversions and require an explicit caller choice where a supported conversion
would discard information. Define embedding and external-resource policies
explicitly; self-contained GLB/VRM export must actually embed its resources.

## 5. VRM avatar behavior

For VRM 1.0, model the `VRMC_vrm` metadata, humanoid bone mapping, first-person
settings, expressions and look-at, along with the relevant material, spring
bone and node-constraint extensions. Preserve authorship, license and usage
metadata during edits and export. Expose it to callers and viewers without
claiming that displaying metadata enforces its terms. Validate bone uniqueness,
required roles, hierarchy and references against the selected VRM version.
Expressions must preserve their morph, material and texture bindings and
specified overrides; gaze must use the specified bone or expression mode.
MToon rendering requires its own supported profile and visual validation.

Integrate humanoid roles and retargeting with `lambda.scene.motion` through an
explicit mapping from file nodes to character joints; never infer VRM validity
from node names alone. Playback combines authored clips and user controls with
well-defined ordering for expressions, gaze, constraints and spring simulation.
The [VRM spring-bone specification](https://github.com/vrm-c/vrm-specification/tree/master/specification/VRMC_springBone-1.0)
defines spring chains and colliders; deterministic stepping, reset, pause,
seek and large time-step handling require explicit tests. VRM animation files
and retargeting are separate capabilities and must identify their own
supported profile.

VRM 0.x needs an explicit version-specific adapter for its metadata, material,
humanoid and animation conventions. Preserve the source version for ordinary
edits; version conversion is a distinct operation with diagnostics for changes
that cannot round-trip. Do not label a generic GLB with a `.vrm` extension as
a valid VRM without checking its required avatar data.

## 6. Viewer and editing workflow

Reuse the existing GLB viewer and add document-backed inspection and editing.
Show hierarchy, geometry, materials, textures, skeletons, clips and source
diagnostics. VRM views additionally show metadata, humanoid roles, expressions,
look-at, constraints and spring controls as each becomes implemented. Keep
preview state distinct from document edits: playback, camera and temporary
poses do not modify the saved asset unless explicitly committed. Give edit
operations undo/redo, dirty state, validation and an explicit save/export path.
The CLI opens `.vrm` files directly through the version-aware avatar viewer;
the supported rendering, editing and playback profiles are described above.

## 7. Delivery and acceptance

1. **Document foundation:** define the editable model, resource policies and
   package interfaces. Parse and round-trip representative GLB documents;
   verify unknown-extension and invalid-reference diagnostics.
2. **GLB editing and export:** cover graph, geometry, material, texture, skin,
   morph and clip edits. Export embedded resources and animated assets; retain
   existing `scene.load`, static export and viewer compatibility.
3. **VRM 1.0:** validate avatar extensions, show metadata and render supported
   materials; then add expressions, gaze, humanoid motion, constraints and
   spring behavior with editing and export.
4. **VRM 0.x and interoperability:** add the versioned adapter and explicit
   conversion, then qualify representative real assets and independent tools.

Each delivered feature needs focused tests for success, malformed input,
unsupported data and ownership boundaries. Round-trip tests compare semantic
data and cross-references after reloading; animated fixtures cover skins,
morphs, clips, embedded images and VRM extensions. Viewer tests exercise actual
controls and playback, and visual fixtures compare material and animation
behavior with an independent implementation. Exported files must also pass
independent glTF/VRM validators and reload in an independent viewer; validation
does not by itself establish visual or behavioral parity. Record fixture
provenance and licenses. Resource limits and malformed assets must produce
bounded, actionable errors. Report unsupported profiles and aggregate gates
separately from focused results.

## 8. Decisions to resolve before implementation

- Choose the public Lambda value schema, operation signatures and identity
  rules, including how package results expose recoverable warnings.
- Define extension-preservation rules for edits that change indexed objects,
  and the supported resource embedding and size policies.
- Specify animation evaluation order and mapping to `scene.motion`, including
  VRM 0.x conversion and VRM animation files.
- Select exact VRM versions, extensions and rendering requirements for each
  release; document any remaining unsupported constructs in the user reference.

## Appendix: implementation pointers

The existing `input(..., {type: 'scene3d-asset'})` path converts assets to a
scene representation; it is not the proposed retained source document. The
CLI's `.glb` dispatch is in `lambda/main.cpp`; the current viewer entry point is
`lambda.scene.document.render_document_file`. The shared scene-loading API and non-glTF formats remain in [Radiant_Design_WebGL.md](Radiant_Design_WebGL.md#15-asset-loading-into-native-scenes).
