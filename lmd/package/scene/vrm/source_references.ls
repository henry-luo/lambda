// D9.3.4: validate known source indices without imposing renderer capability limits.
import expression: .expression
import transform: lambda.scene.transform
import spring: .spring
import constraint: .constraints
import graph: lambda.scene.gltf_graph
import legacy_expression: .v0_expression

fn optional_array(value, label, allow_empty = false) array^ {
    if (value == null) [] else if (value is array and (allow_empty or len(value) > 0)) value
    else raise error("vrm references: invalid " ++ label)
}
pub fn field_present(value, field) bool^ => contains([for (key,item in value) string(key)^],field)^
// VRM 0 vectors use optional named components, without 1.0's numeric bounds.
fn legacy_vector_valid(value) bool^ => value is map and
    all([for (key in ["x","y","z"] where field_present(value,key)^) value[key] is number])

// Legacy bindings address meshes directly and use -1 for an absent spring center.
pub fn legacy(document: element) bool^ {
    let json = document.json, legacy = json.extensions.VRM
    let nodes = if (json.nodes == null) [] else json.nodes
    let meshes = if (json.meshes == null) [] else json.meshes
    let materials = if (json.materials == null) [] else json.materials
    let checked_arrays = if (not (nodes is array and meshes is array and materials is array))
        raise error("vrm 0 references: invalid glTF arrays")
    let secondary = legacy.secondaryAnimation
    let checked_secondary = if (field_present(legacy,"secondaryAnimation")^ and not (secondary is map))
        raise error("vrm 0 references: invalid secondary animation")
    let checked_legacy_arrays = if (secondary is map and any([for (key in ["colliderGroups","boneGroups"]
        where field_present(secondary,key)^) not (secondary[key] is array)]))
        raise error("vrm 0 references: invalid secondary arrays")
    let colliders = optional_array(secondary.colliderGroups,"legacy collider groups",true)^
    let springs = optional_array(secondary.boneGroups,"legacy spring groups",true)^
    let invalid_colliders = [for (entry in colliders where not (entry is map and
        (entry.node == null or index_valid(entry.node,len(nodes)^)^))) entry]
    let checked_colliders = if (len(invalid_colliders) > 0) raise error("vrm 0 references: invalid collider node")
    let invalid_collider_data = [for (group in colliders, let entries = if (group.colliders == null) [] else group.colliders
        where (field_present(group,"node")^ and group.node == null) or
            (field_present(group,"colliders")^ and not (group.colliders is array)) or
            (entries is array and any([for (entry in entries) not (entry is map) or
                (field_present(entry,"radius")^ and not (entry.radius is number)) or
                (field_present(entry,"offset")^ and not legacy_vector_valid(entry.offset)^)]))) group]
    let checked_collider_data = if (len(invalid_collider_data) > 0) raise error("vrm 0 references: invalid collider data")
    let invalid_springs = [for (entry in springs where not (entry is map and
        (entry.center == null or entry.center == -1 or index_valid(entry.center,len(nodes)^)^) and
        (entry.bones == null or (entry.bones is array and all([for (node in entry.bones) index_valid(node,len(nodes)^)^])^)) and
        (entry.colliderGroups == null or (entry.colliderGroups is array and
            all([for (index in entry.colliderGroups) index_valid(index,len(colliders)^)^])^)))) entry]
    let checked_springs = if (len(invalid_springs) > 0) raise error("vrm 0 references: invalid spring node or collider group")
    let invalid_spring_data = [for (group in springs where
        (field_present(group,"comment")^ and not (group.comment is string)) or
        any([for (key in ["stiffiness","gravityPower","dragForce","hitRadius"] where field_present(group,key)^)
            not (group[key] is number)]) or
        (field_present(group,"gravityDir")^ and not legacy_vector_valid(group.gravityDir)^) or
        any([for (key in ["bones","colliderGroups"] where field_present(group,key)^) not (group[key] is array)]) or
        (field_present(group,"center")^ and not (group.center is int))) group]
    let checked_spring_data = if (len(invalid_spring_data) > 0) raise error("vrm 0 references: invalid spring data")
    let first = legacy.firstPerson
    let checked_first = if (first != null and not (first is map)) raise error("vrm 0 references: invalid first person")
    let annotations = optional_array(first.meshAnnotations,"legacy mesh annotations",true)^
    let invalid_first = if ((first.firstPersonBone != null and first.firstPersonBone != -1 and
        not index_valid(first.firstPersonBone,len(nodes)^)^) or any([for (entry in annotations)
            not (entry is map and index_valid(entry.mesh,len(meshes)^)^)]))
        raise error("vrm 0 references: invalid first-person node or mesh")
    let master = legacy.blendShapeMaster
    let checked_master = if (field_present(legacy,"blendShapeMaster")^ and not (master is map))
        raise error("vrm 0 references: invalid blend shape master")
    let checked_master_groups = if (master is map and field_present(master,"blendShapeGroups")^ and
        not (master.blendShapeGroups is array)) raise error("vrm 0 references: invalid blend shape groups")
    let groups = optional_array(master.blendShapeGroups,"legacy blend shape groups",true)^
    let invalid_groups = if (any([for (group in groups) not (group is map)])) raise error("vrm 0 references: invalid blend shape group")
    let invalid_group_fields = [for (group in groups where
        (field_present(group,"name")^ and not (group.name is string)) or
        (field_present(group,"isBinary")^ and not (group.isBinary is bool)) or
        (field_present(group,"presetName")^ and not (group.presetName is string and
            (group.presetName == "unknown" or legacy_expression.presets[group.presetName] != null))) or
        any([for (key in ["binds","materialValues"] where field_present(group,key)^) not (group[key] is array)])) group]
    let checked_group_fields = if (len(invalid_group_fields) > 0) raise error("vrm 0 references: invalid blend shape group fields")
    let binds = [for (group in groups) *optional_array(group.binds,"legacy morph binds",true)^]
    let checked_binds = [for (bind in binds, let weight = if (bind.weight == null) 100 else bind.weight,
        let valid = if (not (bind is map and transform.numeric(weight)^ and weight >= 0 and weight <= 100) or
            (field_present(bind,"weight")^ and bind.weight == null))
            raise error("vrm 0 references: invalid blend shape weight"))
        expression.source_mesh_target(meshes,bind.mesh,bind.index)^]
    let material_binds = [for (group in groups) *optional_array(group.materialValues,"legacy material binds",true)^]
    let invalid_material = if (any([for (bind in material_binds) not (bind is map and bind.materialName is string) or
        not any([for (material in materials) material.name == bind.materialName])]))
        raise error("vrm 0 references: material name has no match")
    let invalid_material_fields = if (any([for (bind in material_binds)
        (field_present(bind,"propertyName")^ and not (bind.propertyName is string)) or
        (field_present(bind,"targetValue")^ and not (bind.targetValue is array and
            all([for (value in bind.targetValue) value is number])))]))
        raise error("vrm 0 references: invalid material binding fields");
    true
}
pub fn index_valid(value, count) bool => value is int and value >= 0 and value < count

// D9.3.4/D9.5.6v2: source factors and their native projection share one editing vocabulary.
pub let mtoon_numeric_fields = [
    {field:"giEqualizationFactor",attribute:"mtoon-gi-equalization",fallback:0.9,label:"GI equalization"},
    {field:"shadingShiftFactor",attribute:"mtoon-shift",fallback:0,label:"Shading shift"},
    {field:"shadingToonyFactor",attribute:"mtoon-toony",fallback:0.9,label:"Shading toony"},
    {field:"rimLightingMixFactor",attribute:"mtoon-rim-mix",fallback:1,label:"Rim lighting mix"},
    {field:"parametricRimFresnelPowerFactor",attribute:"mtoon-rim-power",fallback:5,label:"Rim Fresnel power"},
    {field:"parametricRimLiftFactor",attribute:"mtoon-rim-lift",fallback:0,label:"Rim lift"},
    {field:"outlineWidthFactor",attribute:"mtoon-outline-width",fallback:0,label:"Outline width"},
    {field:"outlineLightingMixFactor",attribute:"mtoon-outline-mix",fallback:1,label:"Outline lighting mix"},
    {field:"uvAnimationScrollXSpeedFactor",attribute:"mtoon-uv-scroll-x",fallback:0,label:"UV scroll X speed"},
    {field:"uvAnimationScrollYSpeedFactor",attribute:"mtoon-uv-scroll-y",fallback:0,label:"UV scroll Y speed"},
    {field:"uvAnimationRotationSpeedFactor",attribute:"mtoon-uv-rotation",fallback:0,label:"UV rotation speed"}]

pub let mtoon_texture_fields = ["shadeMultiplyTexture","shadingShiftTexture","matcapTexture","rimMultiplyTexture",
    "outlineWidthMultiplyTexture","uvAnimationMaskTexture"]
pub let mtoon_color_fields = [for (spec in expression.mtoon_color_specs) spec.field]

pub fn mtoon_factors_valid(toon) bool^ {
    let keys = [for (key, value in toon) string(key)^]
    let units = ["shadingToonyFactor","giEqualizationFactor","rimLightingMixFactor","outlineLightingMixFactor"]
    let positive = ["parametricRimFresnelPowerFactor","outlineWidthFactor"]
    let bad_colors = [for (field in mtoon_color_fields where contains(keys,field)^ and
        (not transform.vector(toon[field],3)^ or any([for (value in toon[field]) value < 0 or value > 1]))) field]
    let bad_numbers = [for (spec in mtoon_numeric_fields, let field = spec.field where contains(keys,field)^ and
        (not transform.numeric(toon[field])^ or (contains(units,field)^ and (toon[field] < 0 or toon[field] > 1)) or
            (contains(positive,field)^ and toon[field] < 0))) field];
    len(bad_colors)==0 and len(bad_numbers)==0 and
        (not contains(keys,"outlineWidthMode")^ or contains(["none","worldCoordinates","screenCoordinates"],toon.outlineWidthMode)^) and
        (not contains(keys,"transparentWithZWrite")^ or toon.transparentWithZWrite is bool) and
        (not contains(keys,"renderQueueOffsetNumber")^ or (toon.renderQueueOffsetNumber is int and
            toon.renderQueueOffsetNumber >= -9 and toon.renderQueueOffsetNumber <= 9)) and
        (not contains(keys,"extensions")^ or toon.extensions is map)
}

// MToon queues have different ranges for opaque and depth-writing blend modes.
pub fn mtoon_queue_valid(material, toon) bool^ {
    let mode = if (material.alphaMode == null) "OPAQUE" else material.alphaMode
    let depth = if (toon.transparentWithZWrite == null) false else toon.transparentWithZWrite
    let queue = if (toon.renderQueueOffsetNumber == null) 0 else toon.renderQueueOffsetNumber;
    contains(["OPAQUE","MASK","BLEND"],mode)^ and depth is bool and queue is int and
        (if (mode != "BLEND") queue == 0 else if (depth) queue >= 0 and queue <= 9 else queue >= -9 and queue <= 0)
}

pub fn mtoon_texture_valid(info, field, textures) bool^ {
    if (not (info is map and textures is array) or not index_valid(info.index,len(textures)^)^ or
        not (textures[info.index] is map)) false else {
        let keys = [for (key, value in info) string(key)^]
        let coord = not contains(keys,"texCoord")^ or (info.texCoord is int and info.texCoord >= 0)
        let scale = field != "shadingShiftTexture" or not contains(keys,"scale")^ or transform.numeric(info.scale)^
        let ext = if (not contains(keys,"extensions")^) {} else info.extensions
        if (not (ext is map)) false else {
            let ext_keys = [for (key, value in ext) string(key)^]
            let present = contains(ext_keys,"KHR_texture_transform")^
            let mapping = ext.KHR_texture_transform
            coord and scale and (not present or transform.texture_transform_valid(mapping)^)
        }
    }
}

// Check known MToon source references without discarding optional extension data.
pub fn mtoon(document: element) bool^ {
    let json = document.json
    let materials = if (json.materials == null) [] else json.materials
    let textures = if (json.textures == null) [] else json.textures
    let arrays = if (not (materials is array and textures is array) or any([for (material in materials) not (material is map)]))
        raise error("vrm references: invalid material or texture array")
    let extensions = [for (material in materials where material.extensions != null) material.extensions]
    let checked_extensions = if (any([for (value in extensions) not (value is map)]))
        raise error("vrm references: invalid material extensions")
    let toons = [for (value in extensions, let keys = [for (key, item in value) string(key)^]
        where contains(keys,"VRMC_materials_mtoon")^) value.VRMC_materials_mtoon]
    let checked_toon = if (any([for (toon in toons) not (toon is map and toon.specVersion is string)]))
        raise error("vrm references: invalid MToon extension")
    let bad_factors = [for (material in materials, let toon = material.extensions.VRMC_materials_mtoon
        where toon is map and toon.specVersion == "1.0" and
            (not mtoon_factors_valid(toon)^ or not mtoon_queue_valid(material,toon)^)) toon]
    let checked_factors = if (len(bad_factors) > 0) raise error("vrm references: invalid MToon factor")
    let refs = [for (toon in toons where toon.specVersion == "1.0") for (field in mtoon_texture_fields,
        let keys = [for (key, value in toon) string(key)^] where contains(keys,field)^)
        {field:field,info:toon[field]}]
    let invalid = [for (entry in refs where not mtoon_texture_valid(entry.info,entry.field,textures)^) entry.field]
    let checked_refs = if (len(invalid) > 0) raise error("vrm references: invalid MToon texture reference");
    true
}

pub fn springs(document: element) bool^ {
    let json = document.json, extensions = json.extensions
    let keys = [for (key,value in extensions) string(key)^]
    let present = contains(keys,"VRMC_springBone")^
    let ext = extensions.VRMC_springBone;
    if (not present) true else if (not (ext is map and ext.specVersion is string))
        raise error("vrm references: invalid spring extension")
    else if (ext.specVersion != "1.0") true else {
        let checked = if (not (ext is map and json.nodes is array)) raise error("vrm references: invalid spring extension")
        let nodes = len(json.nodes)^
        let fields = [for (key,value in ext) string(key)^]
        let checked_arrays = if (any([for (key in ["colliders","colliderGroups","springs"] where contains(fields,key)^)
            not (ext[key] is array and len(ext[key])^ > 0)])) raise error("vrm references: invalid spring arrays")
        let colliders = optional_array(ext.colliders,"spring colliders")^
        let groups = optional_array(ext.colliderGroups,"spring collider groups")^
        let chains = optional_array(ext.springs,"springs")^
        let bad_colliders = [for (entry in colliders where not (entry is map and index_valid(entry.node,nodes)^)) entry]
        let checked_colliders = if (len(bad_colliders) > 0) raise error("vrm references: invalid collider node")
        let invalid_shapes = [for (entry in colliders where not spring.source_collider_shape_valid(entry.shape)^) entry]
        let checked_shapes = if (len(invalid_shapes) > 0) raise error("vrm references: invalid collider shape")
        let bad_groups = [for (group in groups where not (group is map and
            (not field_present(group,"name")^ or group.name is string) and group.colliders is array and
            len(group.colliders)^ > 0 and all([for (index in group.colliders) index_valid(index,len(colliders)^)^]))) group]
        let checked_groups = if (len(bad_groups) > 0) raise error("vrm references: invalid collider group index")
        let bad_chains = [for (chain in chains where not (chain is map and chain.joints is array and len(chain.joints)^ > 0 and
            (not field_present(chain,"name")^ or chain.name is string) and
            all([for (joint in chain.joints) joint is map and index_valid(joint.node,nodes)^]) and
            (not field_present(chain,"center")^ or index_valid(chain.center,nodes)^) and
            (not field_present(chain,"colliderGroups")^ or (chain.colliderGroups is array and len(chain.colliderGroups)^ > 0 and
                all([for (index in chain.colliderGroups) index_valid(index,len(groups)^)^]))))) chain]
        let checked_chains = if (len(bad_chains) > 0) raise error("vrm references: invalid spring joint, center or collider group index")
        let invalid_settings = [for (chain in chains) for (joint in chain.joints where not spring.source_joint_valid(joint)^) joint]
        let checked_settings = if (len(invalid_settings) > 0) raise error("vrm references: invalid spring joint parameters")
        let parents = if (len(chains) > 0) graph.parents(json.nodes)^ else {}
        let invalid_ancestry = [for (chain in chains) for (index,joint in chain.joints where index > 0 and
            (joint.node == chain.joints[index-1].node or
                not graph.descends_from(joint.node,chain.joints[index-1].node,parents,nodes)^)) joint.node]
        let checked_ancestry = if (len(invalid_ancestry) > 0) raise error("vrm references: invalid spring joint ancestry")
        let invalid_center = [for (index,chain in chains where chain.center != null and
            (not graph.descends_from(chain.joints[0].node,chain.center,parents,nodes)^ or
                any([for (other_index,other in chains where index != other_index) for (joint in other.joints)
                    graph.descends_from(chain.center,joint.node,parents,nodes)^]))) index]
        let checked_center = if (len(invalid_center) > 0) raise error("vrm references: invalid spring center ancestry");
        true
    }
}
pub fn constraints(document: element) bool^ {
    let nodes = document.json.nodes
    let checked = if (not (nodes is array)) raise error("vrm references: glTF nodes are required")
    let found = [for (index,node in nodes,
        let keys = if (node.extensions is map) [for (key,value in node.extensions) string(key)^] else []
        where contains(keys,"VRMC_node_constraint")^)
        {node:index,extension:node.extensions.VRMC_node_constraint}]
    let invalid_extension = if (any([for (entry in found) not (entry.extension is map and entry.extension.specVersion is string)]))
        raise error("vrm references: invalid node constraint extension")
    let known = [for (entry in found where entry.extension.specVersion == "1.0") entry]
    let invalid = [for (entry in known, let constraints = entry.extension.constraint,
        let keys = if (constraints is map) [for (key,value in constraints) string(key)^] else [],
        let kinds = [for (kind in ["roll","aim","rotation"] where contains(keys,kind)^) kind]
        where not (constraints is map and len(kinds) == 1 and constraints[kinds[0]] is map and
            index_valid(constraints[kinds[0]].source,len(nodes)^)^ and constraints[kinds[0]].source != entry.node)) entry.node]
    let checked_entries = if (len(invalid) > 0) raise error("vrm references: invalid node constraint source")
    let invalid_parameters = [for (entry in known, let settings = entry.extension.constraint,
        let keys = [for (key,value in settings) string(key)^],
        let kinds = [for (kind in ["roll","aim","rotation"] where contains(keys,kind)^) kind]
        where not constraint.source_parameters_valid(kinds[0],settings[kinds[0]])^) entry.node]
    let checked_parameters = if (len(invalid_parameters) > 0) raise error("vrm references: invalid node constraint parameters");
    true
}
