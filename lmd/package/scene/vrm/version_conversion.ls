// D9.3.4: bounded version conversion preserves glTF identities and reports metadata loss.
import glb: lambda.scene.glb
import graph: lambda.scene.gltf_graph
import humanoid: .humanoid_document
import legacy: .v0
import legacy_expression: .v0_expression
import expression: .expression
import references: .source_references
import first_person: .first_person
import transform: lambda.scene.transform
import legacy_material: .v0_material
import legacy_spring: .v0_spring
import spring_document: .spring_document

let look_fields = [{legacy:"lookAtHorizontalInner",current:"rangeMapHorizontalInner"},
    {legacy:"lookAtHorizontalOuter",current:"rangeMapHorizontalOuter"},
    {legacy:"lookAtVerticalUp",current:"rangeMapVerticalUp"},
    {legacy:"lookAtVerticalDown",current:"rangeMapVerticalDown"}]

// Unknown extras or extensions may address the graph whose scene roots change.
fn unsafe(value, path, depth=0, allow_texture_transform=false) array^ {
    if (depth > 48) raise error("vrm conversion: nesting limit exceeded")
    else if (value is array) [for (i,item in value) *unsafe(item,path ++ "[" ++ string(i)^ ++ "]",depth+1,allow_texture_transform)^]
    else if (value is map) [for (key,item in value, let name = string(key)^, let next = path ++ "." ++ name)
        *(if (name == "extras" and item != null) [next]
          else if (name == "extensions") {
              if (not (item is map)) [next] else [for (extension,payload in item,
                  let label = string(extension)^,
                  let transform = if (allow_texture_transform and label == "KHR_texture_transform")
                      (legacy_material.texture_transform(payload) ^ {null}) else null
                  where not ((allow_texture_transform and label == "KHR_materials_unlit" and payload is map and len(payload)^ == 0) or
                      (label == "KHR_texture_transform" and transform != null))) next ++ "." ++ label]
          } else unsafe(item,next,depth+1,allow_texture_transform)^)]
    else []
}

fn permitted_names(value, allowed, path) array^ =>
    if (not (value is map)) [path] else [for (key,item in value, let name = string(key)^
        where not contains(allowed,name)^) path ++ "." ++ name]

// Keep individual source paths visible when a version change replaces a record.
fn loss_paths(value, path, depth=0) array^ {
    if (depth > 48) raise error("vrm conversion: nesting limit exceeded")
    else if (value is map and len(value) > 0) [for (key,item in value)
        *loss_paths(item,path ++ "." ++ string(key)^,depth+1)^]
    else if (value is array and len(value) > 0) [for (i,item in value)
        *loss_paths(item,path ++ "[" ++ string(i)^ ++ "]",depth+1)^]
    else [path]
}
fn uses_extension(value, label, depth=0) bool^ {
    if (depth > 48) raise error("vrm conversion: nesting limit exceeded")
    else if (value is array) any([for (item in value) uses_extension(item,label,depth+1)^])
    else if (value is map) any([for (key,item in value)
        (string(key)^ == "extensions" and item is map and references.field_present(item,label)^) or
            uses_extension(item,label,depth+1)^])
    else false
}

// Legacy morph bindings address a mesh; the shared adapter expands all source nodes.
fn legacy_morph_expressions(document: element) map^ {
    let json = document.json, master = json.extensions.VRM.blendShapeMaster;
    if (master == null) {expressions:null,losses:[]} else {
        let unsupported_master = permitted_names(master,["blendShapeGroups"],"VRM.blendShapeMaster")^
        let groups = if (master.blendShapeGroups == null) [] else master.blendShapeGroups
        let checked_groups = if (not (groups is array)) raise error("vrm conversion: invalid blend shape groups")
        let unsupported = [*unsupported_master,*[for (i,group in groups)
            *permitted_names(group,["name","presetName","isBinary","binds","materialValues"],
                "VRM.blendShapeMaster.blendShapeGroups[" ++ string(i)^ ++ "]")^],
            *[for (i,group in groups) for (j,bind in (if (group.binds == null) [] else group.binds))
                *permitted_names(bind,["mesh","index","weight"],"VRM.blendShapeMaster.blendShapeGroups[" ++
                    string(i)^ ++ "].binds[" ++ string(j)^ ++ "]")^],
            *[for (i,group in groups) for (j,bind in (if (group.materialValues == null) [] else group.materialValues))
                *permitted_names(bind,["materialName","propertyName","targetValue"],"VRM.blendShapeMaster.blendShapeGroups[" ++
                    string(i)^ ++ "].materialValues[" ++ string(j)^ ++ "]")^]]
        let checked_unsupported = if (len(unsupported) > 0)
            raise error("vrm conversion: unsupported fields: " ++ join(unsupported,", ")^)
        let nodes = json.nodes, meshes = if (json.meshes == null) [] else json.meshes
        let materials = if (json.materials == null) [] else json.materials
        let converted = [for (i,group in groups,
            let item = legacy_expression.convert_group(group,nodes,meshes,materials)^,
            let preset = if (group.presetName is string) legacy_expression.presets[group.presetName] else null,
            let bindings = item.value.morphTargetBinds, let colors = item.value.materialColorBinds,
            let textures = item.value.textureTransformBinds,
            let value = {*:(if (len(bindings) == 0) {} else {morphTargetBinds:bindings}),
                *:(if (len(colors) == 0) {} else {materialColorBinds:colors}),
                *:(if (len(textures) == 0) {} else {textureTransformBinds:textures}),
                *:(if (group.isBinary == null) {} else {isBinary:group.isBinary})})
            {name:item.name,preset:preset != null,value:value,index:i}]
        let labels = [for (item in converted) item.name]
        let checked_names = if (len(unique(labels)) != len(labels) or
            any([for (item in converted where not item.preset) contains(expression.preset_names,item.name)^]))
            raise error("vrm conversion: duplicate or reserved custom expression name")
        let presets = map([for (item in converted where item.preset) (item.name,item.value)])
        let custom = map([for (item in converted where not item.preset) (item.name,item.value)])
        let expressions = {*:(if (len(presets) == 0) {} else {preset:presets}),
            *:(if (len(custom) == 0) {} else {custom:custom})}
        let losses = [*[for (item in converted where item.preset)
            "VRM.blendShapeMaster.blendShapeGroups[" ++ string(item.index)^ ++ "].name"],
            *[for (i,group in groups where group.materialValues is array and len(group.materialValues)^ == 0)
                "VRM.blendShapeMaster.blendShapeGroups[" ++ string(i)^ ++ "].materialValues"],
            *[for (i,group in groups where group.materialValues is array and len(group.materialValues)^ > 0)
                "VRM.blendShapeMaster.blendShapeGroups[" ++ string(i)^ ++ "].materialValues: name bindings converted to indices"],
            *[for (i,group in groups where group.binds is array and len(group.binds)^ == 0)
                "VRM.blendShapeMaster.blendShapeGroups[" ++ string(i)^ ++ "].binds"],
            *[for (i,group in groups where group.presetName == null)
                "VRM.blendShapeMaster.blendShapeGroups[" ++ string(i)^ ++ "].presetName"],
            *[for (i,group in groups) for (j,bind in (if (group.binds == null) [] else group.binds)
                where bind.weight == null)
                "VRM.blendShapeMaster.blendShapeGroups[" ++ string(i)^ ++ "].binds[" ++ string(j)^ ++ "].weight"],
            *[for (key,value in master where string(key)^ == "blendShapeGroups" and len(groups)^ == 0)
                "VRM.blendShapeMaster.blendShapeGroups"]];
        {expressions:expressions,losses:losses}
    }
}

// Both legacy morph and visibility records address every node using a mesh.
fn matching_mesh_instances(entries, nodes, label) array^ {
    let keys = unique([for (entry in entries) entry.key])
    let groups = [for (key in keys, let matches = [for (entry in entries where entry.key == key) entry],
        let first = matches[0], let all_nodes = [for (i,node in nodes where node.mesh == first.mesh) i])
        {first:first,matches:matches,nodes:all_nodes}]
    let invalid = [for (group in groups where len(group.matches)^ != len(group.nodes)^ or
        len(unique([for (entry in group.matches) entry.node])) != len(group.nodes)^ or
        any([for (entry in group.matches) entry.value != group.first.value])) group.first.key]
    let checked_shared = if (len(invalid) > 0)
        raise error("vrm conversion: mesh instances have unequal or incomplete " ++ label);
    groups
}
fn legacy_mesh_binds(spec, json, path) array^ {
    let binds = if (spec.morphTargetBinds == null) [] else spec.morphTargetBinds
    let checked = if (not (binds is array)) raise error("vrm conversion: invalid " ++ path ++ ".morphTargetBinds")
    let unsupported = [for (i,bind in binds) *permitted_names(bind,["node","index","weight"],
        path ++ ".morphTargetBinds[" ++ string(i)^ ++ "]")^]
    let checked_fields = if (len(unsupported) > 0) raise error("vrm conversion: unsupported fields: " ++ join(unsupported,", ")^)
    let entries = [for (bind in binds, let mesh = json.nodes[bind.node].mesh)
        {node:bind.node,mesh:mesh,index:bind.index,value:bind.weight,
            key:string(mesh)^ ++ ":" ++ string(bind.index)^}]
    let groups = matching_mesh_instances(entries,json.nodes,"morph bindings at " ++ path)^;
    [for (group in groups) {mesh:group.first.mesh,index:group.first.index,weight:group.first.value*100}]
}

// 0.x material expressions use names; every material sharing a name must agree.
fn legacy_material_binds(spec, json, path) array^ {
    let colors = if (spec.materialColorBinds == null) [] else spec.materialColorBinds
    let textures = if (spec.textureTransformBinds == null) [] else spec.textureTransformBinds
    let checked = if (not (colors is array and textures is array))
        raise error("vrm conversion: invalid material expression bindings")
    let unsupported = [*[for (i,bind in colors) *permitted_names(bind,["material","type","targetValue"],
        path ++ ".materialColorBinds[" ++ string(i)^ ++ "]")^],
        *[for (i,bind in textures) *permitted_names(bind,["material","scale","offset"],
        path ++ ".textureTransformBinds[" ++ string(i)^ ++ "]")^]]
    let checked_fields = if (len(unsupported) > 0) raise error("vrm conversion: unsupported fields: " ++ join(unsupported,", ")^)
    let null_texture_fields = [for (bind in textures) for (key in ["scale","offset"]
        where references.field_present(bind,key)^ and bind[key] == null) key]
    let checked_texture_fields = if (len(null_texture_fields) > 0)
        raise error("vrm conversion: invalid texture transform binding")
    let materials = if (json.materials is array) json.materials else []
    let invalid_names = [for (bind in [*colors,*textures],let material = materials[bind.material]
        where not (material is map and material.name is string and len(material.name)^ > 0)) bind.material]
    let checked_materials = if (len(invalid_names) > 0) raise error("vrm conversion: material binding needs a material name")
    let color_data = [for (bind in colors, let material = materials[bind.material],
        let property = legacy_expression.legacy_color_property(bind.type)^)
        {node:bind.material,mesh:material.name,key:material.name ++ ":" ++ bind.type,
            value:bind.targetValue,property:property}]
    let texture_data = [for (bind in textures, let material = materials[bind.material],
        let scale = if (bind.scale == null) [1,1] else bind.scale,
        let offset = if (bind.offset == null) [0,0] else bind.offset)
        {node:bind.material,mesh:material.name,key:material.name,value:[*scale,*offset],property:"_MainTex_ST"}]
    let invalid = [for (entry in color_data where entry.property == null) entry.node]
    let checked_names = if (len(invalid) > 0) raise error("vrm conversion: material binding needs a supported property")
    let pseudo_nodes = [for (material in materials) {mesh:material.name}]
    let color_groups = matching_mesh_instances(color_data,pseudo_nodes,"material color bindings at " ++ path)^
    let texture_groups = matching_mesh_instances(texture_data,pseudo_nodes,"material texture bindings at " ++ path)^;
    [*[for (group in color_groups) {materialName:group.first.mesh,propertyName:group.first.property,
        targetValue:group.first.value}],
     *[for (group in texture_groups,let value=group.first.value)
        {materialName:group.first.mesh,propertyName:group.first.property,
         targetValue:[value[0],value[1],value[2],1-value[3]-value[1]]}]]
}

fn current_morph_expressions(document: element) map^ {
    let json = document.json, source = json.extensions.VRMC_vrm
    let present = references.field_present(source,"expressions")^
    let data = source.expressions;
    if (not present) {groups:null,losses:[]} else if (not (data is map))
        raise error("vrm conversion: invalid VRMC_vrm.expressions") else {
        let unsupported_root = permitted_names(data,["preset","custom"],"VRMC_vrm.expressions")^
        let invalid_maps = if ((references.field_present(data,"preset")^ and not (data.preset is map)) or
            (references.field_present(data,"custom")^ and not (data.custom is map)))
            raise error("vrm conversion: invalid expression maps")
        let preset = if (data.preset == null) {} else data.preset
        let custom = if (data.custom == null) {} else data.custom
        let entries = [*[for (key,spec in preset) {name:string(key)^,spec:spec,preset:true}],
            *[for (key,spec in custom) {name:string(key)^,spec:spec,preset:false}]]
        let invalid_names = [for (entry in entries where
            (entry.preset and legacy_expression.legacy_preset(entry.name)^ == null) or
            (not entry.preset and (len(entry.name)^ == 0 or contains(expression.preset_names,entry.name)^))) entry.name]
        let names = [for (entry in entries) entry.name]
        let checked_names = if (len(invalid_names) > 0 or len(unique(names)) != len(names))
            raise error("vrm conversion: unsupported or duplicate expression names: " ++ join(invalid_names,", ")^)
        let unsupported = [*unsupported_root,*[for (entry in entries,
            let path = "VRMC_vrm.expressions." ++ (if (entry.preset) "preset." else "custom.") ++ entry.name)
            *permitted_names(entry.spec,["morphTargetBinds","materialColorBinds","textureTransformBinds",
                "isBinary","overrideBlink","overrideLookAt","overrideMouth"],path)^],
            *[for (entry in entries) for (field in ["overrideBlink","overrideLookAt","overrideMouth"]
                where references.field_present(entry.spec,field)^ and entry.spec[field] != "none")
                "VRMC_vrm.expressions." ++ (if (entry.preset) "preset." else "custom.") ++ entry.name ++ "." ++ field]]
        let checked_unsupported = if (len(unsupported) > 0)
            raise error("vrm conversion: unsupported fields: " ++ join(unsupported,", ")^)
        let groups = [for (entry in entries,
            let path = "VRMC_vrm.expressions." ++ (if (entry.preset) "preset." else "custom.") ++ entry.name,
            let binds = legacy_mesh_binds(entry.spec,json,path)^,
            let material_binds = legacy_material_binds(entry.spec,json,path)^,
            let binary_field = if (references.field_present(entry.spec,"isBinary")^) {isBinary:entry.spec.isBinary} else {})
            {name:entry.name,presetName:if (entry.preset) legacy_expression.legacy_preset(entry.name)^ else "unknown",
                *:binary_field,*:(if (len(binds) == 0) {} else {binds:binds}),
                *:(if (len(material_binds) == 0) {} else {materialValues:material_binds})}]
        let losses = [*[for (entry in entries where entry.preset)
            "VRMC_vrm.expressions.preset." ++ entry.name ++ ": legacy group name is synthesized"],
            *[for (entry in entries) for (field in ["overrideBlink","overrideLookAt","overrideMouth"]
                where references.field_present(entry.spec,field)^)
                "VRMC_vrm.expressions." ++ (if (entry.preset) "preset." else "custom.") ++ entry.name ++ "." ++ field],
            *[for (entry in entries where entry.spec.morphTargetBinds != null)
                "VRMC_vrm.expressions." ++ (if (entry.preset) "preset." else "custom.") ++ entry.name ++ ".morphTargetBinds"],
            *[for (entry in entries) for (field in ["materialColorBinds","textureTransformBinds"]
                where references.field_present(entry.spec,field)^)
                "VRMC_vrm.expressions." ++ (if (entry.preset) "preset." else "custom.") ++ entry.name ++ "." ++ field],
            *[for (key,value in data where (string(key)^ == "preset" or string(key)^ == "custom") and len(value)^ == 0)
                "VRMC_vrm.expressions." ++ string(key)^]];
        {groups:groups,losses:losses}
    }
}

// Mesh-scoped 0.x visibility expands to nodes; the reverse requires equal instance flags.
fn convert_first_person(document: element, target: string, roles: map) map^ {
    let json = document.json, avatar = if (target == "1.0") json.extensions.VRM else json.extensions.VRMC_vrm
    let present = references.field_present(avatar,"firstPerson")^
    let source = avatar.firstPerson;
    if (not present) {first:null,losses:[]} else if (not (source is map))
        raise error("vrm conversion: invalid firstPerson") else {
        let path = if (target == "1.0") "VRM.firstPerson" else "VRMC_vrm.firstPerson"
        let allowed = if (target == "1.0") ["firstPersonBone","meshAnnotations","firstPersonBoneOffset","lookAtTypeName",
            *[for (field in look_fields) field.legacy]] else ["meshAnnotations"]
        let unsupported = permitted_names(source,allowed,path)^
        let checked_fields = if (len(unsupported) > 0) raise error("vrm conversion: unsupported fields: " ++ join(unsupported,", ")^)
        let present_annotations = references.field_present(source,"meshAnnotations")^
        let annotations = if (not present_annotations) [] else source.meshAnnotations
        let checked_array = if (not (annotations is array) or (target == "0.0" and present_annotations and len(annotations)^ == 0))
            raise error("vrm conversion: invalid first-person annotations")
        let allowed_annotation = if (target == "1.0") ["mesh","firstPersonFlag"] else ["node","type"]
        let unknown = [for (i,entry in annotations) *permitted_names(entry,allowed_annotation,
            path ++ ".meshAnnotations[" ++ string(i)^ ++ "]")^]
        let checked_unknown = if (len(unknown) > 0) raise error("vrm conversion: unsupported fields: " ++ join(unknown,", ")^)
        let bone_present = target == "1.0" and references.field_present(source,"firstPersonBone")^
        let checked_bone = if (bone_present and not (source.firstPersonBone is int and
            (source.firstPersonBone == -1 or source.firstPersonBone == roles.head)))
            raise error("vrm conversion: legacy first-person bone must be the humanoid head")
        let nodes = json.nodes, meshes = if (json.meshes == null) [] else json.meshes
        let mapped = if (target == "1.0") legacy.annotation_map(source,meshes)^
            else first_person.annotation_map(source,nodes,true)^
        let converted = if (target == "1.0") {
            let missing = [for (entry in annotations where not any([for (node in nodes) node.mesh == entry.mesh])) entry.mesh]
            let checked_matches = if (len(missing) > 0) raise error("vrm conversion: first-person mesh has no node");
            [for (entry in annotations, index,node in nodes where node.mesh == entry.mesh)
                {node:index,type:mapped[string(entry.mesh)^]}]
        } else {
            let entries = [for (entry in annotations, let mesh = nodes[entry.node].mesh)
                {node:entry.node,mesh:mesh,value:entry.type,key:string(mesh)^}]
            let groups = matching_mesh_instances(entries,nodes,"first-person annotations")^
            let flags = map([for (key,value in legacy.first_person_flags) (value,string(key)^)]);
            [for (group in groups) {mesh:group.first.mesh,firstPersonFlag:flags[group.first.value]}]
        }
        let result = {*:(if (len(converted) == 0) {} else {meshAnnotations:converted})}
        let losses = [*[for (key,value in source where string(key)^ == "firstPersonBone") path ++ ".firstPersonBone"],
            *[for (key,value in source where string(key)^ == "meshAnnotations") path ++ ".meshAnnotations"]];
        {first:result,losses:losses}
    }
}

// Only a linear legacy curve has a direct 1.0 range-map representation.
fn convert_look_range(value, target, path) map^ {
    let allowed = if (target == "1.0") ["xRange","yRange","curve"] else ["inputMaxValue","outputScale"]
    let unsupported = permitted_names(value,allowed,path)^
    let fields = if (value is map) [for (key,item in value) string(key)^] else []
    let input_key = if (target == "1.0") "xRange" else "inputMaxValue"
    let output_key = if (target == "1.0") "yRange" else "outputScale"
    let input = value[input_key], output = value[output_key]
    let invalid = if (len(unsupported) > 0 or
        (contains(fields,input_key)^ and not (transform.numeric(input)^ and input >= 0 and input <= 180)) or
        (contains(fields,output_key)^ and not transform.numeric(output)^) or
        (target == "1.0" and contains(fields,"curve")^ and value.curve != [0,0,0,1,1,1,1,0]))
        raise error("vrm conversion: unsupported look-at range " ++ path)
    let result = if (target == "1.0") {*:(if (contains(fields,input_key)^) {inputMaxValue:input} else {}),
        *:(if (contains(fields,output_key)^) {outputScale:output} else {})}
        else {*:(if (contains(fields,input_key)^) {xRange:input} else {}),
        *:(if (contains(fields,output_key)^) {yRange:output} else {})};
    {range:result,losses:if (target == "1.0" and contains(fields,"curve")^) [path ++ ".curve"] else []}
}

// VRM 0 stores gaze under firstPerson and uses a reversed Z offset.
fn convert_look_at(document: element, target: string, first) map^ {
    let avatar = if (target == "1.0") document.json.extensions.VRM else document.json.extensions.VRMC_vrm
    let present = if (target == "1.0") references.field_present(avatar,"firstPerson")^
        else references.field_present(avatar,"lookAt")^
    let source = if (target == "1.0") avatar.firstPerson else avatar.lookAt;
    if (not present) {look:null,first:null,losses:if (target == "0.0" and first != null)
        ["VRM.firstPerson.lookAtTypeName: legacy viewers infer bone look-at"] else []}
    else if (not (source is map)) raise error("vrm conversion: invalid look-at source") else {
        let path = if (target == "1.0") "VRM.firstPerson" else "VRMC_vrm.lookAt"
        let allowed = if (target == "1.0") ["firstPersonBone","meshAnnotations","firstPersonBoneOffset","lookAtTypeName",
            *[for (field in look_fields) field.legacy]] else ["type","offsetFromHeadBone",*[for (field in look_fields) field.current]]
        let unsupported = permitted_names(source,allowed,path)^
        let checked_fields = if (len(unsupported) > 0) raise error("vrm conversion: unsupported fields: " ++ join(unsupported,", ")^)
        let type_key = if (target == "1.0") "lookAtTypeName" else "type"
        let has_type = references.field_present(source,type_key)^
        let source_type = if (not has_type) (if (target == "1.0") "Bone" else "bone") else source[type_key]
        let checked_type = if (not contains((if (target == "1.0") ["Bone","BlendShape"] else ["bone","expression"]),source_type)^)
            raise error("vrm conversion: invalid look-at type")
        let kind = if (target == "1.0") (if (source_type == "Bone") "bone" else "expression")
            else if (source_type == "bone") "Bone" else "BlendShape"
        let present_ranges = [for (field in look_fields,
            let key = if (target == "1.0") field.legacy else field.current where references.field_present(source,key)^)
            {source:key,target:if (target == "1.0") field.current else field.legacy}]
        let converted_ranges = [for (field in present_ranges,
            let converted = convert_look_range(source[field.source],target,path ++ "." ++ field.source)^)
            {key:field.target,value:converted.range,losses:converted.losses}]
        let offset_key = if (target == "1.0") "firstPersonBoneOffset" else "offsetFromHeadBone"
        let has_offset = references.field_present(source,offset_key)^
        let offset = if (not has_offset) null else if (target == "1.0") {
            let value = source[offset_key]
            let extra = permitted_names(value,["x","y","z"],path ++ "." ++ offset_key)^
            let keys = if (value is map) [for (key,item in value) string(key)^] else []
            let checked = if (len(extra) > 0 or any([for (key in keys) not transform.numeric(value[key])^]))
                raise error("vrm conversion: invalid legacy look-at offset");
            [if (value.x == null) 0 else value.x,if (value.y == null) 0.06 else value.y,
                if (value.z == null) 0 else 0-value.z]
        } else {
            let value = source[offset_key]
            let checked = if (not transform.vector(value,3)^) raise error("vrm conversion: invalid look-at offset");
            {x:value[0],y:value[1],z:0-value[2]}
        }
        let ranges = map([for (entry in converted_ranges) (entry.key,entry.value)])
        let result = if (target == "1.0") {type:kind,*:ranges,*:(if (has_offset) {offsetFromHeadBone:offset} else {})}
            else {lookAtTypeName:kind,*:ranges,*:(if (has_offset) {firstPersonBoneOffset:offset} else {})}
        let losses = [*[for (key,value in source where string(key)^ == type_key or string(key)^ == offset_key or
            any([for (field in look_fields) string(key)^ == (if (target == "1.0") field.legacy else field.current)]))
                path ++ "." ++ string(key)^],
            *[for (entry in converted_ranges) *entry.losses],
            *(if (target == "0.0" and first == null) ["VRM.firstPerson: created for converted look-at"] else []),
            *(if (not has_type) [path ++ "." ++ type_key ++ ": inferred bone default"] else [])];
        if (target == "1.0") {look:result,first:null,losses:losses} else {look:null,first:result,losses:losses}
    }
}

fn used_extensions(value, old, next, label, remove_mtoon=false, remove_spring=false) array^ {
    let entries = if (value == null) [] else value
    let invalid = if (not (entries is array) or any([for (item in entries)
        not (item is string and (contains([old,"KHR_materials_unlit","KHR_texture_transform"],item)^ or
            (remove_mtoon and item == "VRMC_materials_mtoon") or
            (remove_spring and item == "VRMC_springBone")))]) or
        len(unique(entries)) != len(entries) or (label == "extensionsUsed" and not contains(entries,old)^))
        raise error("vrm conversion: unsupported " ++ label)
    let mapped = [for (item in entries where not (remove_mtoon and item == "VRMC_materials_mtoon") and
        not (remove_spring and item == "VRMC_springBone")) if (item == old) next else item];
    if (label == "extensionsUsed" and not contains(mapped,next)^) [*mapped,next] else mapped
}

// Refuse source spring fields that the legacy representation cannot retain.
fn current_spring_conversion(document: element) map^ {
    let source = document.json.extensions.VRMC_springBone;
    if (source == null) {secondary:null,losses:[],changed:false} else {
        let springs = if (source.springs == null) [] else source.springs
        let groups = if (source.colliderGroups == null) [] else source.colliderGroups
        let colliders = if (source.colliders == null) [] else source.colliders
        let arrays = if (not (springs is array and groups is array and colliders is array))
            raise error("vrm conversion: invalid spring arrays")
        let unsupported = [*permitted_names(source,["specVersion","springs","colliders","colliderGroups"],"VRMC_springBone")^,
            *[for (i,chain in springs) *permitted_names(chain,["name","joints","center","colliderGroups"],
                "VRMC_springBone.springs[" ++ string(i)^ ++ "]")^],
            *[for (i,chain in springs) for (j,joint in (if (chain.joints == null) [] else chain.joints))
                *permitted_names(joint,["node","hitRadius","stiffness","gravityPower","gravityDir","dragForce"],
                    "VRMC_springBone.springs[" ++ string(i)^ ++ "].joints[" ++ string(j)^ ++ "]")^],
            *[for (i,group in groups) *permitted_names(group,["name","colliders"],
                "VRMC_springBone.colliderGroups[" ++ string(i)^ ++ "]")^],
            *[for (i,collider in colliders) *[*permitted_names(collider,["node","shape"],
                    "VRMC_springBone.colliders[" ++ string(i)^ ++ "]")^,
                *permitted_names(collider.shape,["sphere"],"VRMC_springBone.colliders[" ++ string(i)^ ++ "].shape")^,
                *permitted_names(collider.shape.sphere,["offset","radius"],
                    "VRMC_springBone.colliders[" ++ string(i)^ ++ "].shape.sphere")^]]]
        let checked = if (len(unsupported) > 0) raise error("vrm conversion: unsupported fields: " ++ join(unsupported,", ")^)
        let opaque = unsafe(source,"VRMC_springBone")^
        let checked_opaque = if (len(opaque) > 0) raise error("vrm conversion: opaque data: " ++ join(opaque,", ")^)
        let secondary = legacy_spring.unproject(document)^;
        {secondary:secondary,changed:true,losses:[*loss_paths(source,"VRMC_springBone")^,
            "VRMC_springBone: legacy traversal additionally simulates terminal nodes"]}
    }
}

// Material indices remain stable; only the translated MToon extension is removed.
fn legacy_materials(json) map^ {
    let materials = if (json.materials == null) [] else json.materials
    let textures = if (json.textures == null) [] else json.textures
    let checked = if (not (materials is array and textures is array and all([for (material in materials) material is map])))
        raise error("vrm conversion: invalid materials")
    let entries = [for (material in materials)
        if (material.extensions is map and references.field_present(material.extensions,"VRMC_materials_mtoon")^)
            legacy_material.unproject(material,textures)^ else {shader:"VRM_USE_GLTFSHADER"}]
    let changed = any([for (entry in entries) entry.shader == "VRM/MToon"])
    let revised = [for (material in materials)
        if (material.extensions is map and references.field_present(material.extensions,"VRMC_materials_mtoon")^) {
            let remaining = map([for (key,value in material.extensions where string(key)^ != "VRMC_materials_mtoon") (key,value)])
            let base = map([for (key,value in material where string(key)^ != "extensions") (key,value)]);
            if (len(remaining) == 0) base else {*:base,extensions:remaining}
        } else material];
    {entries:entries,materials:revised,changed:changed}
}

// Expand legacy spring roots with the same adapter used by live playback.
fn legacy_spring_conversion(document: element) map^ {
    let source = document.json.extensions.VRM.secondaryAnimation;
    if (source == null) {document:document,extension:null,losses:[]} else {
        let groups = if (source.boneGroups == null) [] else source.boneGroups
        let colliders = if (source.colliderGroups == null) [] else source.colliderGroups
        let checked_arrays = if (not (groups is array and colliders is array)) raise error("vrm conversion: invalid legacy spring arrays")
        let unsupported = [*permitted_names(source,["boneGroups","colliderGroups"],"VRM.secondaryAnimation")^,
            *[for (i,group in groups) *permitted_names(group,["comment","stiffiness","gravityPower","gravityDir",
                "dragForce","center","hitRadius","bones","colliderGroups"],
                "VRM.secondaryAnimation.boneGroups[" ++ string(i)^ ++ "]")^],
            *[for (i,group in groups where group.gravityDir != null)
                *permitted_names(group.gravityDir,["x","y","z"],"VRM.secondaryAnimation.boneGroups[" ++ string(i)^ ++ "].gravityDir")^],
            *[for (i,group in colliders) *permitted_names(group,["node","colliders"],
                "VRM.secondaryAnimation.colliderGroups[" ++ string(i)^ ++ "]")^],
            *[for (i,group in colliders) for (j,collider in (if (group.colliders == null) [] else group.colliders))
                *[*permitted_names(collider,["offset","radius"],"VRM.secondaryAnimation.colliderGroups[" ++
                    string(i)^ ++ "].colliders[" ++ string(j)^ ++ "]")^,
                *(if (collider.offset == null) [] else permitted_names(collider.offset,["x","y","z"],
                    "VRM.secondaryAnimation.colliderGroups[" ++ string(i)^ ++ "].colliders[" ++ string(j)^ ++ "].offset")^)] ]]
        let checked = if (len(unsupported) > 0) raise error("vrm conversion: unsupported fields: " ++ join(unsupported,", ")^)
        // Both versions receive the same forward wrapper; gravity is already world-space.
        let projected = legacy_spring.project(document)^
        let profile = spring_document.profile(projected)^
        let nodes = document.json.nodes, result_nodes = projected.json.nodes
        let changed = [for (i,node in nodes where node != result_nodes[i])
            "glTF.nodes[" ++ string(i)^ ++ "].children: added legacy spring terminal"];
        {document:projected,extension:projected.json.extensions.VRMC_springBone,
            losses:[*loss_paths(source,"VRM.secondaryAnimation")^,*changed,
                *[for (i in len(nodes)^ to len(result_nodes)^-1) "glTF.nodes[" ++ string(i)^ ++ "]: added legacy spring terminal"],
                "VRM.secondaryAnimation: explicit terminal joints can change multi-joint simulation"]}
    }
}

// Conversion retains all glTF indices and places one Y-half-turn over its scene roots.
pub fn prepare(document: element, target: string, metadata: map) map^ {
    let checked_target = if (not contains(["0.0","1.0"],target)^)
        raise error("vrm conversion: expected target version 0.0 or 1.0")
    let json = document.json, extensions = json.extensions
    let source_name = if (target == "1.0") "VRM" else "VRMC_vrm"
    let target_name = if (target == "1.0") "VRMC_vrm" else "VRM"
    let source = extensions[source_name]
    let checked = if (name(document) != 'glb-document' or not (json is map and extensions is map and source is map) or
        extensions[target_name] != null) raise error("vrm conversion: expected an unambiguous source version")
    let unknown_root = [for (key,value in extensions where string(key)^ != source_name and not
        (target == "0.0" and string(key)^ == "VRMC_springBone")) string(key)^]
    let allowed_source = if (target == "1.0") ["specVersion","exporterVersion","meta","humanoid","firstPerson","blendShapeMaster","materialProperties","secondaryAnimation"]
        else ["specVersion","meta","humanoid","firstPerson","lookAt","expressions"]
    let unsupported = [*[for (key in unknown_root) "extensions." ++ key],
        *permitted_names(source,allowed_source,source_name)^,
        *permitted_names(source.humanoid,["humanBones"],source_name ++ ".humanoid")^,
        *[for (key,value in source where target == "1.0" and string(key)^ == "materialProperties" and
            not (value is array and all([for (entry in value) entry is map and
                contains(["VRM/MToon","VRM_USE_GLTFSHADER"],entry.shader)^]))) "VRM.materialProperties"]]
    let checked_unsupported = if (len(unsupported) > 0)
        raise error("vrm conversion: unsupported fields: " ++ join(unsupported,", ")^)
    let bones = source.humanoid.humanBones
    let input_roles = if (target == "1.0") legacy.humanoid_nodes(document)^
        else humanoid.nodes(bones,json.nodes)^
    let unknown_roles = if (target == "1.0") [] else [for (key,value in bones where
        not contains(humanoid.bone_roles,string(key)^)^) string(key)^]
    let records = if (target == "1.0") bones else [for (key,value in bones) value]
    let record_allowed = if (target == "1.0") ["bone","node"] else ["node"]
    let unknown_records = [for (i,record in records) *permitted_names(record,record_allowed,
        source_name ++ ".humanoid.humanBones[" ++ string(i)^ ++ "]")^]
    let checked_records = if (len(unknown_roles) > 0 or len(unknown_records) > 0)
        raise error("vrm conversion: unsupported bone fields: " ++ join([*unknown_roles,*unknown_records],", ")^)
    let mapped = map([for (role,index in input_roles, let label = string(role)^)
        (if (target == "1.0") legacy.role_to_v1(label)^ else legacy.role_to_v0(label)^,{node:index})])
    let target_bones = if (target == "1.0") mapped else [for (role,bone in mapped)
        {bone:string(role)^,node:bone.node}]
    let expressions = if (target == "1.0") legacy_morph_expressions(document)^
        else current_morph_expressions(document)^
    let first = convert_first_person(document,target,input_roles)^
    let look = convert_look_at(document,target,first.first)^
    let first_out = if (target == "0.0" and look.first != null)
        {*:(if (first.first == null) {} else first.first),*:look.first} else first.first
    let reverse_materials = if (target == "0.0") legacy_materials(json)^ else {entries:[],materials:[],changed:false}
    let reverse_spring = if (target == "0.0" and references.field_present(extensions,"VRMC_springBone")^)
        current_spring_conversion(document)^ else {secondary:null,losses:[],changed:false}
    let new_avatar = {specVersion:target,meta:metadata,humanoid:{humanBones:target_bones},
        *:(if (reverse_materials.changed) {materialProperties:reverse_materials.entries} else {}),
        *:(if (reverse_spring.changed) {secondaryAnimation:reverse_spring.secondary} else {}),
        *:(if (target == "1.0" and expressions.expressions != null) {expressions:expressions.expressions}
           else if (target == "0.0" and expressions.groups != null) {blendShapeMaster:{blendShapeGroups:expressions.groups}}
           else {}),*:(if (first_out == null) {} else {firstPerson:first_out}),
        *:(if (look.look == null) {} else {lookAt:look.look})}
    let base = {*:json,extensions:{},*:(if (reverse_materials.changed) {materials:reverse_materials.materials} else {})}
    let unsafe_paths = [*unsafe(base,"glTF",0,true)^,*unsafe(source,"avatar")^]
    let checked_opaque = if (len(unsafe_paths) > 0) raise error("vrm conversion: opaque data: " ++ join(unsafe_paths,", ")^)
    let material_projection = if (target == "1.0" and source.materialProperties is array and
        len(source.materialProperties)^ > 0) legacy_material.project(document)^ else {document:document,changed:false}
    let spring_projection = if (target == "1.0") legacy_spring_conversion(document)^
        else {document:document,extension:null,losses:[]}
    let materials = if (reverse_materials.changed) reverse_materials.materials else material_projection.document.json.materials
    let base_used = used_extensions(json.extensionsUsed,source_name,target_name,"extensionsUsed",reverse_materials.changed,reverse_spring.changed)^
    let with_mtoon = if (material_projection.changed and not contains(base_used,"VRMC_materials_mtoon")^)
        [*base_used,"VRMC_materials_mtoon"] else base_used
    let texture_used = if (uses_extension(materials,"KHR_texture_transform")^ and not contains(with_mtoon,"KHR_texture_transform")^)
        [*with_mtoon,"KHR_texture_transform"] else with_mtoon
    let used = if (spring_projection.extension != null and not contains(texture_used,"VRMC_springBone")^)
        [*texture_used,"VRMC_springBone"] else texture_used
    let base_required = if (json.extensionsRequired == null) null else used_extensions(json.extensionsRequired,source_name,target_name,"extensionsRequired",reverse_materials.changed,reverse_spring.changed)^
    let reverse_required = json.extensionsRequired is array and ((reverse_materials.changed and
        contains(json.extensionsRequired,"VRMC_materials_mtoon")^) or (reverse_spring.changed and
        contains(json.extensionsRequired,"VRMC_springBone")^))
    let mapped_required = if (reverse_required and not contains(base_required,target_name)^)
        [*base_required,target_name] else base_required
    // Preserve the requirement for features formerly embedded in the VRM 0 extension.
    let transferred_required = if (base_required is array and target == "1.0" and
        contains(json.extensionsRequired,source_name)^) [
            *(if (spring_projection.extension != null) ["VRMC_springBone"] else []),
            *(if (material_projection.changed) ["VRMC_materials_mtoon"] else []),
            *(if (material_projection.changed and uses_extension(materials,"KHR_texture_transform")^)
                ["KHR_texture_transform"] else [])] else []
    let required = if (mapped_required == null) null else
        [*mapped_required,*[for (entry in transferred_required where not contains(mapped_required,entry)^) entry]]
    let nodes = spring_projection.document.json.nodes, scenes = json.scenes
    let checked_scene = if (not (nodes is array and len(nodes) > 0 and scenes is array and len(scenes) == 1 and
        scenes[0] is map and scenes[0].nodes is array and len(scenes[0].nodes) > 0 and
        all([for (node in nodes) node is map])) or
        (json.scene != null and json.scene != 0)) raise error("vrm conversion: expected one nonempty scene")
    let parents = graph.parents(nodes)^, roots = scenes[0].nodes
    let invalid_roots = [for (root in roots where not (root is int and root >= 0 and root < len(nodes)^) or parents[string(root)^] != null) root]
    let cycles = [for (i in 0 to len(nodes)^-1) graph.descends_from(i,-1,parents,len(nodes)^)^]
    let checked_roots = if (len(invalid_roots) > 0 or len(unique(roots)) != len(roots))
        raise error("vrm conversion: invalid scene roots")
    let unreachable = [for (role,index in input_roles where not any([for (root in roots)
        graph.descends_from(index,root,parents,len(nodes)^)^])) string(role)^]
    let checked_reachable = if (len(unreachable) > 0) raise error("vrm conversion: humanoid nodes are not in the scene")
    let wrapper = {rotation:[0,1,0,0],children:roots}
    let scene = {*:scenes[0],nodes:[len(nodes)^]}
    let updated = {*:json,extensions:{*:map([(target_name,new_avatar)]),
            *:(if (spring_projection.extension == null) {} else {VRMC_springBone:spring_projection.extension})},extensionsUsed:used,
        *:(if (material_projection.changed or reverse_materials.changed) {materials:materials} else {}),
        *:(if (required == null) {} else {extensionsRequired:required}),nodes:[*nodes,wrapper],scenes:[scene]}
    let result = glb.replace_json(document,updated)^
    let source_meta = if (source.meta is map) source.meta else {}
    let losses = ["glTF.scenes[0].nodes: wrap scene roots for the target forward direction",
        *[for (key,value in source_meta) source_name ++ ".meta." ++ string(key)^],
        *[for (key,value in metadata) target_name ++ ".meta." ++ string(key)^],
        *[for (key,value in source where string(key)^ == "exporterVersion") source_name ++ "." ++ string(key)^],
        *(if (target == "1.0" and source.materialProperties != null)
            loss_paths(source.materialProperties,"VRM.materialProperties")^ else []),
        *[for (index,material in (if (json.materials == null) [] else json.materials)
            where target == "1.0" and source.materialProperties is array and index < len(source.materialProperties)^ and
                source.materialProperties[index].shader == "VRM/MToon")
            for (key,value in material where contains(["pbrMetallicRoughness","alphaMode","alphaCutoff","doubleSided",
                "emissiveFactor","normalTexture","emissiveTexture"],string(key)^)^)
                *loss_paths(value,"glTF.materials[" ++ string(index)^ ++ "]." ++ string(key)^)^],
        *(if (material_projection.changed) ["glTF.materials: legacy MToon projected approximately"] else []),
        *[for (index,material in (if (json.materials == null) [] else json.materials)
            where target == "0.0" and material.extensions is map and
                references.field_present(material.extensions,"VRMC_materials_mtoon")^)
            *loss_paths(material.extensions.VRMC_materials_mtoon,
                "glTF.materials[" ++ string(index)^ ++ "].extensions.VRMC_materials_mtoon")^],
        *(if (reverse_materials.changed) ["glTF.materials: MToon converted approximately to legacy properties"] else []),
        *(if (reverse_materials.changed and contains(json.extensionsUsed,"VRMC_materials_mtoon")^)
            ["glTF.extensionsUsed: VRMC_materials_mtoon replaced by legacy material properties"] else []),
        *(if (reverse_materials.changed and json.extensionsRequired is array and
            contains(json.extensionsRequired,"VRMC_materials_mtoon")^)
            ["glTF.extensionsRequired: VRMC_materials_mtoon replaced by legacy material properties"] else []),
        *(if (reverse_spring.changed and contains(json.extensionsUsed,"VRMC_springBone")^)
            ["glTF.extensionsUsed: VRMC_springBone replaced by legacy secondary animation"] else []),
        *(if (reverse_spring.changed and json.extensionsRequired is array and
            contains(json.extensionsRequired,"VRMC_springBone")^)
            ["glTF.extensionsRequired: VRMC_springBone replaced by legacy secondary animation"] else []),
        *(if (reverse_required and not contains(base_required,target_name)^)
            ["glTF.extensionsRequired: legacy VRM required for converted features"] else []),
        *[for (entry in transferred_required where not contains(base_required,entry)^)
            "glTF.extensionsRequired: legacy VRM feature mapped to " ++ entry],
        *expressions.losses,*first.losses,*look.losses,*spring_projection.losses,*reverse_spring.losses];
    {document:result,losses:losses}
}
