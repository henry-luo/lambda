// D9.3.4: VRM 0.x retains its own metadata and bone naming conventions.
import glb: lambda.scene.glb
import humanoid: lambda.scene.motion.humanoid
import materials: .v0_material
import expressions: .v0_expression
import source_references: .source_references
import first_person: .first_person

let thumb_v1 = ["leftThumbMetacarpal","rightThumbMetacarpal"]
// VRM 0 calls the metacarpal proximal and the proximal joint intermediate.
let renamed_roles = {leftThumbProximal:"leftThumbMetacarpal",rightThumbProximal:"rightThumbMetacarpal",
    leftThumbIntermediate:"leftThumbProximal",rightThumbIntermediate:"rightThumbProximal"}
pub fn role_to_v1(role: string) string => if (renamed_roles[role] == null) role else renamed_roles[role]
pub fn role_to_v0(role: string) string^ {
    let matched = [for (key,value in renamed_roles where value == role) string(key)^];
    if (len(matched) == 0) role else matched[0]
}
let roles = [*[for (role in humanoid.roles, let label = string(role)^ where not contains(thumb_v1,label)^) label],
    "leftThumbIntermediate","rightThumbIntermediate"]
let text_fields = ["title","version","author","contactInformation","reference","otherPermissionUrl","otherLicenseUrl"]
let enumerations = {
    allowedUserName:["OnlyAuthor","ExplicitlyLicensedPerson","Everyone"],
    violentUssageName:["Disallow","Allow"], sexualUssageName:["Disallow","Allow"],
    commercialUssageName:["Disallow","Allow"],
    licenseName:["Redistribution_Prohibited","CC0","CC_BY","CC_BY_NC","CC_BY_SA","CC_BY_NC_SA","CC_BY_ND","CC_BY_NC_ND","Other"]}

pub fn describe(document: element) map^ {
    let json = if (name(document)^ == 'glb-document' and document.json is map) document.json
        else raise error("vrm 0: expected a GLB document")
    let extensions = json.extensions
    let source = if (extensions is map) extensions.VRM else null
    let checked = if (not (source is map) or (source.specVersion != null and source.specVersion != "0.0") or
        extensions.VRMC_vrm != null) raise error("vrm 0: expected an unambiguous VRM 0.0 extension")
    let fields = if ((source.meta != null and not (source.meta is map)) or
        (source.humanoid != null and not (source.humanoid is map))) raise error("vrm 0: invalid metadata or humanoid");
    {version:"0.0",metadata:source.meta,humanoid:source.humanoid,firstPerson:source.firstPerson,
        blendShapeMaster:source.blendShapeMaster,secondaryAnimation:source.secondaryAnimation,materialProperties:source.materialProperties}
}
pub fn read_document(source) element^ {
    let document = glb.read_document(source)^
    let checked = describe(document)^;
    document
}
pub fn parse_document(bytes: binary) element^ {
    let document = glb.parse_document(bytes)^
    let checked = describe(document)^;
    document
}
pub fn check_metadata(document: element) bool^ {
    let details = describe(document)^
    let meta = if (details.metadata == null) {} else details.metadata
    let present = [for (key, value in meta) string(key)^]
    let bad_text = [for (key in text_fields where contains(present,key)^ and not (meta[key] is string)) key]
    let bad_enum = [for (key, choices in enumerations where contains(present,string(key)^)^ and
        not contains(choices,meta[string(key)^])^) key]
    let textures = if (document.json.textures == null) [] else document.json.textures
    let thumbnail = meta.texture
    let checked = if (len(bad_text) > 0 or len(bad_enum) > 0 or not (textures is array) or
        (contains(present,"texture")^ and not (thumbnail is int and thumbnail >= -1 and thumbnail < len(textures)^)))
        raise error("vrm 0: invalid metadata field");
    true
}
// Return source 0.x names: thumb roles do not have the same meaning as 1.0 roles.
pub fn humanoid_nodes(document: element) map^ {
    let details = describe(document)^
    let bones = if (details.humanoid.humanBones == null) [] else details.humanoid.humanBones
    let nodes = if (document.json.nodes == null) [] else document.json.nodes
    let checked = if (not (bones is array and nodes is array)) raise error("vrm 0: invalid humanoid bones")
    let invalid = [for (bone in bones where not (bone is map and bone.bone is string and contains(roles,bone.bone)^ and
        bone.node is int and bone.node >= 0 and bone.node < len(nodes)^)) bone]
    let names = [for (bone in bones) bone.bone]
    let indices = [for (bone in bones) bone.node]
    let checked_bones = if (len(invalid) > 0 or len(unique(names)) != len(names) or len(unique(indices)) != len(indices))
        raise error("vrm 0: invalid or duplicate humanoid bone");
    map([for (bone in bones) (bone.bone,bone.node)])
}
pub fn write_document(document: element, options: map = {}) binary^ {
    let checked = check_metadata(document)^
    let bones = humanoid_nodes(document)^
    let references = source_references.legacy(document)^
    let saved = glb.prepare_write(document,options)^;
    glb.write_document(saved)^
}
// This is a glTF-core projection; VRM 0.x materials and coordinate adapters are separate.
pub fn load(source, options = {}) map^ {
    let bytes = if (source is binary) source else input(source, 'binary')^
    let document = parse_document(bytes)^
    let checked = check_metadata(document)^
    let bones = humanoid_nodes(document)^
    let uri = if (source is binary) options["source-uri"] else source
    let projection = materials.project(document)^
    let projected_bytes = if (projection.changed) glb.write_document(projection.document)^ else bytes
    let scene = glb.load(glb.projection_bytes(projection.document,projected_bytes,uri)^,options)^;
    {document:document,scene:scene,humanoid:bones}
}
pub fn expression_names(document: element) array^ => expressions.profile(document)^.names
pub fn expression_updates(loaded: map, values: map) map^ => expressions.updates(loaded,values)^
pub pn apply_expressions(owner, loaded: map, values: map) {
    return expressions.apply_all(owner,loaded,values)
}
pub let first_person_flags = {Auto:"auto",Both:"both",FirstPersonOnly:"firstPersonOnly",ThirdPersonOnly:"thirdPersonOnly"}
pub fn annotation_map(first, meshes) map^ {
    let annotations = if (first.meshAnnotations == null) [] else first.meshAnnotations
    let checked = if (not (first is map and meshes is array and annotations is array) or
        first.extensions != null or any([for (entry in annotations) entry.extensions != null]))
        raise error("vrm 0 first person: unsupported annotations")
    let invalid = [for (entry in annotations where not (entry is map and
        source_references.index_valid(entry.mesh,len(meshes)^)^ and first_person_flags[entry.firstPersonFlag] != null)) entry]
    let indices = [for (entry in annotations) entry.mesh]
    let invalid_entries = if (len(invalid) > 0 or len(unique(indices)) != len(indices))
        raise error("vrm 0 first person: invalid or duplicate mesh annotation");
    map([for (entry in annotations) (string(entry.mesh)^,first_person_flags[entry.firstPersonFlag])])
}
// Legacy annotations address meshes; expand them to every node sharing that mesh.
fn first_person_projection(loaded: map) map^ {
    let document = loaded.document
    let details = describe(document)^
    let first = if (details.firstPerson == null) {} else details.firstPerson
    let nodes = document.json.nodes, meshes = document.json.meshes
    let checked_nodes = if (not (nodes is array)) raise error("vrm 0 first person: invalid nodes")
    let annotations = if (first.meshAnnotations == null) [] else first.meshAnnotations
    let mapped = annotation_map(first,meshes)^
    let bone = if (first.firstPersonBone == null or first.firstPersonBone == -1) loaded.humanoid.head else first.firstPersonBone
    let invalid_bone = if (not source_references.index_valid(bone,len(nodes)^)^)
        raise error("vrm 0 first person: invalid first-person bone")
    let expanded = [for (entry in annotations, index,node in nodes where node.mesh == entry.mesh)
        {node:index,type:mapped[string(entry.mesh)^]}]
    let projected = <'glb-document' json:{*:document.json,extensions:{*:document.json.extensions,
        VRMC_vrm:{firstPerson:{meshAnnotations:expanded}}}}>;
    {*:loaded,document:projected,humanoid:{*:loaded.humanoid,head:bone}}
}
pub fn first_person_visibility(loaded: map, mode: string) array^ =>
    first_person.visibility(first_person_projection(loaded)^,mode)^
pub pn apply_first_person_visibility(owner, loaded: map, mode: string) {
    return first_person.apply_visibility(owner,first_person_projection(loaded)^,mode)
}
pub fn edit_first_person_annotations(document: element, changes: array) element^ {
    let details = describe(document)^
    let current = if (details.firstPerson == null) {} else details.firstPerson
    let meshes = document.json.meshes
    let existing = annotation_map(current,meshes)^
    let proposed = annotation_map({meshAnnotations:changes},meshes)^
    let changes_by_mesh = map([for (entry in changes) (string(entry.mesh)^,entry)])
    let entries = if (current.meshAnnotations == null) [] else current.meshAnnotations
    let revised = [*[for (entry in entries) if (proposed[string(entry.mesh)^] == null) entry
        else {*:entry,*:changes_by_mesh[string(entry.mesh)^]}],
        *[for (entry in changes where existing[string(entry.mesh)^] == null) entry]]
    let json = document.json, ext = json.extensions, legacy = ext.VRM;
    glb.replace_json(document,{*:json,extensions:{*:ext,VRM:{*:legacy,
        firstPerson:{*:current,meshAnnotations:revised}}}})^
}
pub fn edit_metadata(document: element, changes: map) element^ {
    let details = describe(document)^
    let keys = [for (key, value in changes) string(key)^]
    let allowed = [*text_fields,*[for (key, value in enumerations) string(key)^],"texture"]
    let unsupported = if (any([for (key in keys) not contains(allowed,key)^]))
        raise error("vrm 0: unsupported metadata field")
    let ext = document.json.extensions
    let source = ext.VRM
    let meta = if (source.meta == null) {} else source.meta
    let checked_extensions = if (meta.extensions != null) raise error("vrm 0: extended metadata cannot be edited safely")
    let next = glb.replace_json(document,{*:document.json,extensions:{*:ext,VRM:{*:source,meta:{*:meta,*:changes}}}})^
    let checked = check_metadata(next)^;
    next
}
