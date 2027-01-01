# Scene3D field mapping for USD interchange

**Ratified design · 2027-01-01 · [D10.1.11v2](../doc/Lambda_Formal_Design.md#d101-document-formats).** This companion to the [USD integration proposal](Lambda_Design_Scene_USD.md) defines the editable Scene3D vocabulary, schema bindings and save behavior for USDA layers and layers inside USDZ packages. See the [static implementation](impl/Lambda_Impl_Scene_USD.md#capability-matrix) and [package reference](../doc/Lambda_Packages.md#static-usd-interchange) for coverage. Time evaluation is deferred.

**Scene3D authors work with ordinary fields.** The format adapter supplies USD names, declarations and conversion rules. A mesh with a single texture coordinate set looks like this.

```lambda
<mesh name:"Panel",
    positions:[[0,0,0], [2,0,0], [2,1,0], [0,1,0]],
    faces:[[0,1,2,3]],
    normals:[[0,0,1], [0,0,1], [0,0,1], [0,0,1]],
    uvs:[[0,0], [1,0], [1,1], [0,1]]>
```

A script reads `panel.uvs` regardless of the source file format. The first UV belongs to the first vertex. Changing a UV is an edit to a pair of numbers. A seam adds an optional index array, shown in [§5](#5-uv-seams-and-custom-fields). The mesh carries no USD field names or type annotations.

**Implementation status.** The [Scene3D buffer schema](../lmd/package/scene/model.ls#L312) already uses `positions`, `normals`, `uvs`, `uvs1` and `indices` on flat buffers. The [modeling package](../lmd/package/scene/blender/mesh.ls) already preserves polygon faces and corners. The editable mesh design combines these conventions. Direct polygon fields require preparation before rendering. The existing runtime format is unchanged.

**Import and save.** The editable scene can stand alone. To preserve the source, retain the USD document and a separate mapping from each object and field to its authored contributions. [§2](#2-one-panel-in-three-representations) follows one quad from USDA through editing to rendering. [§5](#source-preserving-edits) defines how an edit reaches its source.

**Spec linkage.** The [formal semantics](../doc/Lambda_Formal_Semantics.md) govern Lambda values and the [formal design](../doc/Lambda_Formal_Design.md) assigns ownership.

| Sections | Rulings | Application |
|---|---|---|
| 1–7 | D10.1.11v2, D9.1.1v4, D9.1.3v2 | lambda-input preserves typed source documents. Lambda packages map them to Scene3D. |
| 1–5 | S2.1.1v4, S2.2.2v2, S4.1.1, S11.1.6v3, S11.4.1v5, S11.4.5, D3.2.1–D3.2.2 | Check component widths, shape and exact numeric admission. Physical storage cannot establish a USD role. |
| 3, 5–7 | S8.2.2v6, S9.1.2, S16.9.5 | Keep source names separate. Apply explicit edits to snapshots and preserve field absence. |
| 2, 4, 6–7 | S12.1.1v5, S12.1.5v2, D9.5.6v2 | Separate pure preparation from presentation. Only explicit edits affect authored data. |

## 1. What the schema knows

The application schema defines a position once. Its export binding can specify a USD `point3f` for this particular field. Keeping that wire type in the binding frees application authors to use a familiar Lambda name.

```lambda
type Position = f32[3]
type Marker = <marker position: Position>

let marker: Marker = <marker position:[1.0f32, 2.0f32, 3.0f32]>
marker.position
```

A [Lambda type declaration](../doc/Lambda_Type.md#element-types) checks the shape and component types. The USD binding supplies the **meaning** of that shape. For example, `normal3f` and `point3f` both fit `f32[3]`. The numeric values cannot tell the writer which declaration to emit.

| Scene3D field | Meaning in the scene | USD adapter mapping for new assets |
|---|---|---|
| `marker.position` | A point in an application-defined marker | `point3f position` in that application's schema |
| `group.position` | Local translation | `double3 xformOp:translate` plus operation order |
| `mesh.positions` | One XYZ triple per vertex | `point3f[] points` |
| `mesh.faces` | One list of vertex indices per polygon | Derive `int[] faceVertexCounts` and `int[] faceVertexIndices` |
| `mesh.normals` | Surface normals | `normal3f[] normals` |
| `mesh.uvs`, `mesh.uvs1` | Primary and secondary texture coordinates | By convention `texCoord2f[] primvars:st` and `primvars:st1` |
| `mesh.uvIndices` | Primary UV lookup, by face corner by default | `int[] primvars:st:indices` with interpolation on the value property |
| `mesh.colors` | RGB display colors | `color3f[] primvars:displayColor` for RGB |
| `mesh.material` | A material resource ID | Resolve to a material path and author the binding relationship |
| `mesh.side` | Draw both sides when set to `'double'` | `uniform bool doubleSided = true` |
| `mesh.subdivision` | Optional subdivision method | `subdivisionScheme`. Write `"none"` for new ordinary polygons. |
| `camera.focalLength` | Physical lens setting | `float focalLength` with camera unit conversion |
| `physics.'linear-velocity'` | Body velocity in metres per second | `vector3f physics:velocity` in stage units per second |

**The name is local to the schema.** A standard Scene3D group’s `position` means translation. [USD transform operations](https://openusd.org/release/api/class_usd_geom_xformable.html) can use different precisions. A new simple translation will use `double3 xformOp:translate` by policy. A blanket rule that every field named `position` means `point3f` would change the transform's meaning.

Use one versioned set of bindings, with entries for inherited fields, applied API schemas, property kind, declared USD type, variability and allowed shorthand. Generate the native lookup tables and Lambda type declarations from it. A fixed binding supplies the role, precision and shape. A source mapping preserves exceptions. Lambda type aliases help authors read the contract. The writer must never depend on a type alias surviving evaluation.

### Component types and field roles

Use the [USD value table](Lambda_Design_Scene_USD.md#usda-value-types-in-lambda) for scalar widths, tokens, matrices, quaternions, arrays, assets, time codes and expressions. For example, `point3f[]` has payload type `f32[3][]` under S11.1.6v3. A schema supplies the declaration even when the array is empty. A missing field contributes no value.

Choose a binding by object schema, applied extensions and field. The binding describes the source property or group of properties, unit conversion, defaults and inverse operation. A source declaration can refine a binding only when the schema permits it. Report conflicting bindings or incompatible types at the affected object and field. Unknown source properties remain in the layer.

## 2. One panel in three representations

### Authored USDA

```usda
#usda 1.0
(
    defaultPrim = "Panel"
    metersPerUnit = 1
    upAxis = "Y"
)
def Xform "Panel"
{
    double3 xformOp:translate = (1, 2, 3)
    uniform token[] xformOpOrder = ["xformOp:translate"]

    def Mesh "Face"
    {
        point3f[] points = [(0, 0, 0), (2, 0, 0), (2, 1, 0), (0, 1, 0)]
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        uniform token subdivisionScheme = "none"
        uniform bool doubleSided = true
    }
}
```

### Editable Scene3D layer

```lambda
<layer root:"Panel", units:'m', up:'y',
    <group name:"Panel", position:[1.0, 2.0, 3.0],
        <mesh name:"Face", side:'double',
            positions:[[0,0,0], [2,0,0], [2,1,0], [0,1,0]],
            faces:[[0,1,2,3]]>>>
```

The four corners of the quad are visible in one place. At export, taking each face's length yields `[4]`, and concatenating its indices yields `[0,1,2,3]`. Triangles and n-gons work the same way. A script can read `face.positions[2]` or replace one polygon without maintaining two parallel topology arrays.

For a **new** Scene3D polygon mesh, omitted subdivision means plain polygons. The exporter writes that choice explicitly because [USD Mesh](https://openusd.org/release/api/class_usd_geom_mesh.html) defaults to Catmull-Clark. On **import**, an omitted USD scheme therefore produces `subdivision:'catmull-clark'` in the resolved view. The source document remembers that the field was absent. Saving an unrelated edit must leave it absent.

The adapter checks component widths when converting to USDA. Exactly representable small integers work for the coordinates here. A raw Lambda element does not silently change numeric types. A caller using a strict Lambda contract directly can supply `f32` and `i32` literals.

### Renderable Scene3D scene

```lambda
<scene camera:"eye",
    <camera id:"eye", type:'perspective', position:[2,2.5,8], target:[2,2.5,3]>
    <group id:"panel", position:[1,2,3],
        <mesh id:"panel-face",
            <geometry type:'buffer',
                positions:[0,0,0, 2,0,0, 2,1,0, 0,1,0],
                indices:[0,1,2, 0,2,3]>
            <material type:'basic', color:"#d8e5ef", side:'double'>>>>
```

This illustrates one possible projection. The viewer supplies a camera and material. The renderer gets two triangles. Both triangles map back to face 0 of `/Panel/Face`. A hit on either selects the same authored quad. Saving the layer writes four corners, the original transform and the authored metadata. The generated camera, material, IDs and triangle split stay in the view.

**Compatibility.** Inline polygon fields are shorthand for an editable geometry owned by one mesh. For shared geometry, put the same fields on a `<geometry type:'polygon'>` resource and use the existing `geometry` reference. Reject a mesh with both inline positions and a geometry reference. The existing buffer form remains valid. Preparation always produces ordinary drawables. A mesh-local side setting becomes a material setting for the draw, without changing another mesh's shared material. A USD asset layer can be camera-free. Today [scene validation](../lmd/package/scene/model.ls#L864) requires a camera for a complete renderable scene.

## 3. When shorthand is reversible

Use a short field only when its expansion recovers the same authored properties. For transforms, the previous example has exactly one ordered, unsuffixed translation of the expected precision. The inverse mapping emits both the operation and its order. Recognized rotate-about-pivot operations become a pivot and a rotation. Keep the original operation sequence in the source document.

```usda
#usda 1.0
def Xform "Door"
{
    double3 xformOp:translate:pivot = (0.5, 0, 0)
    float xformOp:rotateY = 90
    uniform token[] xformOpOrder = [
        "xformOp:translate:pivot", "xformOp:rotateY", "!invert!xformOp:translate:pivot"
    ]
}
```

```lambda
<group name:"Door", pivot:[0.5,0,0], rotation:[0,math.pi/2,0]>
```

This door rotates by a quarter turn about its local Y axis. Scene3D uses radians. The adapter converts the angle, preserves the source operation precision and reconstructs both pivot operations. For a stack that cannot be expressed by this shorthand, expose an evaluated `matrix` and retain the full stack in the source document. Require an explicit replacement if an edited matrix has no unique inverse mapping. A sparse rotation edit must never introduce a new operation order.

## 4. Existing NURBS compatibility

The following is the **existing** [NURBS package](../lmd/package/scene/nurbs.ls) API. It illustrates direct field access. Existing analytic controls keep their current names for compatibility. A NURBS control point and a sampled mesh vertex have different meanings.

```lambda
import n: lambda.scene.nurbs
let rim = <geometry type:'nurbs-curves', id:"Rim",
    curveVertexCounts:[3], order:[3],
    knots:[0,0,0,1,1,1], ranges:[[0,1]],
    points:[[1,0,0], [1,1,0], [0,1,0]],
    pointWeights:[1.0,sqrt(0.5),1.0]>
n.encode(rim,'usda')^
```

The corresponding property declarations are `int[] curveVertexCounts`, `int[] order`, `double[] knots`, `double2[] ranges`, `point3f[] points` and `double[] pointWeights`. The existing standalone profile uses `id` as the root name. In a general layer the enclosing drawable supplies `name`. Derive the full path from its parents and allocate runtime IDs only during projection. See the [shared canopy](Lambda_Design_Scene_USD.md#example--a-shared-canopy-and-a-local-edit). Reuse the existing geometry evaluator after composition.

## 5. UV seams and custom fields

### Ordinary UVs and seams

**Default UV mapping** uses one UV per position. The vertex index selects both. A seam needs a second lookup because the same vertex can lie on opposite sides of a texture.

```lambda
<mesh name:"Fold",
    positions:[[0,0,0], [1,0,0], [1,1,0], [0,1,0]],
    faces:[[0,1,2], [0,2,3]],
    uvs:[[0,0], [1,0], [1,1], [0,1], [0.5,0], [0.5,1]],
    uvIndices:[0,1,2, 4,5,3]>
```

Read the face corners from left to right, one face at a time.

| Face | Vertex indices | UV indices | UV at vertex 0 |
|---|---|---|---|
| First | 0, 1, 2 | 0, 1, 2 | `[0,0]` |
| Second | 0, 2, 3 | 4, 5, 3 | `[0.5,0]` |

The model still has four positions. The renderer can duplicate vertices 0 and 2 at the seam. A UV edit leaves the polygon topology intact.

**Binding rules.** A direct `uvs` array defaults to one pair per vertex. With `uvIndices`, the default is one index per face corner. For unindexed corner data, or a different binding, supply `uvDomain:'corner'`, `'vertex'`, `'face'` or `'mesh'`. The explicit domain wins. Validate the number of entries against that domain and every index against the UV array. Never guess from equal counts. Preserve any interpolation behavior that needs additional subdivision rules in the source document until the geometry evaluator supports it.

**Other channels.** Use the same convention for normals and colors when their values differ by corner. Preserve `uvs1` for the second set. For more sets, keep named channels in the editable geometry and bind the selected ones to the runtime slots. Resolve the original UV name through the material's texture input. The name `st1` is a convention for new assets, never a requirement on imported files.

| Scene3D domain | Number of values or indices | USD interpolation |
|---|---|---|
| `mesh` | One for the whole mesh | `constant` |
| `face` | Number of polygons | `uniform` |
| `vertex` | Number of positions | `vertex` |
| `corner` | Sum of the polygon sizes | `faceVarying` |

For new UV sets, write the interpolation explicitly. Plain `uvs` uses `vertex` and `uvs` with `uvIndices` uses `faceVarying`, unless `uvDomain` specifies another domain. On import, resolve the USD interpolation first. Preserve `varying` distinctly from `vertex` because subdivision can give different results for the same number of values. Report unsupported behavior before strict projection. Never silently change the interpolation on save.

### Custom fields with a shared schema

```usda
#usda 1.0
def Xform "Rack"
{
    custom uint64 inventory:id = 9007199254740993
    custom point3f[] inspection:marks = []
}
```

```lambda
<group name:"Rack", data:{inventoryId:9007199254740993u64, inspectionMarks:[]}>
```

An application profile maps `inventoryId` and `inspectionMarks` to the two source properties. The shape contract can be shared by every rack.

```lambda
type RackData = {inventoryId:u64, inspectionMarks:f32[3][]}
type Rack = <group name:string, data:RackData>
let rack: Rack = <group name:"RackA",
    data:{inventoryId:9007199254740993u64, inspectionMarks:[]}>
rack.data.inventoryId
```

Pass the profile to both the exporter and the composer. This keeps names and type declarations at the exchange boundary under D10.1.11v2.

```lambda
import usd: lambda.scene.usd
import stage: lambda.scene.stage
let profile={fields:{inventoryId:["inventory:id","uint64"],
                     inspectionMarks:["inspection:marks","point3f[]"]}}
let rack=<group name:"Rack",data:{inventoryId:9007199254740993u64,inspectionMarks:[]}>
let s=stage.compose(usd.from_scene(rack,profile)^,profile)^;
stage.project(s)^.group[0].data
```

The adapter binds the second field to a point array, including when empty. Parse the ID directly as an unsigned 64-bit value. It exceeds 2⁵³. If no profile exists, retain unknown properties in the source document and expose a diagnostic for unsupported editing. Avoid deriving aliases by dropping namespaces, which could merge unrelated fields.

### Indexed UVs across the format boundary

A primvar combines a typed value, an interpolation rule and optional indices. [USD primvars](https://openusd.org/release/api/class_usd_geom_primvar.html) can have independent indexing. The name `st` alone does not determine its declared type.

```usda
#usda 1.0
def Mesh "Tile"
{
    point3f[] points = [(0,0,0), (1,0,0), (1,1,0), (0,1,0)]
    int[] faceVertexCounts = [4]
    int[] faceVertexIndices = [0,1,2,3]
    uniform token subdivisionScheme = "none"
    texCoord2f[] primvars:st = [(0,0), (1,0), (1,1), (0,1)] (
        interpolation = "faceVarying"
    )
    int[] primvars:st:indices = [3,2,1,0]
}
```

```lambda
<mesh name:"Tile", positions:[[0,0,0],[1,0,0],[1,1,0],[0,1,0]],
    faces:[[0,1,2,3]],
    uvs:[[0,0],[1,0],[1,1],[0,1]],
    uvIndices:[3,2,1,0]>
```

### Source-preserving edits

Both `float2[] primvars:st` and `texCoord2f[] primvars:st` can produce exactly this `uvs` field. Use the following save policy.

| Operation | Who supplies the declaration? |
|---|---|
| Export a new mesh | The Scene3D export profile chooses `texCoord2f[]` for primary UVs. |
| Edit an imported UV and save to the original layer | The adapter looks up the source property for the object's stable identity and UV channel. It reuses the original name, type, indexing and interpolation as long as the edit fits. |
| Reopen an editable project | Load its source documents and persisted object-to-property mappings alongside the scene. Keep these mappings outside the mesh. |
| Export standalone Scene3D markup after discarding the source document | Use canonical export defaults. Exact recovery of an ambiguous original declaration is impossible. |
| Change UV topology or replace a channel | Validate the values, indices and domain together. Write only the changed properties. If the change would lose an authored distinction, report the affected field and require an explicit conversion. |

A mapping links a stable scene object and channel to each contributing layer, prim path, property and instance context. Track the values, indices and interpolation separately. For example, an asset may supply the UV values while a shot overrides only the indices. When the artist edits that index list in the shot, write only the index property there. Copying the UV values into the shot would hide future asset edits.

An edit must identify its target layer and have an unambiguous inverse there. If the binding is stale, ambiguous or unsupported, preserve the document and report the affected field. Follow the [stage edit rules](Lambda_Design_Scene_USD.md#3-composition-and-editing-contract) for referenced objects and instances.

Renaming a display label does not invalidate that link. A copied object gets a new identity. When a shared source has several placements, the editor must identify the intended edit target. Preserve the source with the project when exact round trips matter.

## 6. Layers, time and relationships

### Sparse edits

```usda
#usda 1.0
(
    subLayers = [@./panel.usda@]
)
over "Panel"
{
    over "Face"
    {
        token visibility = "invisible"
    }
}
```

```lambda
<layer
    <include src:"./panel.usda">
    <override target:"/Panel/Face", visible:false>>
```

Here `include` means an ordered base layer, and `override` contributes a sparse change at the target. The adapter maps `visible:false` to a local hide. A true value requests inherited visibility and cannot force a child through a hidden parent. Omitting the field leaves the lower layer in control. Creating an override adds no material, transform or camera defaults.

### A default and samples on the same field

```usda
#usda 1.0
def Camera "Detail"
{
    float focalLength = 50
    float focalLength.timeSamples = {
        0: 35,
        24: 70
    }
}
```

```lambda
<camera name:"Detail", focalLength:50.0f32,
    <'keyframe-track' path:"focalLength", type:'number',
        times:[0.0,1.0], values:[35.0f32,70.0f32]>>
```

This camera-local spelling uses [Scene3D track](../lmd/package/scene/animation.ls) vocabulary. This example uses the default USD length scale, so focal lengths are in millimetres. With 24 time codes per second and origin zero, times 0 and 24 become 0 and 1 seconds. The independent default remains 50. Only generate runtime tracks for supported target properties and interpolation. Otherwise evaluate the source at the requested time. Keep the original sample keys in the imported document.

### Other authored states

| User intent | Scene3D spelling or editor action | Adapter responsibility |
|---|---|---|
| Inherit a field | Omit it in the override | Leave the field unauthored. |
| Block a weaker value | Explicit block edit on the field | Preserve the USD value block separately from absence and null. |
| Keep a declaration without a default | Leave the source declaration untouched | Do not synthesize a default value. |
| Bind a material | `material:"oak"` | Resolve the local resource ID to the material path. |
| Use a texture | Connect the appropriate material texture slot | Preserve the original shader graph and its connections. Report unsupported graphs. |
| Place an external model | `<group name:"East", src:"./canopy.usda">` | Preserve the source reference operation, target path and layer-relative spelling. |

Use `field?: T` for a potentially absent field in a sparse schema. A nullable `field: T?` has a different contract under S16.9.5.

## 7. USD Physics follows the same rule

```usda
#usda 1.0
(
    metersPerUnit = 0.01
    kilogramsPerUnit = 1
    upAxis = "Y"
)
def Cube "Crate" (
    prepend apiSchemas = ["PhysicsRigidBodyAPI", "PhysicsCollisionAPI"]
)
{
    double size = 50
    vector3f physics:velocity = (100, 0, 0)
    vector3f physics:angularVelocity = (0, 90, 0)
}
```

```lambda
<mesh name:"Crate",
    physics:{type:'dynamic', 'linear-velocity':[1,0,0],
        'angular-velocity':[0,math.pi/2,0],
        colliders:[{shape:'box', size:[0.5,0.5,0.5]}]},
    <geometry type:'box', size:[0.5,0.5,0.5]>
    <material type:'standard'>>
```

The [`lambda.physics` adapter](Lambda_Pkg_Physics.md#91-usd-physics-ownership) owns this conversion. Scene3D sees a box with 0.5 m sides, linear velocity of 1 m/s along X and angular velocity of π/2 rad/s about Y. The adapter preserves the source units and applied schemas for saving. The viewer's default material is omitted on writeback. A simulation pose enters the document only through an explicit recording operation.

## Appendix A. Qualification

1. **Define the binding table.** Start with Xform, Mesh, Camera, NurbsCurves and NurbsPatch. Add inherited Imageable fields and extension-owned tables. Generate the Lambda contracts and native descriptors together. Require a unique inverse for each supported edit. Reject ambiguous schema bindings for one field. Keep format-specific names out of Scene3D markup.
2. **Keep source documents in lambda-input.** Parse the complete declarations into the USD layer model. Let the Lambda adapter create the compact editable scene and track each field’s source. Parse signed and unsigned integers directly. Write declared types from the same bindings, including typed empty arrays. Reject conflicts with fixed schema types before exporting a misleading declaration.
3. **Compose before preparing a scene.** Resolve prim paths, applied APIs, references and stronger opinions without adding defaults to sparse specs. Share a path map across visual and physics projection. The existing [Scene3D preparation path](../lmd/package/scene/model.ls#L889) consumes complete geometry. Keep source face and corner mappings beside the generated mesh.
4. **Qualify each direction separately.** Reopen written layers with OpenUSD. Compare prim types and paths, declared property types, authored field presence, role, variability, metadata, list operations and values. Check both canonical export from standalone Mark and source-preserving export after reopening a project. Compare the edited quad with the two displayed triangles and confirm the source still contains one polygon.

**Failure cases to include.** Supply a two-component position, a `uint64` beyond its maximum, a `float3` where a fixed schema requires `point3f`, an unknown empty array without a declaration, a transform stack with an inverse pivot and a shot override with no base file. The first four need a property-specific error when authoring. The last two must remain writable in their original form. An importer may retain an incompatible declaration for inspection but must report it before strict projection.

**Example scope.** Evaluate each Lambda block as data and parse each USDA block with OpenUSD. Validate the prepared panel through `scene.validate`. Reopen the standalone curve from `n.encode` with OpenUSD. Save the USDA panel as `panel.usda` beside the visibility override and flatten the latter. Check that the resulting mesh has one quad and `visibility = "invisible"`. These checks exercise the example inputs independently. Full conformance requires the adapter to perform the conversions in both directions.

**OpenUSD references.** See [prim definitions](https://openusd.org/release/api/class_usd_prim_definition.html), [point-based geometry](https://openusd.org/release/api/class_usd_geom_point_based.html), [mesh topology](https://openusd.org/release/api/class_usd_geom_mesh.html), [camera](https://openusd.org/release/api/class_usd_geom_camera.html) and [physics](https://openusd.org/release/api/usd_physics_page_front.html). The [USD proposal](Lambda_Design_Scene_USD.md#appendix-s-superseded-authoring-proposal) records the superseded representation.
