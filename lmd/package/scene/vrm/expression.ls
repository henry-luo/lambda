// D9.3.4: interpret VRM expressions against the retained glTF node identities.
import projection: .projection
import transform: lambda.scene.transform
import scene_dom: lambda.scene.dom
import model: lambda.scene.model
import color: lambda.color

let categories = {blink:["blink", "blinkLeft", "blinkRight"],
    mouth:["aa", "ih", "ou", "ee", "oh"],
    lookAt:["lookUp", "lookDown", "lookLeft", "lookRight"]}
let overrides = {blink:"overrideBlink", mouth:"overrideMouth", lookAt:"overrideLookAt"}
pub let preset_names = ["happy","angry","sad","relaxed","surprised","aa","ih","ou","ee","oh",
    "blink","blinkLeft","blinkRight","lookUp","lookDown","lookLeft","lookRight","neutral"]

fn expression_entry(key, spec, values, allow_material, allow_texture) map^ {
    let label = string(key)^
    let checked = if (not (spec is map)) raise error("vrm expression: expression must be an object")
    let is_binary = if (spec.isBinary == null) false else spec.isBinary
    let checked_binary = if (not (is_binary is bool)) raise error("vrm expression: isBinary must be boolean")
    let input = if (contains([for (key, value in values) string(key)], label)) values[label] else 0
    let checked_input = if (not transform.numeric(input)) raise error("vrm expression: weight must be finite")
    let bounded = max(0, min(1, input))
    let output = if (is_binary) (if (bounded > 0.5) 1 else 0) else bounded
    let checked_overrides = [for (category, field in overrides)
        if (spec[field] != null and not contains(["none", "block", "blend"], spec[field]))
            raise error("vrm expression: invalid override")
        else if (contains(categories[string(category)], label) and spec[field] != null and spec[field] != "none")
            raise error("vrm expression: an expression cannot override its own category") else true]
    let unsupported = if ((not allow_material and spec.materialColorBinds != null) or (not allow_texture and spec.textureTransformBinds != null) or spec.extensions != null)
        raise error("vrm expression: material, texture and extension bindings are unsupported")
    let binds = if (spec.morphTargetBinds == null) [] else spec.morphTargetBinds
    let checked_binds = if (not (binds is array)) raise error("vrm expression: morphTargetBinds must be an array");
    {label:label, spec:spec, is_binary:is_binary, output:output, binds:binds}
}

fn modifier(entries, category) number^ {
    let field = overrides[category]
    let amounts = [for (entry in entries)
        if (entry.spec[field] == "block" and entry.output > 0) 1
        else if (entry.spec[field] == "blend") entry.output else 0];
    max(0, 1 - sum(amounts))
}

fn effective(entry, entries) number^ {
    let selected = [for (category, labels in categories where contains(labels, entry.label)^) string(category)]
    let scale: number = if (len(selected) == 0) 1 else modifier(entries, selected[0])^
    if (entry.is_binary and scale < 1) 0 else entry.output * scale
}

// Validate weights and overrides once for every binding family.
fn expression_entries(document, values, allow_material, allow_texture) array^ {
    let expressions = document.json.extensions.VRMC_vrm.expressions
    let checked_expressions = if (expressions != null and not (expressions is map))
        raise error("vrm expression: expressions must be an object")
    let checked_extensions = if (expressions.extensions != null) raise error("vrm expression: extensions are unsupported")
    let preset = if (expressions.preset == null) {} else expressions.preset
    let custom = if (expressions.custom == null) {} else expressions.custom
    let checked_maps = if (not (preset is map and custom is map)) raise error("vrm expression: expected expression maps")
    let duplicates = [for (key, spec in custom where preset[string(key)^] != null) key]
    let checked_duplicates = if (len(duplicates) > 0) raise error("vrm expression: duplicate expression name")
    let entries = [*[for (key, spec in preset) expression_entry(key, spec, values, allow_material, allow_texture)^],
        *[for (key, spec in custom) expression_entry(key, spec, values, allow_material, allow_texture)^]]
    let unknown = [for (key, value in values where not contains([for (entry in entries) entry.label], string(key)^)^) key]
    let checked_unknown = if (len(unknown) > 0) raise error("vrm expression: unknown expression");
    entries
}

fn source_bindings(spec, field) array^ {
    let present = contains([for (key, value in spec) string(key)^],field)^
    let value = spec[field];
    if (not present) [] else if (not (value is array) or len(value) == 0)
        raise error("vrm expression: invalid " ++ field) else value
}
// A target index must exist on each primitive of the referenced mesh.
pub fn source_mesh_target(meshes, mesh_index, target) bool^ {
    let checked_mesh = if (not (meshes is array and mesh_index is int and mesh_index >= 0 and
        mesh_index < len(meshes)^ and meshes[mesh_index] is map)) raise error("vrm expression: invalid mesh index")
    let primitives = meshes[mesh_index].primitives
    let checked_targets = if (not (target is int and target >= 0 and primitives is array) or len(primitives) == 0 or
        any([for (primitive in primitives) not (primitive.targets is array) or target >= len(primitive.targets)^]))
        raise error("vrm expression: morph target index is not present in every primitive");
    true
}
// Source checks do not require a render projection or interpret opaque extensions.
fn source_morph(bind, json) bool^ {
    let nodes = json.nodes, meshes = json.meshes
    let valid = if (not (bind is map and nodes is array and meshes is array and bind.node is int and
        bind.node >= 0 and bind.node < len(nodes)^ and bind.index is int and bind.index >= 0 and
        transform.numeric(bind.weight)^ and bind.weight >= 0 and bind.weight <= 1))
        raise error("vrm expression: invalid source morph binding")
    let mesh_index = nodes[bind.node].mesh
    let checked_mesh = if (not (mesh_index is int and mesh_index >= 0 and mesh_index < len(meshes)^))
        raise error("vrm expression: morph binding node has no mesh");
    source_mesh_target(meshes,mesh_index,bind.index)^
}
fn source_material(bind, materials, color_bind) bool^ {
    let checked = if (not (bind is map and materials is array and bind.material is int and
        bind.material >= 0 and bind.material < len(materials)^))
        raise error("vrm expression: invalid material binding index")
    let color = if (color_bind and (not contains(["color","emissionColor","shadeColor","matcapColor","rimColor","outlineColor"],bind.type)^ or
        not transform.vector(bind.targetValue,4)^)) raise error("vrm expression: invalid material color binding")
    let texture = if (not color_bind and ((bind.scale != null and not transform.vector(bind.scale,2)^) or
        (bind.offset != null and not transform.vector(bind.offset,2)^)))
        raise error("vrm expression: invalid texture transform binding");
    true
}
pub fn check_document_references(document: element) bool^ {
    let json = document.json, data = json.extensions.VRMC_vrm.expressions;
    if (data == null) true else {
        let checked = if (not (data is map) or (data.preset != null and not (data.preset is map)) or
            (data.custom != null and not (data.custom is map))) raise error("vrm expression: invalid expression maps")
        let preset = if (data.preset == null) {} else data.preset
        let custom = if (data.custom == null) {} else data.custom
        let specs = [*[for (key, value in preset where contains(preset_names,string(key)^)^) value],
            *[for (key, value in custom) value]]
        let invalid = if (any([for (spec in specs) not (spec is map)])) raise error("vrm expression: invalid expression")
        let morphs = [for (spec in specs) *source_bindings(spec,"morphTargetBinds")^]
        let colors = [for (spec in specs) *source_bindings(spec,"materialColorBinds")^]
        let textures = [for (spec in specs) *source_bindings(spec,"textureTransformBinds")^]
        let checked_morphs = [for (bind in morphs) source_morph(bind,json)^]
        let checked_colors = [for (bind in colors) source_material(bind,json.materials,true)^]
        let checked_textures = [for (bind in textures) source_material(bind,json.materials,false)^];
        true
    }
}

fn checked_bind(bind, json, meshes) map^ {
    let source_nodes = json.nodes
    let valid = if (not (bind is map and bind.node is int and bind.index is int and
        bind.node >= 0 and bind.node < len(source_nodes) and bind.index >= 0 and
        transform.numeric(bind.weight) and bind.weight >= 0 and bind.weight <= 1))
        raise error("vrm expression: invalid morph target binding")
    let complete = projection.check_node(json, meshes, bind.node)^
    let targets = [for (mesh in meshes where mesh["gltf-node"] == bind.node) mesh]
    let checked = if (any([for (mesh in targets)
        not (mesh["morph-weights"] is array) or bind.index >= len(mesh["morph-weights"])]))
        raise error("vrm expression: morph target is not represented in the scene");
    bind
}

fn morph_weight(mesh, i, contributions) number^ {
    let matching = [for (bind in contributions where bind.node == mesh["gltf-node"] and bind.index == i) bind.weight];
    if (len(matching) > 0) sum(matching) else mesh["morph-weights"][i]
}

// Recompute bound indices from zero, leaving unrelated initial morph weights intact.
fn morph_updates(loaded: map, values: map, allow_material: bool, allow_texture: bool) array^ {
    let document = loaded.document
    let scene = loaded.scene
    let checked_scene = if (not (scene is element and document.json.nodes is array))
        raise error("vrm expression: expected a loaded VRM")
    let entries = expression_entries(document,values,allow_material,allow_texture)^
    let meshes = projection.drawables(scene)^
    let contributions = [for (entry in entries, bind in entry.binds,
        let valid = checked_bind(bind, document.json, meshes)^)
        {node:valid.node, index:valid.index, weight:valid.weight * effective(entry, entries)^}];
    [for (mesh in meshes where any([for (bind in contributions) bind.node == mesh["gltf-node"]]))
        {id:mesh.id, weights:[for (i in 0 to len(mesh["morph-weights"])^ - 1)
            morph_weight(mesh, i, contributions)^]}]
}

pub fn morphs(loaded: map, values: map) array^ => morph_updates(loaded,values,false,false)^

// One table connects retained glTF factors, expression kinds and scene attributes.
pub let mtoon_color_specs = [
    {kind:"shadeColor",field:"shadeColorFactor",attribute:"mtoon-shade",fallback:[0,0,0],label:"Shade"},
    {kind:"rimColor",field:"parametricRimColorFactor",attribute:"mtoon-rim",fallback:[0,0,0],label:"Rim"},
    {kind:"matcapColor",field:"matcapFactor",attribute:"mtoon-matcap",fallback:[1,1,1],label:"MatCap"},
    {kind:"outlineColor",field:"outlineColorFactor",attribute:"mtoon-outline",fallback:[0,0,0],label:"Outline"}]
let mtoon_color_fields = map([for (spec in mtoon_color_specs) (spec.kind,spec.field)])
let mtoon_color_attributes = map([for (spec in mtoon_color_specs) (spec.kind,spec.attribute)])
let mtoon_color_defaults = map([for (spec in mtoon_color_specs) (spec.kind,spec.fallback)])
fn material_bind(bind, materials) map^ {
    let checked = if (not (bind is map and bind.material is int and materials is array and
        bind.material >= 0 and bind.material < len(materials)^ and
        contains(["color","emissionColor","shadeColor","rimColor","matcapColor","outlineColor"],bind.type)^ and transform.vector(bind.targetValue,4)^))
        raise error("vrm expression: invalid or unsupported material color binding")
    let checked_shade = if (mtoon_color_fields[bind.type] != null and
        not (materials[bind.material].extensions.VRMC_materials_mtoon is map))
        raise error("vrm expression: toon color requires an MToon material")
    let unsupported = if (bind.extensions != null) raise error("vrm expression: unsupported material color extension");
    bind
}
fn material_base(material, kind) array^ {
    let value = if (kind == "color")
        (if (material.pbrMetallicRoughness.baseColorFactor == null) [1,1,1,1]
            else material.pbrMetallicRoughness.baseColorFactor)
        else if (mtoon_color_fields[kind] != null) {
            let factor = material.extensions.VRMC_materials_mtoon[mtoon_color_fields[kind]];
            if (factor == null) mtoon_color_defaults[kind] else factor
        }
        else (if (material.emissiveFactor == null) [0,0,0] else material.emissiveFactor)
    let size = if (kind == "color") 4 else 3;
    if (transform.vector(value,size)^) value else raise error("vrm expression: invalid material base color")
}
fn color_binds(entry) array^ {
    let bindings = if (entry.spec.materialColorBinds == null) [] else entry.spec.materialColorBinds;
    if (bindings is array) bindings else raise error("vrm expression: materialColorBinds must be an array")
}
// Colors are linear glTF factors; contributions add deltas from the retained base.
pub fn material_colors(document: element, values: map, allow_texture = false) array^ {
    let entries = expression_entries(document,values,true,allow_texture)^
    let materials = document.json.materials
    let contributions = [for (entry in entries) for (bind in color_binds(entry)^,
        let valid = material_bind(bind,materials)^)
        {material:valid.material,type:valid.type,target:valid.targetValue,weight:effective(entry,entries)^}]
    let keys = unique([for (bind in contributions) string(bind.material)^ ++ ":" ++ bind.type]);
    [for (key in keys,
        let matching = [for (bind in contributions where string(bind.material)^ ++ ":" ++ bind.type == key) bind],
        let material = matching[0].material, let kind = matching[0].type,
        let base = material_base(materials[material],kind)^)
        {material:material,type:kind,value:[for (i in 0 to len(base)^ - 1)
            base[i] + sum([for (bind in matching) (bind.target[i] - base[i]) * bind.weight])]}]
}

// Build all renderer updates before touching a shared material in the DOM.
pub fn material_updates(loaded: map, values: map, allow_texture = false) array^ {
    let checked = if (not (loaded.scene is element and loaded.document is element))
        raise error("vrm expression: expected a loaded VRM")
    let factors = material_colors(loaded.document,values,allow_texture)^
    let materials = [for (node in model.nodes(loaded.scene)^ where name(node)^ == 'material') node]
    let resolved = [for (factor in factors,
        let matches = [for (material in materials where material["gltf-material"] == factor.material) material])
        {factor:factor,matches:matches}]
    let missing = [for (entry in resolved where len(entry.matches)^ == 0 or
        any([for (material in entry.matches) not (material.id is string)])) entry.factor.material]
    let checked_matches = if (len(missing) > 0) raise error("vrm expression: material projection is incomplete")
    let invalid = [for (entry in resolved where any([for (component in entry.factor.value) component < 0 or component > 1]) or
        (entry.factor.type == "emissionColor" and any([for (material in entry.matches) material.type == 'basic'])) or
        (mtoon_color_fields[entry.factor.type] != null and any([for (material in entry.matches) material.mtoon != true]))) entry.factor.material]
    let checked_range = if (len(invalid) > 0) raise error("vrm expression: material factor is unsupported by the renderer");
    [for (entry in resolved) for (material in entry.matches,
        let factor = entry.factor, let rgba = factor.value,
        let encoded = color.hex([*[for (i in 0 to 2) color.srgb_from_linear(rgba[i])^],1])^)
        {id:material.id,attribute:if (factor.type == "color") "color" else if (mtoon_color_attributes[factor.type] != null)
            mtoon_color_attributes[factor.type] else "emissive",value:encoded,
         opacity:if (factor.type == "color") (if (material["alpha-mode"] == 'opaque') 1 else rgba[3]) else null}]
}
fn texture_binds(entry) array^ {
    let bindings = if (entry.spec.textureTransformBinds == null) [] else entry.spec.textureTransformBinds;
    if (bindings is array) bindings else raise error("vrm expression: textureTransformBinds must be an array")
}
fn texture_bind(bind, materials) map^ {
    let scale = if (bind.scale == null) [1,1] else bind.scale
    let offset = if (bind.offset == null) [0,0] else bind.offset
    let checked = if (not (bind is map and bind.material is int and materials is array and
        bind.material >= 0 and bind.material < len(materials)^ and transform.vector(scale,2)^ and
        transform.vector(offset,2)^)) raise error("vrm expression: invalid texture transform binding")
    let unsupported = if (bind.extensions != null) raise error("vrm expression: unsupported texture transform extension");
    {material:bind.material,scale:scale,offset:offset}
}
// Source factors are retained separately because an affine matrix cannot recover a zero-scale rotation.
fn texture_matrix(texture, contributions) array^ {
    let authored = texture["uv-transform"] != null
    let source_scale = if (texture["gltf-uv-scale"] == null) [1,1] else texture["gltf-uv-scale"]
    let source_offset = if (texture["gltf-uv-offset"] == null) [0,0] else texture["gltf-uv-offset"]
    let rotation = if (texture["gltf-uv-rotation"] == null) 0 else texture["gltf-uv-rotation"]
    let checked = if ((authored and (texture["gltf-uv-scale"] == null or texture["gltf-uv-offset"] == null or
        texture["gltf-uv-rotation"] == null)) or not transform.vector(source_scale,2)^ or
        not transform.vector(source_offset,2)^ or not transform.numeric(rotation))
        raise error("vrm expression: missing source texture transform")
    let scale = [for (i in 0 to 1) source_scale[i] + sum([for (bind in contributions)
        (bind.scale[i] - source_scale[i]) * bind.weight])]
    let offset = [for (i in 0 to 1) source_offset[i] + sum([for (bind in contributions)
        (bind.offset[i] - source_offset[i]) * bind.weight])]
    let checked_result = if (not transform.vector(scale,2)^ or not transform.vector(offset,2)^)
        raise error("vrm expression: invalid resulting texture transform")
    let c = cos(rotation), s = sin(rotation)
    let matrix = [c*scale[0],s*scale[1],offset[0]-s*scale[1],0-s*scale[0],c*scale[1],1-c*scale[1]-offset[1]];
    if (transform.vector(matrix,6)^) matrix else raise error("vrm expression: invalid resulting texture transform")
}
// glTF texture resources are per material map; material copies may share the same resource.
pub fn texture_updates(loaded: map, values: map) array^ {
    let checked = if (not (loaded.scene is element and loaded.document is element))
        raise error("vrm expression: expected a loaded VRM")
    let entries = expression_entries(loaded.document,values,true,true)^
    let source = loaded.document.json.materials
    let contributions = [for (entry in entries) for (bind in texture_binds(entry)^,
        let valid = texture_bind(bind,source)^)
        {material:valid.material,scale:valid.scale,offset:valid.offset,weight:effective(entry,entries)^}]
    let indices = unique([for (bind in contributions) bind.material])
    let nodes = model.nodes(loaded.scene)^
    let materials = [for (node in nodes where name(node)^ == 'material') node]
    let textures = [for (node in nodes where name(node)^ == 'texture') node]
    let groups = [for (index in indices, let matches = [for (material in materials where material["gltf-material"] == index) material],
        let refs = unique([for (material in matches) for (key in ["texture",*model.MAPS]
            where key != "mtoon-matcap-texture" and material[key] != null) material[key]]))
        {index:index,matches:matches,refs:refs}]
    let missing = [for (group in groups where len(group.matches)^ == 0 or
        any([for (ref in group.refs) not any([for (texture in textures) texture.id == ref])])) group.index]
    let checked_refs = if (len(missing) > 0) raise error("vrm expression: texture projection is incomplete")
    let all_refs = [for (group in groups) for (ref in group.refs) ref]
    let checked_shared = if (len(unique(all_refs)) != len(all_refs))
        raise error("vrm expression: texture resource is shared across source materials");
    [for (group in groups) for (ref in group.refs,
        let texture = [for (node in textures where node.id == ref) node][0],
        let matching = [for (bind in contributions where bind.material == group.index) bind])
        {id:ref,attribute:"uv-transform",value:texture_matrix(texture,matching)^}]
}

// Resolve all targets before making the first DOM edit, including mixed expressions.
fn morph_edits(updates) array => [for (update in updates)
    {id:update.id,attribute:"morph-weights",value:update.weights}]
fn material_edits(updates) array => [for (update in updates)
    *[{id:update.id,attribute:update.attribute,value:update.value},
        *(if (update.opacity == null) [] else [{id:update.id,attribute:"opacity",value:update.opacity}])]]
pub pn apply_edits(owner, edits) {
    let targets = [for (change in edits) scene_dom.node(owner,change.id)]
    if (any([for (target in targets) target == null])) raise error("vrm expression: scene target is missing")
    if (len(edits) > 0) {
        for (i in 0 to len(edits) - 1) scene_dom.attr(targets[i],edits[i].attribute,edits[i].value)^
    }
    return len(edits)
}
pub pn apply_morphs(owner, loaded: map, values: map) {
    let updates = morphs(loaded,values)^
    apply_edits(owner,morph_edits(updates))^
    return len(updates)
}
pub pn apply_materials(owner, loaded: map, values: map) {
    let updates = material_updates(loaded,values)^
    apply_edits(owner,material_edits(updates))^
    return len(updates)
}
// Calculate both families before any DOM mutation, so an unsupported binding fails safely.
pub fn updates(loaded: map, values: map) map^ {
    let morphs = morph_updates(loaded,values,true,true)^
    let materials = material_updates(loaded,values,true)^
    let textures = texture_updates(loaded,values)^;
    {morphs:morphs,materials:materials,textures:textures}
}
pub fn edits(changes: map) array =>
    [*morph_edits(changes.morphs),*material_edits(changes.materials),*changes.textures]
pub pn apply_all(owner, loaded: map, values: map) {
    let changes = updates(loaded,values)^
    return apply_edits(owner,edits(changes))
}
