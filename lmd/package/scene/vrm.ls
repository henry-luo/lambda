// D9.3.4: VRM interpretation builds on the shared GLB document, not a second parser.
import glb: .glb
import model: .model
import transform: .transform
import expression: .vrm.expression
import first_person: .vrm.first_person
import look_at: .vrm.look_at
import spring: .vrm.spring
import spring_document: .vrm.spring_document
import spring_chain: .vrm.spring_chain
import spring_pose: .vrm.spring_pose
import constraints: .vrm.constraints
import humanoid_document: .vrm.humanoid_document
import source_references: .vrm.source_references
import legacy: .vrm.v0
import version_conversion: .vrm.version_conversion
import color: lambda.color

pub let humanoid_roles = humanoid_document.bone_roles

// Validate both envelopes before reporting or returning a converted document.
fn prepared_conversion(document: element, target: string, metadata: map) map^ {
    let source = if (target == "1.0") legacy.write_document(document)^
        else if (target == "0.0") write_document(document)^
        else raise error("vrm conversion: expected target version 0.0 or 1.0")
    let result = version_conversion.prepare(document,target,metadata)^
    let checked_target = if (target == "1.0") write_document(result.document)^
        else legacy.write_document(result.document)^;
    result
}
pub fn plan_version_conversion(document: element, target: string, metadata: map) map^ {
    let result = prepared_conversion(document,target,metadata)^;
    {source:if (target == "1.0") "0.0" else "1.0",target:target,losses:result.losses}
}
pub fn convert_version(document: element, target: string, metadata: map, options: map = {}) map^ {
    let keys = [for (key,value in options) string(key)^]
    let invalid = if (any([for (key in keys) key != "accept-losses"]) or
        (contains(keys,"accept-losses")^ and not (options["accept-losses"] is bool)))
        raise error("vrm conversion: invalid options")
    let result = prepared_conversion(document,target,metadata)^
    let accepted = if (len(result.losses) > 0 and options["accept-losses"] != true)
        raise error("vrm conversion: explicit acceptance required for " ++ join(result.losses,", ")^);
    result
}

// inspect only the VRM 1.0 envelope; rendering and full schema validation are separate.
pub fn describe(document: element) map^ {
    if (name(document) != 'glb-document' or not (document.json is map))
        raise error("vrm: expected a GLB document")
    else {
        let extensions = document.json.extensions
        let vrm = if (extensions is map) extensions["VRMC_vrm"] else null
        if (not (vrm is map)) raise error("vrm: missing VRMC_vrm extension")
        else if (vrm.specVersion != "1.0") raise error("vrm: expected VRM 1.0")
        else if (not (vrm.meta is map) or not (vrm.humanoid is map) or not (vrm.humanoid.humanBones is map))
            raise error("vrm: metadata and humanoid bone map are required")
        else {version: vrm.specVersion, metadata: vrm.meta, humanoid: vrm.humanoid,
            expressions: vrm.expressions, 'first-person': vrm.firstPerson, 'look-at': vrm.lookAt}
    }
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

// Serialize retained chunks after bounded metadata, humanoid and source-reference checks.
// Embedding changes core resource URIs only; extension resources need their own policy.
pub fn write_document(document: element, options: map = {}) binary^ {
    let envelope = describe(document)^
    let metadata = check_metadata_fields(document)^
    let hierarchy = check_humanoid_hierarchy(document)^
    let expression_references = expression.check_document_references(document)^
    let first_person_references = first_person.annotation_map(envelope["first-person"],document.json.nodes,true)^
    let look_at_settings = look_at.check_source(envelope["look-at"])^
    let spring_references = source_references.springs(document)^
    let constraint_references = source_references.constraints(document)^
    let mtoon_references = source_references.mtoon(document)^
    let saved = glb.prepare_write(document,options)^;
    glb.write_document(saved)^
}

// Both avatar and animation documents use the same source-node role checks.
pub fn humanoid_nodes(document: element) map^ {
    let details = describe(document)^;
    humanoid_document.nodes(details.humanoid.humanBones,document.json.nodes)^
}
pub fn check_humanoid_hierarchy(document: element) bool^ =>
    humanoid_document.hierarchy(document.json.nodes,humanoid_nodes(document)^)^

fn bindings_in(nodes, index) array^ => [for (node in nodes where node["gltf-node"] == index)
    {id:node.id, kind:name(node)^, skin:node["gltf-skin"], primitive:node["gltf-primitive"]}]

// source indices bind humanoid roles to every projected node or skin copy.
pub fn load(source, options = {}) map^ {
    let bytes = if (source is binary) source else input(source, 'binary')^
    let document = parse_document(bytes)^
    let roles = humanoid_nodes(document)^
    let metadata = check_metadata_fields(document)^
    let source_uri = if (source is binary) options["source-uri"] else source
    let scene = glb.load(glb.projection_bytes(document, bytes, source_uri)^, options)^
    let nodes = model.nodes(scene)^
    let bindings = map([for (role, index in roles) (string(role), bindings_in(nodes, index)^)]);
    {document:document, scene:scene, humanoid:roles, bindings:bindings}
}

pub fn node_bindings(loaded: map, index: int) array^ {
    let scene = if (loaded.scene is element) loaded.scene else raise error("vrm: expected a loaded scene")
    let source_nodes = loaded.document.json.nodes
    let checked = if (not (source_nodes is array) or index < 0 or index >= len(source_nodes)^)
        raise error("vrm: invalid glTF node index");
    bindings_in(model.nodes(scene)^, index)^
}

// Core preview is the generic glTF projection; VRM-specific materials are not applied.
pub fn preview_core(source, options = {}) element^ {
    let result = load(source, options)^
    let scene: element = result.scene;
    scene
}

fn nonempty_text(value) bool => if (value is string) len(value) > 0 else false
fn authors_valid(value) bool => if (value is array)
    len(value) > 0 and all([for (author in value) nonempty_text(author)]) else false
let metadata_strings = ["version", "copyrightInformation", "contactInformation", "thirdPartyLicenses", "otherLicenseUrl"]
let metadata_flags = ["allowExcessivelyViolentUsage", "allowExcessivelySexualUsage",
    "allowPoliticalOrReligiousUsage", "allowAntisocialOrHateUsage", "allowRedistribution"]
let metadata_enums = {avatarPermission:["onlyAuthor", "onlySeparatelyLicensedPerson", "everyone"],
    commercialUsage:["personalNonProfit", "personalProfit", "corporation"],
    creditNotation:["required", "unnecessary"],
    modification:["prohibited", "allowModification", "allowModificationRedistribution"]}

// check VRM 1.0 meta scalar fields; thumbnail image content is not checked here.
pub fn check_metadata_fields(document: element) bool^ {
    let meta = (describe(document)^).metadata
    let required = if (not nonempty_text(meta.name) or not authors_valid(meta.authors) or
        meta.licenseUrl != "https://vrm.dev/licenses/1.0/")
        raise error("vrm: invalid required metadata or license URL")
    let bad_types = [for (key, value in meta where
        (contains(metadata_strings, string(key)^)^ and not (value is string)) or
        (contains(metadata_flags, string(key)^)^ and not (value is bool))) key]
    let checked_types = if (len(bad_types) > 0) raise error("vrm: invalid metadata field type")
    let bad_enums = [for (key, value in meta where metadata_enums[string(key)^] != null and
        not contains(metadata_enums[string(key)^], value)^) key]
    let checked_enums = if (len(bad_enums) > 0) raise error("vrm: invalid metadata permission value")
    let references = [for (key, value in meta where string(key)^ == "references") value]
    let checked_references = if (len(references) > 0 and not (references[0] is array and
        len(references[0]) > 0 and all([for (value in references[0]) value is string])))
        raise error("vrm: invalid metadata references")
    let thumbnails = [for (key, value in meta where string(key)^ == "thumbnailImage") value]
    let images = document.json.images
    let checked_thumbnail = if (len(thumbnails) > 0 and not (thumbnails[0] is int and
        images is array and thumbnails[0] >= 0 and thumbnails[0] < len(images)^))
        raise error("vrm: invalid thumbnail image index");
    true
}

// metadata-only edits do not change glTF indices, so retained references stay in place.
pub fn edit_metadata(document: element, changes: map) element^ {
    let details = describe(document)^
    let checked_extensions = if (details.metadata.extensions != null)
        raise error("vrm: extended metadata cannot be edited safely")
    let keys = [for (key, value in changes) string(key)]
    let supported = ["name", "authors", "licenseUrl", "references", "thumbnailImage", *metadata_strings, *metadata_flags,
        *[for (key, value in metadata_enums) string(key)]]
    let checked_keys = if (any([for (key in keys) not contains(supported, key)]))
        raise error("vrm: unsupported metadata edit")
    let checked_name = if (contains(keys, "name") and not nonempty_text(changes.name))
        raise error("vrm: metadata name must be nonempty text")
    let checked_authors = if (contains(keys, "authors") and not authors_valid(changes.authors))
        raise error("vrm: metadata authors must be a nonempty array of nonempty text")
    let json = document.json
    let extensions = json.extensions
    let vrm = extensions.VRMC_vrm
    let revised = {*: json, extensions: {*: extensions,
        VRMC_vrm: {*: vrm, meta: {*: details.metadata, *: changes}}}}
    let result = glb.replace_json(document, revised)^
    let checked = check_metadata_fields(result)^;
    result
}

// D9.3.4/D9.5.6v2: editing and source validation share the same factor definitions.
pub let mtoon_numeric_fields = source_references.mtoon_numeric_fields
pub let mtoon_color_specs = expression.mtoon_color_specs

// Unknown material extensions can attach meaning to fields being edited.
fn editable_mtoon(document: element, index: int) map^ {
    let avatar = describe(document)^
    let json = document.json, materials = json.materials
    let checked_material = if (not (materials is array) or index < 0 or index >= len(materials)^ or
        not (materials[index] is map)) raise error("vrm mtoon: invalid material index")
    let material = materials[index], extensions = material.extensions
    let checked_extensions = if (not (extensions is map) or
        any([for (key, value in extensions where not contains(["VRMC_materials_mtoon","KHR_materials_unlit"],string(key)^)^) key]))
        raise error("vrm mtoon: unsupported material extension")
    let toon = extensions.VRMC_materials_mtoon
    let checked_toon = if (not (toon is map) or toon.specVersion != "1.0" or toon.extensions != null)
        raise error("vrm mtoon: invalid or extended MToon material");
    {json:json,materials:materials,material:material,extensions:extensions,toon:toon}
}
// Edit supported MToon factors without replacing texture records or binary resources.
pub fn edit_mtoon_factors(document: element, index: int, changes: map) element^ {
    let source = editable_mtoon(document,index)^
    let json = source.json, materials = source.materials, material = source.material, extensions = source.extensions, toon = source.toon
    let colors = source_references.mtoon_color_fields
    let numbers = [for (spec in mtoon_numeric_fields) spec.field]
    let keys = [for (key, value in changes) string(key)^]
    let supported = [*colors,*numbers,"outlineWidthMode","transparentWithZWrite","renderQueueOffsetNumber"]
    let checked_keys = if (len(keys) == 0 or any([for (key in keys) not contains(supported,key)^ or changes[key] == null]))
        raise error("vrm mtoon: unsupported factor edit")
    let revised_toon = {*:toon,*:changes}
    let checked_values = if (not source_references.mtoon_factors_valid(revised_toon)^ or
        not source_references.mtoon_queue_valid(material,revised_toon)^)
        raise error("vrm mtoon: invalid factor or render queue")
    let revised = {*:material,extensions:{*:extensions,VRMC_materials_mtoon:revised_toon}}
    let updated = [for (i in 0 to len(materials)^ - 1) if (i == index) revised else materials[i]];
    glb.replace_json(document,{*:json,materials:updated})^
}

// Build source-indexed renderer edits before touching shared projected materials.
pub fn mtoon_numeric_updates(loaded: map, before: element, after: element) array^ {
    let checked = if (not (loaded.scene is element)) raise error("vrm mtoon: scene projection is required")
    // glTF permits documents without a materials array.
    let previous = if (before.json.materials == null) [] else before.json.materials,
        next = if (after.json.materials == null) [] else after.json.materials
    let valid = if (not (previous is array and next is array) or len(previous)^ != len(next)^)
        raise error("vrm mtoon: material identities changed")
    let materials = [for (node in model.nodes(loaded.scene)^ where name(node)^ == 'material' and node.mtoon == true) node]
    let changes = [for (index, material in next, let original = previous[index].extensions.VRMC_materials_mtoon,
        let revised = material.extensions.VRMC_materials_mtoon where original is map and revised is map)
        for (spec in mtoon_numeric_fields,
            let old = if (original[spec.field] == null) spec.fallback else original[spec.field],
            let value = if (revised[spec.field] == null) spec.fallback else revised[spec.field] where old != value)
        {index:index,attribute:spec.attribute,value:value}]
    let invalid = if (any([for (change in changes) not transform.numeric(change.value)^]))
        raise error("vrm mtoon: invalid projected factor")
    let targets = [for (change in changes) for (material in materials where material["gltf-material"] == change.index)
        {id:material.id,attribute:change.attribute,value:change.value}]
    let missing = if (any([for (target in targets) not (target.id is string)]))
        raise error("vrm mtoon: material projection has no identity");
    targets
}
pub pn apply_mtoon_numeric_updates(owner, loaded: map, before: element, after: element) {
    return expression.apply_edits(owner,mtoon_numeric_updates(loaded,before,after)^)
}

// Recompute active expressions against edited bases before touching scene materials.
pub fn mtoon_color_updates(loaded: map, before: element, after: element, values: map = {}) array^ {
    let checked = if (not (loaded.scene is element)) raise error("vrm mtoon: scene projection is required")
    let previous = if (before.json.materials == null) [] else before.json.materials,
        next = if (after.json.materials == null) [] else after.json.materials
    let valid = if (not (previous is array and next is array) or len(previous)^ != len(next)^)
        raise error("vrm mtoon: material identities changed")
    let materials = [for (node in model.nodes(loaded.scene)^ where name(node)^ == 'material' and node.mtoon == true) node]
    let changes = [for (index, material in next, let old = previous[index].extensions.VRMC_materials_mtoon,
        let revised = material.extensions.VRMC_materials_mtoon where old is map and revised is map)
        for (spec in mtoon_color_specs,
            let prior = if (old[spec.field] == null) spec.fallback else old[spec.field],
            let base = if (revised[spec.field] == null) spec.fallback else revised[spec.field] where prior != base)
        {index:index,kind:spec.kind,attribute:spec.attribute,base:base}]
    let evaluated = if (len(changes) == 0) [] else expression.material_colors(after,values,true)^
    let resolved = [for (change in changes,
        let bound = [for (entry in evaluated where entry.material == change.index and entry.type == change.kind) entry])
        {*:change,value:if (len(bound) == 0) change.base else bound[0].value}]
    let invalid = if (any([for (change in resolved) not transform.vector(change.value,3)^ or
        any([for (component in change.value) component < 0 or component > 1]) or
        not any([for (material in materials) material["gltf-material"] == change.index])]))
        raise error("vrm mtoon: color projection is incomplete or out of range")
    let targets = [for (change in resolved) for (material in materials where material["gltf-material"] == change.index,
        let encoded = color.hex([*[for (component in change.value) color.srgb_from_linear(component)^],1])^)
        {id:material.id,attribute:change.attribute,value:encoded}]
    let missing = if (any([for (target in targets) not (target.id is string)]))
        raise error("vrm mtoon: material projection has no identity");
    targets
}
pub pn apply_mtoon_updates(owner, loaded: map, before: element, after: element, values: map = {}) {
    let numeric = mtoon_numeric_updates(loaded,before,after)^
    let colors = mtoon_color_updates(loaded,before,after,values)^
    return expression.apply_edits(owner,[*numeric,*colors])
}

fn checked_mtoon_texture(source, field, texture_index) bool^ {
    let textures = source.json.textures
    if (not contains(source_references.mtoon_texture_fields,field)^ or not (textures is array) or texture_index < 0 or texture_index >= len(textures)^ or
        not (textures[texture_index] is map))
        raise error("vrm mtoon: invalid texture edit") else true
}
fn replace_mtoon_texture(document, source, index, field, info) element^ {
    let retained = map([for (key, value in source.toon where string(key)^ != field) (string(key),value)])
    let replacement = if (info == null) retained else {*:retained,*:map([(field,info)])}
    let material = {*:source.material,extensions:{*:source.extensions,VRMC_materials_mtoon:replacement}}
    let updated = [for (i in 0 to len(source.materials)^ - 1) if (i == index) material else source.materials[i]];
    glb.replace_json(document,{*:source.json,materials:updated})^
}
// Retarget an existing texture reference without losing its UV transform or extras.
pub fn edit_mtoon_texture(document: element, index: int, field: string, texture_index: int) element^ {
    let source = editable_mtoon(document,index)^
    let checked = checked_mtoon_texture(source,field,texture_index)^
    let textures = source.json.textures
    let info = source.toon[field]
    let texture_extensions = if (info.extensions == null) {} else info.extensions
    let safe = if (not source_references.mtoon_texture_valid(info,field,textures)^ or not (texture_extensions is map) or any([for (key, value in texture_extensions
        where string(key)^ != "KHR_texture_transform" or not (value is map) or value.extensions != null) key]))
        raise error("vrm mtoon: missing or unsupported texture reference")
    replace_mtoon_texture(document,source,index,field,{*:info,index:texture_index})^
}
// New references use glTF's default UV set and preserve all existing texture records.
pub fn add_mtoon_texture(document: element, index: int, field: string, texture_index: int) element^ {
    let source = editable_mtoon(document,index)^
    let checked = checked_mtoon_texture(source,field,texture_index)^
    let absent = if (source.toon[field] != null) raise error("vrm mtoon: texture reference already exists");
    replace_mtoon_texture(document,source,index,field,{index:texture_index})^
}
// Refuse to discard opaque texture metadata when removing an authored reference.
pub fn remove_mtoon_texture(document: element, index: int, field: string) element^ {
    let source = editable_mtoon(document,index)^
    let info = source.toon[field]
    let checked = if (not contains(source_references.mtoon_texture_fields,field)^ or not (info is map) or not (info.index is int))
        raise error("vrm mtoon: missing or invalid texture reference")
    let valid = checked_mtoon_texture(source,field,info.index)^
    let ext = if (info.extensions == null) {} else info.extensions
    let transform = ext.KHR_texture_transform
    let unsafe = if (info.extras != null or not (ext is map) or
        any([for (key, value in info where not contains(["index","texCoord","scale","extensions"],string(key)^)^) key]) or
        any([for (key, value in ext where string(key)^ != "KHR_texture_transform") key]) or
        (transform != null and (not (transform is map) or transform.extras != null or transform.extensions != null or
            any([for (key, value in transform where not contains(["offset","rotation","scale","texCoord"],string(key)^)^) key]))))
        raise error("vrm mtoon: texture reference contains opaque metadata");
    replace_mtoon_texture(document,source,index,field,null)^
}

// Assign role indices without renumbering glTF nodes or replacing other bone properties.
pub fn edit_humanoid_nodes(document: element, changes: map) element^ {
    let details = describe(document)^
    let original_roles = humanoid_nodes(document)^
    let checked_humanoid = if (details.humanoid.extensions != null)
        raise error("vrm: extended humanoid cannot be edited safely")
    let bones = details.humanoid.humanBones
    let keys = [for (key, value in changes) string(key)]
    let checked_keys = if (len(keys) == 0 or any([for (key in keys)
        not contains(humanoid_document.bone_roles, key) or not (changes[key] is int)]))
        raise error("vrm: humanoid edits require known roles and node indices")
    let extended = [for (key in keys where bones[key].extensions != null) key]
    let checked_extensions = if (len(extended) > 0) raise error("vrm: extended humanoid bone cannot be edited safely")
    let existing = [for (key, bone in bones, let role = string(key))
        (role, if (contains(keys, role)) {*:bone, node:changes[role]} else bone)]
    let added = [for (role in keys where bones[role] == null) (role, {node:changes[role]})]
    let json = document.json
    let extensions = json.extensions
    let vrm = extensions.VRMC_vrm
    let new_bones = map([*existing, *added])
    let revised = {*:json, extensions:{*:extensions, VRMC_vrm:{*:vrm,
        humanoid:{*:details.humanoid, humanBones:new_bones}}}}
    let result = glb.replace_json(document, revised)^
    let checked_hierarchy = check_humanoid_hierarchy(result)^;
    result
}

// Change annotations by source node without discarding unrelated fields or references.
pub fn edit_first_person_annotations(document: element, changes: array) element^ {
    let details = describe(document)^
    let current = if (details["first-person"] == null) {} else details["first-person"]
    let nodes = document.json.nodes
    let checked_nodes = if (not (nodes is array)) raise error("vrm first person: glTF nodes are required")
    let existing = first_person.annotation_map(current,nodes)^
    let proposed = first_person.annotation_map({meshAnnotations:changes},nodes)^
    let changes_by_node = map([for (entry in changes) (string(entry.node)^,entry)])
    let entries = if (current.meshAnnotations == null) [] else current.meshAnnotations
    let revised_entries = [*[for (entry in entries) if (proposed[string(entry.node)^] == null) entry
        else {*:entry,*:changes_by_node[string(entry.node)^]}],
        *[for (entry in changes where existing[string(entry.node)^] == null) entry]]
    let json = document.json
    let extensions = json.extensions
    let avatar = extensions.VRMC_vrm;
    glb.replace_json(document,{*:json,extensions:{*:extensions,VRMC_vrm:{*:avatar,
        firstPerson:{*:current,meshAnnotations:revised_entries}}}})^
}

// Merge range fields instead of replacing their retained extras.
pub fn edit_look_at(document: element, changes: map) element^ {
    let details = describe(document)^
    let original = if (details["look-at"] == null) {} else details["look-at"]
    let checked_original = if (not (original is map) or original.extensions != null)
        raise error("vrm look-at: extended look-at cannot be edited safely")
    let range_keys = ["rangeMapHorizontalInner","rangeMapHorizontalOuter","rangeMapVerticalUp","rangeMapVerticalDown"]
    let allowed = ["type","offsetFromHeadBone",*range_keys]
    let keys = [for (key, value in changes) string(key)^]
    let checked_keys = if (len(keys) == 0 or any([for (key in keys) not contains(allowed,key)^ or changes[key] == null]))
        raise error("vrm look-at: unsupported edit")
    let edited_ranges = [for (key in range_keys where contains(keys,key)^) key]
    let ranges = [for (key in edited_ranges, let before = if (original[key] == null) {} else original[key], let delta = changes[key],
        let checked = if (not (before is map and delta is map) or before.extensions != null or
            any([for (field, value in delta) not contains(["inputMaxValue","outputScale"],string(field)^)^ or value == null]))
            raise error("vrm look-at: unsupported range edit"))
        (key,{*:before,*:delta})]
    let revised = {*:original,*:changes,*:map(ranges)}
    let valid = look_at.validate(revised)^
    let json = document.json, extensions = json.extensions, avatar = extensions.VRMC_vrm;
    glb.replace_json(document,{*:json,extensions:{*:extensions,VRMC_vrm:{*:avatar,lookAt:revised}}})^
}

fn editable_expression(loaded: map, category: string, label: string) map^ {
    let document = loaded.document
    let details = describe(document)^
    let expressions = details.expressions
    let checked = if (not contains(["preset","custom"],category)^ or not (expressions is map) or
        expressions.extensions != null or not (expressions[category] is map) or
        not (expressions[category][label] is map) or expressions[category][label].extensions != null)
        raise error("vrm expression: expected an editable existing expression");
    expressions[category][label]
}
// Preflight every supported expression binding before returning an edited document.
fn replace_expression(loaded: map, category: string, label: string, revised: map) element^ {
    let document = loaded.document
    let expressions = document.json.extensions.VRMC_vrm.expressions
    let group = expressions[category]
    let revised_group = {*:group,*:map([(label,revised)])}
    let revised_expressions = {*:expressions,*:map([(category,revised_group)])}
    let json = document.json, extensions = json.extensions, avatar = extensions.VRMC_vrm
    let result = glb.replace_json(document,{*:json,extensions:{*:extensions,VRMC_vrm:{*:avatar,
        expressions:revised_expressions}}})^
    let checked_projection = expression.updates({*:loaded,document:result},{})^;
    result
}
pub fn edit_expression_settings(loaded: map, category: string, label: string, changes: map) element^ {
    let original = editable_expression(loaded,category,label)^
    let keys = [for (key, value in changes) string(key)^]
    let allowed = ["isBinary","overrideBlink","overrideLookAt","overrideMouth"]
    let invalid = if (len(keys) == 0 or any([for (key in keys) not contains(allowed,key)^ or changes[key] == null]))
        raise error("vrm expression: unsupported settings edit");
    replace_expression(loaded,category,label,{*:original,*:changes})^
}
// Weights are addressed by binding position, leaving source node and morph indices intact.
pub fn edit_expression_morph_weights(loaded: map, category: string, label: string, changes: array) element^ {
    let original = editable_expression(loaded,category,label)^
    let binds = original.morphTargetBinds
    let checked = if (not (binds is array) or len(changes) == 0) raise error("vrm expression: morph bindings are required")
    let invalid = [for (change in changes where not (change is map and change.binding is int and change.binding >= 0 and
        change.binding < len(binds)^ and transform.numeric(change.weight)^ and change.weight >= 0 and change.weight <= 1 and
        all([for (key, value in change) contains(["binding","weight"],string(key)^)^]))) change]
    let checked_changes = if (len(invalid) > 0) raise error("vrm expression: invalid morph weight edit")
    let positions = [for (change in changes) change.binding]
    let duplicate = if (len(unique(positions)) != len(positions)) raise error("vrm expression: duplicate morph weight edit")
    let unsafe = [for (change in changes where binds[change.binding].extensions != null) change.binding]
    let checked_extensions = if (len(unsafe) > 0) raise error("vrm expression: extended morph binding cannot be edited safely")
    let weights = map([for (change in changes) (string(change.binding)^,change.weight)])
    let revised = [for (index, bind in binds) if (weights[string(index)^] == null) bind
        else {*:bind,weight:weights[string(index)^]}];
    replace_expression(loaded,category,label,{*:original,morphTargetBinds:revised})^
}

// Update binding values without changing material identities or opaque retained fields.
pub fn edit_expression_material_binding(loaded: map, category: string, label: string,
    kind: string, binding: int, changes: map) element^ {
    let original = editable_expression(loaded,category,label)^
    let field = if (kind == "color") "materialColorBinds" else if (kind == "texture") "textureTransformBinds"
        else raise error("vrm expression: invalid material binding kind")
    let binds = original[field]
    let checked = if (not (binds is array) or binding < 0 or binding >= len(binds)^ or
        not (binds[binding] is map) or binds[binding].extensions != null)
        raise error("vrm expression: invalid or extended material binding")
    let allowed = if (kind == "color") ["targetValue"] else ["scale","offset"]
    let keys = [for (key,value in changes) string(key)^]
    let invalid = if (len(keys) == 0 or any([for (key in keys) not contains(allowed,key)^ or changes[key] == null]))
        raise error("vrm expression: unsupported material binding edit")
    let revised = [for (index,bind in binds) if (index == binding) {*:bind,*:changes} else bind];
    replace_expression(loaded,category,label,{*:original,*:map([(field,revised)])})^
}

// Keep spring, joint and collider identities stable while changing joint parameters.
pub fn edit_spring_joint(document: element, spring_index: int, joint_index: int, changes: map) element^ {
    let details = describe(document)^
    let profile = spring_document.profile(document)^
    let source = document.json.extensions.VRMC_springBone
    let checked = if (profile == null or not (source.springs is array) or spring_index < 0 or
        spring_index >= len(source.springs)^ or joint_index < 0 or
        joint_index >= len(source.springs[spring_index].joints)^)
        raise error("vrm spring: invalid spring or joint index")
    let keys = [for (key, value in changes) string(key)^]
    let allowed = ["stiffness","dragForce","gravityDir","gravityPower","hitRadius"]
    let checked_keys = if (len(keys) == 0 or any([for (key in keys) not contains(allowed,key)^ or changes[key] == null]))
        raise error("vrm spring: unsupported joint edit")
    let source_spring = source.springs[spring_index]
    let revised_joints = [for (index, joint in source_spring.joints) if (index == joint_index) {*:joint,*:changes} else joint]
    let revised_springs = [for (index, chain in source.springs) if (index == spring_index)
        {*:chain,joints:revised_joints} else chain]
    let json = document.json, extensions = json.extensions
    let result = glb.replace_json(document,{*:json,extensions:{*:extensions,
        VRMC_springBone:{*:source,springs:revised_springs}}})^
    let verified = spring_document.profile(result)^;
    result
}

// Preserve the collider's node and shape kind, and validate the complete resulting profile.
pub fn edit_spring_collider(document: element, collider_index: int, changes: map) element^ {
    let details = describe(document)^
    let profile = spring_document.profile(document)^
    let source = document.json.extensions.VRMC_springBone
    let checked = if (profile == null or not (source.colliders is array) or collider_index < 0 or
        collider_index >= len(source.colliders)^) raise error("vrm spring: invalid collider index")
    let original = source.colliders[collider_index]
    let kind = if (original.shape.sphere != null) "sphere" else "capsule"
    let allowed = if (kind == "sphere") ["offset","radius"] else ["offset","radius","tail"]
    let keys = [for (key,value in changes) string(key)^]
    let checked_keys = if (len(keys) == 0 or any([for (key in keys) not contains(allowed,key)^ or changes[key] == null]))
        raise error("vrm spring: unsupported collider edit")
    let shape = original.shape
    let edited = {*:original,shape:{*:shape,*:map([(kind,{*:shape[kind],*:changes})])}}
    let colliders = [for (index,collider in source.colliders) if (index == collider_index) edited else collider]
    let json = document.json, extensions = json.extensions
    let result = glb.replace_json(document,{*:json,extensions:{*:extensions,
        VRMC_springBone:{*:source,colliders:colliders}}})^
    let verified = spring_document.profile(result)^;
    result
}

// Validate dependency order again when a constraint source or axis changes.
pub fn edit_node_constraint(document: element, node_index: int, changes: map) element^ {
    let details = describe(document)^
    let existing = constraints.profile(document)^
    let matches = [for (entry in existing where entry.node == node_index) entry]
    let checked = if (len(matches) != 1) raise error("vrm constraint: existing constrained node required")
    let kind = matches[0].kind
    let allowed = ["source","weight",*(if (kind == "roll") ["rollAxis"] else if (kind == "aim") ["aimAxis"] else [])]
    let keys = [for (key, value in changes) string(key)^]
    let checked_keys = if (len(keys) == 0 or any([for (key in keys) not contains(allowed,key)^ or changes[key] == null]))
        raise error("vrm constraint: unsupported edit")
    let json = document.json, nodes = json.nodes, node = nodes[node_index]
    let extensions = node.extensions, ext = extensions.VRMC_node_constraint, constraint = ext.constraint
    let revised_spec = {*:constraint[kind],*:changes}
    let revised_constraint = {*:constraint,*:map([(kind,revised_spec)])}
    let revised_node = {*:node,extensions:{*:extensions,VRMC_node_constraint:{*:ext,constraint:revised_constraint}}}
    let result = glb.replace_json(document,{*:json,nodes:[for (index,item in nodes) if (index == node_index) revised_node else item]})^
    let verified = constraints.profile(result)^;
    result
}

// Calculate or apply the supported morph-target subset of VRM expressions.
pub fn expression_morphs(loaded: map, values: map) array^ => expression.morphs(loaded, values)^
pub pn apply_expression_morphs(owner, loaded: map, values: map) {
    return expression.apply_morphs(owner, loaded, values)
}

// Apply explicit or head-weighted automatic first-person visibility.
pub fn first_person_visibility(loaded: map, mode: string) array^ => first_person.visibility(loaded, mode)^
pub pn apply_first_person_visibility(owner, loaded: map, mode: string) {
    return first_person.apply_visibility(owner, loaded, mode)
}

// Yaw and pitch are VRM look-at-space angles; world-target tracking is separate.
pub fn look_at_expression_weights(document: element, yaw, pitch) map^ =>
    look_at.expression_weights(document, yaw, pitch)^

pub fn look_at_values(loaded: map, values: map, yaw, pitch) map^ {
    let gaze = look_at.expression_weights(loaded.document, yaw, pitch)^
    let expressions = loaded.document.json.extensions.VRMC_vrm.expressions
    let preset = if (expressions.preset is map) expressions.preset else {}
    let present = map([for (key, weight in gaze where preset[string(key)^] != null) (string(key), weight)]);
    {*:values, *:present}
}

pub fn look_at_morphs(loaded: map, values: map, yaw, pitch) array^ =>
    expression.morphs(loaded, look_at_values(loaded, values, yaw, pitch)^)^

pub fn look_at_updates(loaded: map, values: map, yaw, pitch) map^ =>
    expression.updates(loaded, look_at_values(loaded, values, yaw, pitch)^)^
pub pn apply_look_at(owner, loaded: map, values: map, yaw, pitch) {
    return expression.apply_all(owner, loaded, look_at_values(loaded, values, yaw, pitch)^)
}

// A live host or caller supplies the complete VRM look-at-space world matrix.
pub fn look_at_target_angles(space, target) map^ => look_at.target_angles(space, target)^

pub fn look_at_target_morphs(loaded: map, values: map, space, target) array^ {
    let angles = look_at.target_angles(space, target)^;
    look_at_morphs(loaded, values, angles.yaw, angles.pitch)^
}

pub pn apply_look_at_target(owner, loaded: map, values: map, space, target) {
    let angles = look_at.target_angles(space, target)^
    return apply_look_at(owner, loaded, values, angles.yaw, angles.pitch)
}

// Caller-owned world-space spring state; chain scheduling and center space are separate.
pub fn spring_initialize(frame: map, child, rest_rotation) map^ => spring.initialize(frame, child, rest_rotation)^
pub fn spring_step(joint_state: map, frame: map, options: map, delta) map^ =>
    spring.step(joint_state, frame, options, delta)^

// Parse the source extension without modifying retained glTF data.
pub fn spring_profile(document: element) any^ => spring_document.profile(document)^
// Resolve source collider offsets using the current world transforms.
pub fn spring_world_colliders(profile: map, spring_index: int, matrices: array) array^ =>
    spring_document.world_colliders(profile, spring_index, matrices)^
// Center transforms are supplied by the host on each fixed simulation step.
pub fn spring_initialize_center(frame: map, child, rest_rotation, center) map^ =>
    spring.initialize_center(frame, child, rest_rotation, center)^
pub fn spring_step_center(joint_state: map, frame: map, options: map, delta, center) map^ =>
    spring.step_center(joint_state, frame, options, delta, center)^

// The frame callback observes upstream spring rotations before each child is stepped.
pub fn spring_initialize_chain(profile: map, index: int, frame_at) map^ =>
    spring_chain.initialize(profile, index, frame_at)^
pub fn spring_step_chain(profile: map, index: int, states: array, frame_at, delta) map^ =>
    spring_chain.step(profile, index, states, frame_at, delta)^

// Derive a chain's frames from source-local poses and the preceding spring rotations.
pub fn spring_initialize_pose(document: element, pose: map, index: int) map^ =>
    spring_pose.initialize(document,pose,index)^
pub fn spring_step_pose(document: element, pose: map, index: int, states: array, delta) map^ =>
    spring_pose.step(document,pose,index,states,delta)^
pub fn spring_initialize_all(document: element, pose: map = {}) map^ => spring_pose.initialize_all(document,pose)^
pub fn spring_step_all(document: element, pose: map, states: array, delta) map^ =>
    spring_pose.step_all(document,pose,states,delta)^
// Return source material factors; renderer application is a separate capability.
pub fn expression_material_colors(document: element, values: map) array^ =>
    expression.material_colors(document, values)^

// Apply supported projected material colors after resolving every target.
pub fn expression_material_updates(loaded: map, values: map) array^ =>
    expression.material_updates(loaded, values)^
pub pn apply_expression_materials(owner, loaded: map, values: map) {
    return expression.apply_materials(owner, loaded, values)
}

// Apply supported morph and material bindings together after full preflight.
pub fn expression_updates(loaded: map, values: map) map^ => expression.updates(loaded, values)^
pub pn apply_expressions(owner, loaded: map, values: map) {
    return expression.apply_all(owner, loaded, values)
}

// Calculate projected UV matrices from retained texture transform bindings.
pub fn expression_texture_updates(loaded: map, values: map) array^ =>
    expression.texture_updates(loaded, values)^

// Resolve and evaluate VRM node constraints against caller-supplied live frames.
pub fn constraint_profile(document: element) array^ => constraints.profile(document)^
pub fn constraint_rotation(constraint: map, frame: map) array^ => constraints.evaluate(constraint,frame)^
// Evaluate the ordered profile with host frames derived from earlier results.
pub fn constraint_rotations(profile: array, frame_at) array^ => constraints.evaluate_all(profile,frame_at)^

// Apply rotations to source-node projection copies after resolving all targets.
pub fn constraint_targets(loaded: map, rotations: array) array^ => constraints.targets(loaded,rotations)^
pub pn apply_constraint_rotations(owner, loaded: map, rotations: array) {
    return constraints.apply_targets(owner, loaded, rotations)
}
// Solve a retained constraint profile from source-indexed local pose overrides.
pub fn solve_constraints(document: element, pose: map = {}) array^ => constraints.solve(document, pose)^

// Bone gaze uses source-role indices and caller-supplied rest frames.
pub fn look_at_bone_rotations(document: element, yaw, pitch, frames: map) array^ =>
    look_at.bone_rotations(document, humanoid_nodes(document)^, yaw, pitch, frames)^
pub pn apply_look_at_bones(owner, loaded: map, yaw, pitch, frames: map) {
    let rotations = look_at_bone_rotations(loaded.document,yaw,pitch,frames)^
    return constraints.apply_targets(owner,loaded,rotations)
}
// Map a world target through the live look-at space before applying eye rotations.
pub fn look_at_target_bone_rotations(document: element, space, target, frames: map) array^ {
    let angles = look_at.target_angles(space,target)^;
    look_at_bone_rotations(document,angles.yaw,angles.pitch,frames)^
}
pub pn apply_look_at_target_bones(owner, loaded: map, space, target, frames: map) {
    let rotations = look_at_target_bone_rotations(loaded.document,space,target,frames)^
    return constraints.apply_targets(owner,loaded,rotations)
}
