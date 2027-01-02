# Lambda Scene3D authoring with USD layers and NURBS

**USD integration proposal · 2027-01-01.** The [Scene3D mapping design](Lambda_Design_Scene_USD_Mapping.md) is ratified under [D10.1.11v2](../doc/Lambda_Formal_Design.md#d101-document-formats). The [package reference](../doc/Lambda_Packages.md#static-usd-interchange) describes current calls. The [capability matrix](impl/Lambda_Impl_Scene_USD.md#capability-matrix) separates implemented behavior from the targets below.

**Static implementation.** The [general codec](../lambda-input/lambda/input/input-usd.cpp) reads source layers and stored packages. [Stage operations](../lmd/package/scene/stage.ls) compose and edit them. [USD interchange](../lmd/package/scene/usd.ls) writes individual layers or packages. The standalone [analytic editor](../doc/Lambda_Packages.md#nurbs-modeling) remains available. Animation evaluation and baking belong to the next phase.

**Advanced static projection.** Under D10.1.11v2 and D9.3.4, the composer resolves nested selections, [namespace relocations](https://openusd.org/release/glossary.html#relocates), list operations and typed dictionaries before projection. A polygon cage carries its subdivision scheme, creases and corners directly. The [subdivision evaluator](../lmd/package/scene/subdivision.ls) carries authored face IDs through refinement. The [material adapter](../lmd/package/scene/usd_shade.ls) follows connections through graph interfaces and maps supported [Preview Surface](https://openusd.org/release/spec_usdpreviewsurface.html) networks into Scene3D slots. Keep the original graph for editing. The [static profile](impl/Lambda_Impl_Scene_USD.md#remaining-static-work) lists limits.

**Execution profile.** Under D10.1.11v2, standalone meshes expose [analytic limit queries](../doc/Lambda_Packages.md#static-usd-interchange) and constraints expose [per-axis controls](../doc/Lambda_Physics.md#six-axis-joints-and-articulated-bodies). Under D9.5.6v2, [portable material graphs](../doc/Lambda_Packages.md#portable-shader-graphs) evaluate data in the package. Lambda Script pages retain temporary support for legacy GLSL effects and simulations, including their draw materials. The USD adapter never executes shader source or resolves application programs. The USD adapter emits Preview Surface factors, UV connections and texture assets. Preserve unsupported source declarations as inert layer data.

**Ownership decision, 2027-01-01.** `lambda.physics` owns the [USD Physics extension](Lambda_Pkg_Physics.md#91-usd-physics-ownership). This decision covers schema interpretation in both directions. The [adapter](../lmd/package/physics/usd.ls) is opt-in at projection.

**Scope.** Give Lambda authors the same scene composition and analytic geometry whether they start with Lambda markup, a USDA layer or a USDZ package. Support both reading and writing. Preserve the small, direct path for existing interactive scenes.

**Modeling requirement · 2027-01-01.** Scene3D uses native NURBS for modeling, input, output, interactive UI editing and model LOD generation. The agreed runtime representation is polygonal (§5). The proposed interfaces remain subject to review.

**Spec linkage.** [Formal semantics](../doc/Lambda_Formal_Semantics.md) and [formal design](../doc/Lambda_Formal_Design.md) govern these decisions.

| Sections | Current authority | Consequence |
|---|---|---|
| 2, 4, 6 | D10.1.11v2 | Keep USD declarations and source mappings outside editable Scene3D elements. Use the [field bindings](Lambda_Design_Scene_USD_Mapping.md#1-what-the-schema-knows) in both directions. |
| 1–3 | S9.1.2, S12.1.1v5, S12.1.5v2 | Use value snapshots, pure construction and one owner for each piece of presentation state. |
| 3–5 | S7.4.5v4, S12.4.1v3, S14.3.1v3, D9.1.2v2, D11.1.2, D11.2.1 | Acquire dependencies through the input service, respect archive lifetimes and enforce host policy. |
| 4 | S2.1.1v4, S2.2.2v2, S2.4.1v3, S4.1.1, S4.1.5, S5.2.1v2, S8.2.2v6, D3.2.1–D3.2.2 | Use existing Lambda values. Retain the USD declaration independently of the payload and its physical storage. |
| 4–7 | D9.1.1v4, D9.1.3v2, D9.1.4v2, D9.3.4, D9.3.6v2 | Native codecs and shared data services belong to lambda-input. Lambda Script owns the packages. |
| 6–7 | D5.5.2, D5.5.3, D9.5.6v2, D10.1.7 | Publish owned presentation data through the existing host boundary at the selected frame. |
| Appendix | D9.4.5v2 | Qualify each advertised capability separately. |

## 1. Keep the authored scene through rendering

**Add an optional authoring model above the current `<scene>`.** A layer records what an author specified, a stage resolves what those contributions mean together, and a Scene3D view supplies what Radiant can draw at a particular time. Keep the layer data even after composition. This lets a user change one roof on a street, save that edit separately, and still receive updates to the original building.

```mermaid
flowchart LR
    A[Scene3D layer markup] -->|schema bindings| L[Authored USD layers]
    U[USDA or USDZ] --> L
    L --> C[Composed stage]
    C --> E[Editable Scene3D]
    E -->|prepare| V[Scene3D view]
    E -->|explicit edits via source mappings| L
    V --> R[Radiant]
    V --> G[GLB or mesh consumers]
    L --> W[USDA or USDZ writer]
    C -->|explicit flatten| W
    S[Existing scene] --> R
    S -->|explicit conversion| L
```

USDA is the text encoding of a USD layer. USDZ packages layers and resources. The [USD data model](https://openusd.org/release/intro.html) supplies the composition rules for both. Implement one set of rules for Lambda and imported data. A Lambda program can generate any number of contributions before composition. Once generated, those contributions are ordinary data and can be exchanged without executing the program.

### Conflicts and resolutions

| Existing assumption | Where it conflicts | Decision proposed |
|---|---|---|
| [Scene validation](../lmd/package/scene/model.ls#L840) needs a camera, unique IDs and at most 8,192 nodes. | A layer may contain just an override. Two referenced houses can both have a child called Roof. | Validate layer syntax, composed schemas and the projected scene at separate boundaries. Apply viewport limits to the working set. |
| Radiant [uses layers](../radiant/radiant/scene3d/scene3d.cpp#L340) for the main scene, environments and pictures. | USD layers describe changes to the same objects. | Reserve `<layer>` for stage authoring. Keep paint order, render passes, visibility and LOD independent. |
| [Asset loading](../lmd/package/scene/asset.ls#L1) prefixes IDs and rewrites selected links. | References remap namespaces and can target a subtree. String prefixes lose property paths and provenance. | Compose structured paths first. Allocate bounded local IDs only when projecting. |
| [Geometry validation](../lmd/package/scene/model.ls#L312) checks prepared buffers and primitive geometry. | A triangle mesh loses the control net, weights, knots and trims of a NURBS surface. | Keep analytic geometry in the authored value. Derive buffers for each consumer. |
| Lambda templates and Radiant already arbitrate live state. | USD strength orders competing authored values. A moving camera could accidentally become a saved override. | Resolve USD before presentation. Only explicit edits write opinions to layers. |
| [ZIP output](../lambda-input/lambda/io/zip_archive.cpp#L644) can sort entries and compress data. | A scene package needs a particular first entry and aligned stored bytes. Binary USD layers require another codec. | Extend ZIP layout options for USDZ and publish codec coverage separately. |

No language change is required for this design. A single mutable scene tree shared by the editor, file writer and live renderer would conflict with S9.1.2 and S12.1.5v2. Flattening on import would also make separate layer edits impossible to recover.

## 2. Scene3D authoring and USD documents

**D10.1.11v2** gives authors one Scene3D vocabulary. A mesh exposes `positions`, `faces` and `uvs`. The [mapping design](Lambda_Design_Scene_USD_Mapping.md) defines field meanings, conversion rules and the information required to save an edit. Only the adapter needs the USD property spellings and declarations.

| Scene3D markup | Meaning |
|---|---|
| `<layer>` | An independently writable set of contributions. Its optional `key` identifies the document. Its optional `root` names the default top-level object. `units` and `up` describe the coordinate system. |
| `<group>`, `<mesh>`, `<camera>` | Named objects with direct fields and child objects. A group with `src` places an external asset at its own path. |
| `<include src:"…">` | Add a weaker layer to this namespace. Earlier includes are stronger than later ones. |
| `<override target:"…">` | Contribute just the supplied fields at an existing or externally defined path. Omitted fields stay unauthored (S16.9.5). |
| `<stage>` | Identify the root layer by key and supply a catalog of layers and resources. A session layer and load policy are optional. |
| `<scene>` | A renderable scene with a camera, resources and drawables. Preparation can derive this view from the authored objects. |

The **USD document** in lambda-input retains prim specifications, typed properties, relationship targets, metadata, composition operations and the source anchor of each asset. Its representation can express unsupported data and sparse declarations. Resolve schema defaults only after composition. Never insert a default material or transform into an override.

The **editor** keeps the document and a separate mapping from stable object identities and fields to contributing sources. A layer can hold only one part of a field, such as UV indices without the UV values. Preserve that contribution on its own. Offer the editable field after composition supplies enough information to interpret it. Write an edit only to the selected layer. See [source-preserving edits](Lambda_Design_Scene_USD_Mapping.md#source-preserving-edits).

The `lambda.scene.stage` and `lambda.scene.usd` packages handle composition requests and interchange. Keep [`lambda.scene`](../lmd/package/scene.ls) as the ordinary entry point and `lambda.scene.nurbs` for analytic geometry.

### Example — a shared canopy and a local edit

The asset defines a group named Canopy with one analytic roof. East and West each place that asset. The shot hides only the east roof. The [authoring test](../test/lambda/scene3d/usd_authoring.ls) packages and reopens the following markup.

```lambda
let canopy = <layer key:"canopy.usda", root:"Canopy",
    <group name:"Canopy",
        <mesh name:"Roof",
            <geometry type:'nurbs-patch',
                uVertexCount:3, vVertexCount:2, uOrder:3, vOrder:2,
                uKnots:[0,0,0,1,1,1], vKnots:[0,0,1,1],
                uRange:[0,1], vRange:[0,1],
                points:[[0,2,2], [0,2,0], [2,4,2],
                        [2,4,0], [4,2,2], [4,2,0]]>>>>

let street = <layer key:"street.usda", root:"Street",
    <group name:"Street",
        <group name:"East", src:"./canopy.usda">
        <group name:"West", src:"./canopy.usda", position:[5,0,0]>>>

let shot = <layer key:"shot.usda", root:"Street",
    <include src:"./street.usda">
    <override target:"/Street/East/Roof", visible:false>>;

<stage root:"shot.usda", *[shot, street, canopy]>
```

All three keys share a virtual directory. The adapter maps the roof mesh and its inline geometry to one USD `NurbsPatch`. Each `src` references the asset's default object. The `include` contributes the street at its original paths. This example uses USD's default scale. Set `units:'m'` on the root layer to work in metres. A framing camera created during projection stays in the view.

Writing just `shot` produces this USDA layer.

```usda
#usda 1.0
(
    defaultPrim = "Street"
    metersPerUnit = 0.01
    upAxis = "Y"
    subLayers = [@./street.usda@]
)
over "Street" {
    over "East" {
        over "Roof" {
            token visibility = "invisible"
        }
    }
}
```

The composed stage still contains both roofs. Removing the visibility opinion reveals the weaker value. Editing a control point in the source changes both roofs. A control-point edit on East authors a stronger `points` array at `/Street/East/Roof`. USD array replacement means that edit also masks future changes to other points in the weaker array. An editor may store a local point delta for convenience, but must materialize the array when writing standard USD.

## 3. Composition and editing contract

1. **Acquire inputs.** Resolve each asset against the layer that authored it. Keep source identity, package member and resolver context in the key. Preserve URL queries. Traverse admitted sublayers, selected references and loaded payloads with cycle, depth, byte and expansion limits. Reuse a parsed layer across references. Detect cycles on the active dependency chain so valid reuse survives.
2. **Build the namespace.** A layer stack starts with the strongest layer followed by its sublayers in authored strength order, recursively. A session stack can sit above the root. Resolve references to explicit paths or `defaultPrim`, map source paths to composed locations and remap internal targets. Preserve the distinction between a specification and a defined, active, traversable object.
3. **Resolve each field.** Follow [OpenUSD strength ordering](https://openusd.org/release/glossary.html#liverps-strength-ordering) recursively per prim index. Local opinions, inherits, variant sets, relocates, references, payloads and specializes have distinct strengths. A global file sort cannot express this. Compose list edits and dictionary metadata by their own rules. Distinguish missing, explicitly empty, blocked and authored default values. Retain the winning source and the candidates for inspection.
4. **Evaluate a view.** Select time, purpose, visibility, camera and working set. A variant selects an authored alternative. A payload defers a dependency. A Scene3D `<lod>` switches a drawing choice at runtime. Never substitute one mechanism for another.
5. **Edit explicitly.** `stage.change_fields(document, target, path, change)` returns a new document. Default interactive edits target the session layer. Require a unique inverse path mapping for edits inside a reference or variant. Reject ambiguous mappings and direct edits beneath instance proxies. Offer a local override on an ordinary reference, an explicit de-instancing edit, or a shared source edit as appropriate. `stage.explain(stage, path, field)` identifies the winning layer, arc and source path.

For example, a later `roofStyle` variant set on Canopy could select either a curved or a flat roof while retaining the child path `Roof`. Selecting the flat style on West changes only West. A local visibility override on East still wins over a variant's visibility. A loaded payload can supply the heavy roof geometry while the parent retains bounds and metadata. Unloading it removes that contribution from the current working set without deleting the authored arc.

Start with **local specs, ordered sublayers, sparse overrides, internal and external references** and their supported list edits. Add variant sets and payload load rules next. Qualify inherits, relocates, specializes, nested variants, offsets and instance semantics separately. An unimplemented composition operation that can affect the result must block strict composition. Preserving it in a file is a different capability. Compare each combination with a pinned OpenUSD release before advertising it.

## 4. USDA and USDZ input and output

### Public operations

| Operation | Result |
|---|---|
| `input(path, 'usda')` or `parse(text, 'usda')` | One authored layer, including unresolved paths. Parsing text never guesses a base directory. |
| `input(path, 'usdz')` or `parse(bytes, 'usdz')` | A package with a validated index and a root layer key. The current reader checks members eagerly. |
| `usd.read_stage(source, options)` | Acquire the requested dependency set, then compose it. Retain the documents alongside the stage so edits can be written back. |
| `stage.compose(document, options)` | Pure composition over supplied snapshots. Missing required inputs yield diagnostics identifying the requesting arc. |
| `stage.project(stage, options)` | A record containing editable Scene3D markup, separate source mappings and diagnostics. Prepare drawables from that markup for presentation. Support an asset group projection without a camera. |
| `scene.load(path, {format: 'usdz'})` | Convenience path returning the projected group under the caller's prefix. Use the stage API for editing. Provide the same route for USDA. |
| `format(layer, 'usda')` | UTF-8 text for that layer, including unselected variants. It may still depend on other files. |
| `format(package, 'usdz')` | Binary bytes from prepared members. Write through `output`. Packaging dependencies is an explicit acquisition step before formatting. |
| `usd.from_scene(scene, options)` | Return a parsed layer with canonical bindings for new Scene3D values. Preserve analytic inputs. Detailed export reports remain a target. |
| `stage.flatten(stage, options)` | A new layer representing the selected composition, with an explicit policy for unloaded payloads, session edits and time samples. Reject unresolved required content. |

**Saving an edit.** Use the original document and field mapping with `stage.change_fields` to update a specific source layer. Format the resulting layer. Use `usd.from_scene` for a fresh export with canonical declarations. It cannot reconstruct discarded source information.

**Writing a layer, flattening a stage and exporting a rendered frame are distinct operations.** Never infer a flatten or bake from a filename. Save a session as its own stronger layer on request. A portable package can retain all layers. A frame export explicitly samples time and may bake tessellated meshes. It cannot recover discarded authoring data.

Resource reads follow S7.4.5v4. Bind acquired inputs before constructing elements under S12.1.1v5. Changing the payload set can require a new acquisition step. The pure composer, geometry evaluator and formatter never open files. Keep the acquired bytes alive for textures and other deferred consumers through input-owned snapshots or copied data.

### USDA codec

Use a dedicated parser for the [USDA syntax and typed data model](https://openusd.org/release/usdfaq.html). Dispatch explicit formats first. Recognize the USDA header, distinguish text and Crate signatures in ambiguous `.usd` files, and handle `.usdz` before generic ZIP dispatch. A ZIP signature alone does not identify a USD scene.

Keep typed values distinct even when Lambda stores similar payloads. Examples include tokens versus strings, paths versus asset identifiers, points versus vectors, matrices, quaternions, signed and unsigned integer widths and typed empty arrays. Carry declared precision and exact numeric representations where a Lambda scalar would lose information. Preserve namespaced fields, custom data, metadata, blocks, connections, list edits and time samples. Retain source locations for errors.

The round-trip contract is semantic equality of supported layer specs. Formatting may normalize comments, spacing and numeric spelling. A well-formed unknown schema with understood property types can survive as typed data. For unsupported syntax, retain an unchanged raw member only when its identity and dependencies are safe to reuse. Reject unsafe edits or relocations. Never discard unparsed fields while claiming a successful rewrite.

### USDA value types in Lambda

**Source value representation under D10.1.11v2.** The [Scene3D schema](Lambda_Design_Scene_USD_Mapping.md#1-what-the-schema-knows) supplies the bindings for new objects. The table below describes the separate USD document. All standard numeric component widths have a Lambda
counterpart under [S2.1.1v4](../doc/Lambda_Formal_Semantics.md#s21-types).
Keep the USD type name on the property specification and store its payload
as an ordinary Lambda value. A single declaration covers the default and
all samples. Retain a type for each typed dictionary entry too. A type
descriptor in lambda-input supplies scalar precision, shape, array status,
semantic role and read/write rules. Derive it from the [OpenUSD value types](https://openusd.org/release/api/_usd__page__datatypes.html)
and [Sdf registry](https://github.com/PixarAnimationStudios/OpenUSD/blob/release/pxr/usd/sdf/schema.cpp).
No new language primitive is proposed.

| USD declaration | Lambda payload | Required behavior |
|---|---|---|
| `bool`, `string` | `bool`, `string` | Preserve empty text in a value field (S2.2.1, S2.2.3). |
| `uchar`, `int`, `uint` | `u8`, `i32`, `u32` | Check declared bounds before constructing a sized value. |
| `int64`, `uint64` | `i64`, `u64` | Parse integer digits directly to the target range. Lambda `int` has a finite limit of 2⁵³−1 in magnitude (S4.1.1). A double intermediate can lose low bits. |
| `half`, `float`, `double` | `f16`, `f32`, `float` (`f64`) | Round to the declared precision on admission. USD `float` is single precision. |
| `token` | `symbol` | Use `symbol.empty` for the empty token. `symbol("")` produces null (S2.2.2v2). Accept string shorthand under an explicit token declaration. |
| `intN`, `halfN`, `floatN`, `doubleN` | Fixed-length numeric array | Validate N = 2, 3 or 4 and the component type. |
| `point3*`, `vector3*`, `normal3*`, `color3*`, `color4*`, `texCoord2*`, `texCoord3*` | Numeric array with declared role | The suffix h, f or d selects precision. A point, a direction, a normal and a color require different projection rules. |
| `quath`, `quatf`, `quatd` | Four components | Preserve USD order `[w,x,y,z]`. Convert to [Scene3D order](../lmd/package/scene/transform.ls#L98) `[x,y,z,w]` only for projection. |
| `matrix2d`, `matrix3d`, `matrix4d`, `frame4d` | Square array of doubles | Preserve row order and frame role. Convert transform conventions once in §6. |
| `T[]` where registered | Array of T payloads | Preserve element type even for `[]`. A tuple array has one outer array and fixed-width elements. Dense storage is optional under D3.2.1–D3.2.2. |
| `timecode` | Tagged `f64` | Retain its time meaning for layer offsets and rate changes. Distinguish it from an ordinary double, a sample key and the default value. |
| `asset` | Authored identifier string with layer context | Keep the original spelling and owning layer. Store resolved locations separately. Defer opening the asset to explicit acquisition. |
| `pathExpression` | Typed expression text, optionally parsed | Preserve USD expression syntax. Interpret it in the stage namespace only when supported. |
| `opaque`, `group` | Declaration only | Preserve metadata and connections. Neither type admits an authored payload or an array form. |

**Document constructs.** Prim and property paths in relationships and
connections are structured USD targets. They have different resolution
rules from Lambda document paths (S2.4.1v3). Keep paths and namespaced
property spellings as data, without interpreting them as Lambda access
expressions or language namespaces (S8.2.2v6). Use typed entries for metadata
dictionaries, ordered records for list edits and numeric keys for time
samples. Distinguish an absent opinion, an explicit value block (`None`),
an empty array, an empty string and an empty token. The default value is
independent of a sample at time zero.

Two declarations can have equal numeric payloads under S5.2.1v2 and still describe different properties. Compare declarations as well as values when testing round trips. The [UV example](Lambda_Design_Scene_USD_Mapping.md#source-preserving-edits) shows how two different declarations map to the same editable field.

**Implementation boundary.** The current [NURBS codec](../lambda-input/lambda/input/input-nurbs-usd.cpp)
uses a small schema-specific field table and reads numbers through a double.
For general USDA, select the reader by declared type before parsing digits.
Reuse [MarkBuilder](../lambda-input/lambda/io/mark_builder.hpp) for Input-owned
values, including `createLong` and `createUInt64`. Reject out-of-range input
before machine arithmetic can wrap (S4.1.5). Qualify the signed and unsigned
64-bit endpoints, 2⁵³+1, half and single precision rounding, empty tokens,
typed empty arrays, quaternion order, role distinctions and blocked samples
through an independent OpenUSD round trip.

### USDZ package profile

Follow the [OpenUSD package specification](https://openusd.org/release/spec_usdz.html). Separate the archive contract from Lambda's proposed portable delivery policy.

- **Read.** Reuse the ZIP snapshot, validated names, limits and deferred CRC checks. Require stored, unencrypted members, permitted file types and a 64-byte aligned start for every file's data. Inspect physical order by local offset. A package opened directly as a stage needs a native USD layer first. A package without one can still be inspected. The first layer and that layer's `defaultPrim` serve different purposes.
- **Resolve.** Track the outer source and inner member as one anchored identity. Normalize relative paths inside the package, reject escapes, ambiguous names and unauthorized external access. Keep package resolution closed by default. External search paths require an explicit resolver context and host grants. Treat nested package access as explicit and charge it to the shared budget under S14.3.1v3.
- **Write.** Compute the dependency closure across all retained layers, variants, payloads and asset-valued properties, including unselected options. Resolve naming collisions deterministically, rewrite paths relative to each output layer and preserve shared resources. Fail if any required asset cannot be packaged. Write the chosen root first, then sort the rest deterministically. Align each data offset using a valid local extra field, accounting for ZIP64 fields and padding overhead. Generate matching directory records and CRCs. Validate the completed layout before publication.
- **Codec coverage.** Under D9.1.1v4 and D9.1.3v2, lambda-input owns the
  USDA codec and bounded USDZ archive. A binary layer remains a byte resource
  there. The runtime owns [Crate schemas](../lmd/package/scene/usdc.ls) and
  [native unpacking](../lambda/runtime/usdc_module.cpp). The same call
  decodes a standalone layer, a dependency or a USDZ member.

[USDA and USDC](https://openusd.org/release/glossary.html#crate-file-format)
encode the same layer semantics. S11.5.5 and D4.4.3 cover the indexed byte
layouts. Both paths construct the same typed `usdLayer` tree through
`SceneAsset` and `MarkBuilder`. The runtime resolves binary paths and field
sets directly into specs, properties, metadata, variants and arcs. Each
property keeps its declared role independently of its numeric storage.
D10.1.11v2 keeps the Scene3D bindings, composition logic and physics adapter
common to both formats.

Source text and spans are optional provenance. A declaration has no default
when its value is absent. An explicit block is a `<block>` value. An empty
array remains a default with its declared type. Crate layers record their
encoding and byte length. Eligible dense numeric arrays share retained
immutable storage. Compressed, misaligned or reordered values use owned
lanes. The composer never needs a text offset.

Sparse edits to structured layers replace defaults along the local source
path, sharing unchanged branches. Existing text layers retain the original
source and support offset-based edits. Flattening builds a fresh typed tree
and resolves asset paths from each winning layer. Only a request to export
a structured layer as USDA or a text member of USDZ invokes the
[structured writer](../lambda/runtime/usd_layer.cpp). The original raw
package retains binary members for byte preservation.
Use OpenUSD as an independent test oracle. The runtime ships without it.

The [static Crate writer](Lambda_Design_Binary_Output.md#4-usdc-as-the-driving-application)
uses the S11.5.5 header and directory layouts in both directions.
S11.5.6–S11.5.7 and D4.4.4 govern section sizing and placement. The
runtime adapter handles typed values, list edits, tables and compression.
`usd.encode(stage,'usdc')^` selects the authored root. Callers choose
flattening explicitly. `usd.encode(stage,'usdz',{encoding:'usdc'})^`
rewrites composition arcs to the binary members while preserving unrelated
asset and string values. Text remains the default package encoding.

## 5. NURBS as authored geometry

**Native NURBS for modeling and polygon meshes for runtime rendering and interaction.** The [Lambda and Radiant NURBS design](radiant/Radiant_Design_Scene3D_NURBS.md) owns the analytic fields, editing workflow, tessellation, LOD and collision contracts. The [implementation plan](impl/Radiant_Impl_Scene3D_NURBS.md) tracks delivery and acceptance.

Keep `NurbsCurves` and `NurbsPatch` as typed specifications in each layer. A sparse override may change only one property. Resolve the stage before validating a complete curve or surface for evaluation. Project the result through the same mesh preparation used by ordinary Lambda scenes. Keep the layer path, geometry revision and patch or curve mapping for editing.

In the canopy example, a weight edit affects the analytic layer and invalidates its dependent meshes. Switching visual LOD changes neither the authored layer nor the collision geometry. Save from the authored layer for USDA and USDZ. Use an explicit bake for polygon-only export.

## 6. Projecting a composed stage into Scene3D

Follow the [editable mesh and runtime buffer example](Lambda_Design_Scene_USD_Mapping.md#2-one-panel-in-three-representations) under D10.1.11v2. A stage can be useful even when it has no drawable content. The viewer supplies a camera from the selected authored camera or a framing policy using [scene document bounds](../lmd/package/scene/document.ls). The latter belongs to the view. Never write generated cameras, lighting or selection helpers back into an asset by default.

| Feature | Mapping and conflict policy |
|---|---|
| Identity and picking | Use absolute composed paths for stage lookup. Map each path, instance context and generated part to a stable unique Scene3D ID within the current constraints. Detect collisions. Maintain the reverse relation for picking, including batch index, subset and source face or patch parameters. A rename needs explicit remapping. |
| Coordinates and transforms | Retain ordered `xformOpOrder`, pivots, inverses, stack resets and precision. Evaluate in [USD row-vector convention](https://openusd.org/release/api/usd_geom_page_front.html), then convert once to [Scene3D matrices](../lmd/package/scene/transform.ls). Use a matrix for shear. Respect stage up axis and [metersPerUnit](https://openusd.org/release/api/group___usd_geom_linear_units__group.html) with its 0.01 fallback. Convert world units at the view boundary. Export newly authored scenes with an explicit unit scale and axis. |
| Polygon meshes | Preserve face counts, indices, holes, orientation, subsets, creases and primvars with independent indices and interpolation. Triangulate supported polygons with corner provenance and split draw vertices at seams. Set `subdivisionScheme = "none"` for ordinary exported triangle meshes. USD's [Mesh default](https://openusd.org/release/api/class_usd_geom_mesh.html) is Catmull-Clark. Treat unsupported subdivision as preservation-only unless the user selects a cage preview. |
| Materials | Resolve supported UsdShade bindings, including inherited and subset bindings. Map a documented UsdPreviewSurface and UV texture subset to Scene3D standard or physical materials. Track color space and UV sets explicitly. Preserve other graphs. Preserve unfamiliar source as inert data. Reject unsupported projection unless the caller requests a preview fallback. |
| Cameras and lights | Convert supported perspective and orthographic lenses using aperture, focal length and clipping units. Map qualified UsdLux types with explicit intensity and exposure conversion. Report unsupported offsets, shaping, physical units or light links. |
| Time | Distinguish the default value from a sample at time zero. Resolve the winning source of samples, including stronger defaults, before interpolation. Apply layer offsets and rate conversion. Use stage time codes per second with an explicit playback origin. Emit [native tracks](../lmd/package/scene/animation.ls) only when interpolation and transform semantics agree. Otherwise sample the stage at the requested time or require explicit baking. |
| Instancing | Keep composition references, USD instanceable prototypes and PointInstancer distinct. Batch compatible static draws within the 16,384-matrix limit. Keep IDs, prototype choices and masks for picking. Break batches on incompatible bindings. Retain unsupported or oversized content in the stage with a diagnostic. |
| Physics | Delegate composed physics schemas to [`lambda.physics`](Lambda_Pkg_Physics.md#91-usd-physics-ownership). Share the stage path map and unit conversion with visual projection. Keep physics projection optional and collision resources independent of visual LOD. |
| Runtime features | Preserve skeletal and other schema data even before projection exists. A Lambda controller, event handler or running simulation has no automatic portable USD behavior. A namespaced attribute can carry data but does not promise execution in another application. |

**Update policy.** Recompose the affected paths when a layer changes, invalidate users of changed bindings and geometry, and publish a validated replacement at the frame boundary. A visibility edit should not rebuild the canopy's control net. A weight edit should invalidate every drawing of that net. Reuse compatible runtime state under S12.1.5v2 and the [incremental projection design](radiant/Radiant_Design_Scene3D_Update.md). If validation fails, retain the last working view and expose the failure against the new revision. The application must be able to tell which revision is on screen.

## 7. Ownership and integration

| Owner | Proposed responsibility |
|---|---|
| **lambda-input** | Native USDA parser and writer, USDZ layout, neutral layer data and shared CPU NURBS evaluation. Use the existing Mark APIs and input ownership. Accept explicit layer snapshots and return data or dependency requests. No Lambda or Radiant imports. |
| **Lambda runtime** | Binary schema views, native Crate encoding and decoding, and on-demand formatting of structured layers for Lambda and CLI callers. |
| **Lambda** | Scene3D schemas and field bindings, stage and edit APIs, dependency orchestration, baking policy, application state and viewer controls. Bind native services through the existing module contracts. Keep all package logic in Lambda Script. |
| **`lambda.physics`** | Own USD Physics schema mapping, diagnostics and export of explicit edits. The `lambda.physics.usd` adapter produces the same descriptions for headless simulation and live scenes. |
| **Radiant** | Continue consuming the resolved drawables, resource updates and playback commands. Retain owned buffers and handles. Require no USD parser, layer resolver or new rendering backend. |

**Current split.** Under D9.1.1v4 and D9.3.4 lambda-input owns USDA parsing, archive validation, source retention and byte emission. The [headless composer](../lmd/package/scene/usd_layer.ls) currently runs in Lambda Script. A standalone lambda-input client can read and write the original text layer or package and preserve opaque binary members. Composition and canonical scene export require the package. Moving composition to a shared native service remains an architectural target. Stage projection coordinates schema adapters through a shared set of paths, units and time. A standalone client can read, compose and write documents without a viewer. An application can generate a single NURBS patch without opening a USD file.

For ordinary scenes, [`scene.prepare`](../lmd/package/scene/model.ls#L889) already prepares analytic geometry and `scene.normalize` returns the prepared scene. Extend that path for editable polygons and their source mappings. Stage projection uses the same preparation. Existing direct DOM consumers continue to accept prepared geometry. Raw HTML support for analytic tags would require an explicit host adapter and is outside the initial scope. Keep [Blender-style authored and evaluated geometry](Lambda_Pkg_Scene_Blender.md) distinct. A destructive conversion to a mesh is an explicit modeling operation.

**Rejected shortcuts.** Direct USDA-to-drawable translation loses weak opinions and unselected alternatives. Adding file-composition semantics to Radiant makes headless editing depend on the viewer. Treating every ordinary scene as a stage imposes path resolution and translation cost on existing demos. The proposed split avoids all three costs at the expense of retaining source data and a dependency index for editable stages.

## Appendix A. Implementation sequence and acceptance

Apply the [mapping acceptance cases](Lambda_Design_Scene_USD_Mapping.md#appendix-a-qualification) to both new exports and edits to imported layers.

1. **Layer I/O and document model.** Extend [input dispatch](../lambda-input/lambda/input/input.cpp#L2597) and [format dispatch](../lambda-input/lambda/format/format.cpp). Follow [the GLB document precedent](../lmd/package/scene/glb.ls) and factor the [text or binary return path](../lambda/runtime/lambda-eval.cpp#L8169) for reuse. Include structured [output routing](../lambda/runtime/lambda-proc.cpp#L287) and CLI conversion. Compare parsed USDA, written USDA and reopened specs using an independent OpenUSD reader. Cover namespaced properties, empty lists, blocks, relative paths, precision and malformed input.
2. **Analytic geometry.** Accept native markup and round-trip both NURBS schemas. Deliver open untrimmed curves and patches first, then closed, periodic and trimmed geometry. Check the exact arc, a non-square net, repeated knots, seam derivatives, a cutout with a hole, invalid weights and exhausted budgets. Compare sampled points and derivatives against independent analytic references. Check the curve remains analytic after several preview qualities.
3. **Composition and projection.** Deliver the two-canopy example from both markup and USDA. Compare paths, resolved fields, relationships, winning sources, bounds and samples with OpenUSD. Include repeated references, missing targets, cycles, stronger defaults over samples, nested variants, unloaded payloads and instance picking as the respective profiles land. Verify a camera-free asset opens without acquiring an authored camera.
4. **Portable packages.** Extend [ZipWriteOptions and zip_write_entries](../lambda-input/lambda/io/zip_archive.hpp) for root ordering and alignment. Reuse [archive validation and lifetimes](Lambda_IO_Zip.md). Check every member offset, method, CRC, dependency and relative anchor. Include a root that sorts last, duplicate basenames, a missing texture in an unselected variant, a corrupt deferred member and a path escape. Reopen exported packages with OpenUSD and run its USD validation tools.
5. **Broader compatibility.** Gate binary-root and mixed USDA/USDC imports independently from text packages. Include a binary dependency behind a payload and export the edited result as a self-contained text-layer USDZ. Expand composition arcs, time-varying geometry, binding and schema coverage only with independent reference cases. Keep working cases from earlier phases in the regression set.

For each milestone publish a capability matrix with separate columns for **read, preserve, compose, project and write**. A preserved but unevaluated trim, for example, passes only the applicable document columns. Strict operations fail on unsupported semantics. Opt-in previews and lossy exports return a report identifying phase, layer, prim/property path, source location where available, reason and substitution. Register native codec, Lambda package and Radiant replay cases with each owner under D9.4.5v2.

**Design baseline.** Reviewed Lambda-opus `4355bb870`, lambda-input `008299f95` and Radiant `ad86017d9`. External references use the OpenUSD 26.11 release documentation. Pin the reference build and record its version with the conformance fixtures. The checks above are proposed acceptance criteria.

## Appendix S. Superseded authoring proposal

~~Use generic `<prim>`, `<attr>` and `<rel>` elements as the complete public Scene3D representation. Fall back to USD property names and per-object type tables for ambiguous fields.~~

D10.1.11v2 supersedes this proposal on 2027-01-01. Generic specifications remain useful inside the USD document. Putting them on meshes would require scene scripts to understand each source format and repeat schema information on every object.

~~D10.1.11 scoped the vocabulary rule to USD.~~ D10.1.11v2 applies it to every Scene3D adapter. See the [package design](Lambda_Pkg_Scene.md#format-independent-authoring).
