// D9.3.4: VRM 0.x mesh-indexed blend shapes project to source-node bindings.
import glb: lambda.scene.glb
import t: lambda.scene.transform
import expression: .expression
import legacy_material: .v0_material

pub let presets = {a:"aa",e:"ee",i:"ih",o:"oh",u:"ou",blink:"blink",joy:"happy",angry:"angry",
    sorrow:"sad",fun:"relaxed",lookup:"lookUp",lookdown:"lookDown",lookleft:"lookLeft",lookright:"lookRight",
    blink_l:"blinkLeft",blink_r:"blinkRight",neutral:"neutral"}
pub fn legacy_preset(name: string) any^ {
    let matches = [for (key,value in presets where value == name) string(key)^];
    if (len(matches) == 0) null else matches[0]
}
pub let color_properties = {'_Color':"color",'_EmissionColor':"emissionColor",'_ShadeColor':"shadeColor",
    '_RimColor':"rimColor",'_OutlineColor':"outlineColor"}
pub fn legacy_color_property(kind: string) any^ {
    let matches = [for (key,value in color_properties where value == kind) string(key)^];
    if (len(matches) == 0) null else matches[0]
}

fn convert_bind(bind, nodes, meshes) array^ {
    let weight = if (bind.weight == null) 100 else bind.weight
    let checked = if (not (bind is map and bind.mesh is int and bind.mesh >= 0 and bind.mesh < len(meshes)^ and
        bind.index is int and bind.index >= 0 and t.numeric(weight) and weight >= 0 and weight <= 100))
        raise error("vrm 0: invalid blend shape binding")
    let matches = [for (i,node in nodes where node.mesh == bind.mesh) i]
    let missing = if (len(matches) == 0) raise error("vrm 0: blend shape mesh has no source node");
    [for (index in matches) {node:index,index:bind.index,weight:weight/100.0}]
}
fn material_bind(bind, materials) map^ {
    let checked = if (not (bind is map and bind.materialName is string and bind.propertyName is string and
        t.vector(bind.targetValue,4)^)) raise error("vrm 0: invalid material expression binding")
    let kind = color_properties[bind.propertyName]
    let supported = if (kind == null and bind.propertyName != "_MainTex_ST")
        raise error("vrm 0: unsupported material expression property")
    let matches = [for (i, material in materials where material.name == bind.materialName) i]
    let missing = if (len(matches) == 0) raise error("vrm 0: material expression name has no match")
    let values = bind.targetValue;
    {colors:if (kind == null) [] else [for (index in matches) {material:index,type:kind,targetValue:values}],
     textures:if (kind != null) [] else [for (index in matches)
        {material:index,scale:[values[0],values[1]],offset:[values[2],1-values[1]-values[3]]}]}
}
pub fn convert_group(group, nodes, meshes, materials) map^ {
    let checked = if (not (group is map) or (group.isBinary != null and not (group.isBinary is bool)))
        raise error("vrm 0: invalid blend shape group")
    let preset = if (group.presetName is string) presets[group.presetName] else null
    let label = if (preset != null) preset else group.name
    let checked_name = if (not (label is string) or len(label)^ == 0) raise error("vrm 0: blend shape name is required")
    let binds = if (group.binds == null) [] else group.binds
    let material_values = if (group.materialValues == null) [] else group.materialValues
    let checked_binds = if (not (binds is array and material_values is array)) raise error("vrm 0: invalid blend shape bindings")
    let converted = [for (bind in binds) *convert_bind(bind,nodes,meshes)^]
    let material_changes = [for (bind in material_values) material_bind(bind,materials)^];
    {name:label,value:{isBinary:group.isBinary == true,morphTargetBinds:converted,
        materialColorBinds:[for (item in material_changes) *item.colors],
        textureTransformBinds:[for (item in material_changes) *item.textures]}}
}
pub fn profile(document: element) map^ {
    let json = document.json
    let master = json.extensions.VRM.blendShapeMaster
    let checked = if (master != null and not (master is map)) raise error("vrm 0: invalid blend shape master")
    let groups = if (master.blendShapeGroups == null) [] else master.blendShapeGroups
    let nodes = if (json.nodes == null) [] else json.nodes
    let meshes = if (json.meshes == null) [] else json.meshes
    let materials = if (json.materials == null) [] else json.materials
    let arrays = if (not (groups is array and nodes is array and meshes is array and materials is array)) raise error("vrm 0: invalid blend shape arrays")
    let converted = [for (group in groups) convert_group(group,nodes,meshes,materials)^]
    let labels = [for (item in converted) item.name]
    let unique_names = if (len(unique(labels)) != len(labels)) raise error("vrm 0: duplicate blend shape name");
    {names:labels,expressions:{preset:map([for (item in converted) (item.name,item.value)])}}
}
fn projected(loaded: map) map^ {
    let document = loaded.document
    let profile = profile(document)^
    let material_projection = legacy_material.project(document)^
    let projected_document = material_projection.document
    let json = projected_document.json
    let temporary = glb.replace_json(projected_document,{*:json,extensions:{*:json.extensions,
        VRMC_vrm:{expressions:profile.expressions}}})^;
    {*:loaded,document:temporary}
}
pub fn updates(loaded: map, values: map) map^ => expression.updates(projected(loaded)^,values)^
pub pn apply_all(owner, loaded: map, values: map) {
    return expression.apply_all(owner,projected(loaded)^,values)
}
