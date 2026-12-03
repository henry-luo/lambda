import vrm: lambda.scene.vrm
import glb: lambda.scene.glb
import viewer: lambda.scene.document
import model: lambda.scene.model
import transform: lambda.scene.transform

let doc = <'glb-document' json:{asset:{version:"2.0"}, extensions:{VRMC_vrm:{specVersion:"1.0",
    meta:{name:"Example",authors:["Author"]}, humanoid:{humanBones:{hips:{node:0}}},
    expressions:{preset:{happy:{isBinary:false}}}}}}>
let details = vrm.describe(doc)^;
[details.version, details.metadata.name, details.humanoid.humanBones.hips.node,
    details.expressions.preset.happy.isBinary];
let from_file = vrm.describe(vrm.read_document("test/scene3d/assets/vrm/metadata.vrm")^)^;
[from_file.version, from_file.metadata.name, from_file.metadata.authors[0]];
let fixture = vrm.read_document("test/scene3d/assets/vrm/metadata.vrm")^
let roles = vrm.humanoid_nodes(fixture)^;
[len(roles), roles.hips, roles.rightFoot];
vrm.check_metadata_fields(fixture)^;
let edited = vrm.edit_metadata(fixture, {name:"Revised", authors:["Author", "Contributor"]})^
let edited_details = vrm.describe(edited)^;
[edited_details.metadata.name, edited_details.metadata.authors[1],
    edited_details.metadata.licenseUrl, vrm.humanoid_nodes(edited)^.hips,
    (vrm.describe(fixture)^).metadata.name];
let reopened = vrm.parse_document(glb.write_document(edited)^)^;
[(vrm.describe(reopened)^).metadata.name, (vrm.humanoid_nodes(reopened)^).rightFoot];
let source_chunk = content(glb.read_document("test/scene3d/assets/viewer.glb")^)[0]
let with_chunk = <'glb-document' json:fixture.json, marker:"kept", source_chunk>
let edited_chunk = content(vrm.edit_metadata(with_chunk, {name:"Revised"})^)[0];
edited_chunk.kind == source_chunk.kind and edited_chunk.data == source_chunk.data and
    (vrm.edit_metadata(with_chunk, {name:"Revised"})^).marker == "kept";
let bad_edit = vrm.edit_metadata(fixture, {authors:[]}) ^ {^.message}
let null_edit = vrm.edit_metadata(fixture, {name:null}) ^ {^.message}
let unknown_edit = vrm.edit_metadata(fixture, {unknown:"invalid"}) ^ {^.message};
[contains(bad_edit, "authors"), contains(null_edit, "name"), contains(unknown_edit, "unsupported")];
let bad_roles = vrm.humanoid_nodes(doc) ^ {^.message};
contains(bad_roles, "glTF nodes are required");
let original = fixture.json.extensions.VRMC_vrm
fn with_bones(bones) element => <'glb-document' json:{*: fixture.json,
    extensions:{*: fixture.json.extensions, VRMC_vrm:{*: original, humanoid:{humanBones:bones}}}}>
fn with_metadata(metadata) element => <'glb-document' json:{*: fixture.json,
    extensions:{*: fixture.json.extensions, VRMC_vrm:{*: original, meta:metadata}}}>
let meta = original.meta
let bad_license = vrm.check_metadata_fields(with_metadata({*: meta, licenseUrl:"invalid"})) ^ {^.message}
let bad_preview = vrm.preview_core(glb.write_document(with_metadata({*: meta, licenseUrl:"invalid"}))^) ^ {^.message}
let bad_permission = vrm.check_metadata_fields(with_metadata({*: meta, commercialUsage:"invalid"})) ^ {^.message}
let bad_flag = vrm.check_metadata_fields(with_metadata({*: meta, allowRedistribution:"yes"})) ^ {^.message}
let bad_thumbnail = vrm.check_metadata_fields(with_metadata({*: meta, thumbnailImage:1})) ^ {^.message};
[contains(bad_license, "license") and contains(bad_preview, "license"), contains(bad_permission, "permission"),
    contains(bad_flag, "field type"), contains(bad_thumbnail, "thumbnail")];
let bad_references = vrm.check_metadata_fields(with_metadata({*: meta, references:[]})) ^ {^.message}
let valid_options = vrm.check_metadata_fields(with_metadata({*: meta, references:["source"],
    commercialUsage:"corporation", allowRedistribution:true}))^;
[contains(bad_references, "references"), valid_options];
let edited_permissions = vrm.edit_metadata(fixture, {commercialUsage:"personalProfit", allowRedistribution:false})^
let rejected_permissions = vrm.edit_metadata(fixture, {commercialUsage:"invalid"}) ^ {^.message};
[(vrm.describe(edited_permissions)^).metadata.commercialUsage,
    (vrm.describe(edited_permissions)^).metadata.allowRedistribution, contains(rejected_permissions, "permission")];
let bones = original.humanoid.humanBones
let with_unknown = with_bones({*: bones, extras:{note:"retained"}})
let unknown_roles = vrm.humanoid_nodes(with_unknown)^;
[len(unknown_roles), with_unknown.json.extensions.VRMC_vrm.humanoid.humanBones.extras.note];
let missing_bone = vrm.humanoid_nodes(with_bones({*: bones, hips:null})) ^ {^.message}
let bad_index = vrm.humanoid_nodes(with_bones({*: bones, hips:{node:99}})) ^ {^.message}
let duplicate = vrm.humanoid_nodes(with_bones({*: bones, head:{node:0}})) ^ {^.message};
[contains(missing_bone, "required humanoid"), contains(bad_index, "invalid node index"),
    contains(duplicate, "distinct nodes")];
let avatar_path = "test/scene3d/assets/vrm/avatar.vrm"
let avatar_bytes = input(avatar_path, 'binary')^
let avatar = vrm.preview_core(avatar_bytes, {id:"avatar"})^
let avatar_from_path = vrm.preview_core(avatar_path, {id:"avatar"})^;
[name(avatar), avatar.id, avatar == avatar_from_path,
    (vrm.describe(vrm.parse_document(avatar_bytes)^)^).metadata.name];
let opened = vrm.load(avatar_bytes, {id:"avatar"})^
let hip_bindings = opened.bindings.hips;
[opened.humanoid.hips, len(hip_bindings) >= 2,
    any([for (binding in hip_bindings) binding.kind == 'bone']),
    any([for (binding in hip_bindings) binding.kind == 'group']), opened.scene == avatar];
// Existing image indices can be selected without rewriting shared image payloads.
let thumbnail_edit = vrm.edit_metadata(opened.document,{thumbnailImage:0})^
let thumbnail_saved = vrm.parse_document(vrm.write_document(thumbnail_edit)^)^
let invalid_thumbnail_edit = vrm.edit_metadata(opened.document,{thumbnailImage:1}) ^ {^.message};
[thumbnail_saved.json.extensions.VRMC_vrm.meta.thumbnailImage == 0,
 content(thumbnail_saved)[0].data == content(opened.document)[0].data,
 contains(invalid_thumbnail_edit,"thumbnail")];
let mesh_nodes = [for (i in 0 to len(opened.document.json.nodes)^ - 1
    where opened.document.json.nodes[i].mesh != null) i]
let mesh_bindings = vrm.node_bindings(opened, mesh_nodes[0])^
let invalid_binding = vrm.node_bindings(opened, -1) ^ {^.message};
[any([for (binding in mesh_bindings) binding.kind == 'mesh' and binding.primitive == 0]),
    contains(invalid_binding, "node index")];
let page = viewer.render_vrm_document_file(avatar_path)^;
[name(page), contains(format(page, 'html')^, "VRM · glTF core preview")];
let missing = vrm.describe(<'glb-document' json:{asset:{version:"2.0"}}>) ^ {^.message};
let unsupported = vrm.describe(<'glb-document' json:{extensions:{VRMC_vrm:{specVersion:"2.0"}}}>) ^ {^.message};
let non_vrm = vrm.read_document("test/scene3d/assets/viewer.glb") ^ {^.message};
[contains(missing, "missing VRMC_vrm"), contains(unsupported, "expected VRM 1.0"),
    contains(non_vrm, "missing VRMC_vrm")]
;
let original_avatar = opened.document.json.extensions.VRMC_vrm
fn expression_avatar(expressions) map => {*: opened, document:<'glb-document' json:{*: opened.document.json,
    extensions:{*: opened.document.json.extensions, VRMC_vrm:{*: original_avatar, expressions:expressions}}}>}
let expression_spec = {preset:{happy:{overrideBlink:"blend", morphTargetBinds:[{node:mesh_nodes[0],index:0,weight:0.8}]},
    blink:{isBinary:true, morphTargetBinds:[{node:mesh_nodes[0],index:1,weight:1.0}]}}}
let with_expressions = expression_avatar(expression_spec)
let blended = vrm.expression_morphs(with_expressions, {happy:0.5, blink:1})^
let blinking = vrm.expression_morphs(with_expressions, {happy:0, blink:1})^
let clamped = vrm.expression_morphs(with_expressions, {happy:2, blink:1})^;
[len(blended), blended[0].weights, blinking[0].weights, clamped[0].weights];
let invalid_expression = expression_avatar({preset:{happy:{morphTargetBinds:[{node:mesh_nodes[0],index:10,weight:1}]}}})
let invalid_target = vrm.expression_morphs(invalid_expression, {happy:1}) ^ {^.message}
let unsupported_expression = expression_avatar({preset:{happy:{materialColorBinds:[{}]}}})
let unsupported_binding = vrm.expression_morphs(unsupported_expression, {happy:1}) ^ {^.message}
let unknown_expression = vrm.expression_morphs(with_expressions, {unknown:1}) ^ {^.message};
[contains(invalid_target, "not represented"), contains(unsupported_binding, "unsupported"), contains(unknown_expression, "unknown")]
;
let fixture_expression = vrm.expression_morphs(opened, {happy:0.5, blink:1})^
let bad_weight = vrm.expression_morphs(with_expressions, {happy:null}) ^ {^.message}
let invalid_override = expression_avatar({preset:{blink:{overrideBlink:"block"}}})
let same_category = vrm.expression_morphs(invalid_override, {blink:1}) ^ {^.message};
[fixture_expression[0].weights, contains(bad_weight, "weight"), contains(same_category, "own category")]
;
let valid_hierarchy = vrm.check_humanoid_hierarchy(opened.document)^
let invalid_hierarchy = vrm.check_humanoid_hierarchy(fixture) ^ {^.message}
let avatar_roles = original_avatar.humanoid.humanBones
let swapped = {*: avatar_roles, head:avatar_roles.leftHand, leftHand:avatar_roles.head}
let swapped_document = <'glb-document' json:{*: opened.document.json,
    extensions:{*: opened.document.json.extensions, VRMC_vrm:{*: original_avatar, humanoid:{humanBones:swapped}}}}>
let bad_ancestry = vrm.check_humanoid_hierarchy(swapped_document) ^ {^.message}
let no_chest = {*: avatar_roles, upperChest:{node:mesh_nodes[0]}}
let missing_parent_document = <'glb-document' json:{*: opened.document.json,
    extensions:{*: opened.document.json.extensions, VRMC_vrm:{*: original_avatar, humanoid:{humanBones:no_chest}}}}>
let bad_parent = vrm.check_humanoid_hierarchy(missing_parent_document) ^ {^.message};
[valid_hierarchy, contains(invalid_hierarchy, "ancestry"), contains(bad_ancestry, "ancestry"), contains(bad_parent, "requires its parent")]
;
let source_nodes = opened.document.json.nodes
let spine_index = avatar_roles.spine.node
let head_index = avatar_roles.head.node
let intermediary = len(source_nodes)^
let revised_nodes = [*[for (i in 0 to len(source_nodes)^ - 1)
    if (i == spine_index) {*: source_nodes[i], children:[for (child in source_nodes[i].children)
        if (child == head_index) intermediary else child]} else source_nodes[i]], {children:[head_index]}]
let intermediary_doc = <'glb-document' json:{*: opened.document.json, nodes:revised_nodes}, *content(opened.document)>
let duplicate_nodes = [for (i in 0 to len(source_nodes)^ - 1)
    if (i == avatar_roles.leftHand.node) {*: source_nodes[i], children:[head_index]} else source_nodes[i]]
let duplicate_doc = <'glb-document' json:{*: opened.document.json, nodes:duplicate_nodes}>
let duplicate_parent = vrm.check_humanoid_hierarchy(duplicate_doc) ^ {^.message};
[vrm.check_humanoid_hierarchy(intermediary_doc)^, contains(duplicate_parent, "multiple parents")]
;
let scaled_nodes = [for (i in 0 to len(source_nodes)^ - 1)
    if (i == head_index) {*: source_nodes[i], scale:[1,0,1]} else source_nodes[i]]
let scaled_doc = <'glb-document' json:{*: opened.document.json, nodes:scaled_nodes}>
let invalid_scale = vrm.check_humanoid_hierarchy(scaled_doc) ^ {^.message};
contains(invalid_scale, "scale must be positive")
;
fn with_annotations(entries) map => {*:opened, document:<'glb-document' json:{*: opened.document.json,
    extensions:{*: opened.document.json.extensions, VRMC_vrm:{*: original_avatar, firstPerson:{meshAnnotations:entries}}}}> }
let annotated = with_annotations([for (i in mesh_nodes) {node:i, type:"thirdPersonOnly"}])
let first = vrm.first_person_visibility(annotated, "first")^
let third = vrm.first_person_visibility(annotated, "third")^
let unclassified = vrm.first_person_visibility(opened, "first")^
let bad_annotations = with_annotations([{node:mesh_nodes[0],type:"invalid"}])
let invalid_annotation = vrm.first_person_visibility(bad_annotations, "third") ^ {^.message}
let duplicate_annotations = with_annotations([{node:mesh_nodes[0],type:"both"},{node:mesh_nodes[0],type:"both"}])
let duplicated_annotation = vrm.first_person_visibility(duplicate_annotations, "third") ^ {^.message};
[len(first), all([for (entry in first) entry.visible == false]), all([for (entry in third) entry.visible]),
    all([for (entry in unclassified) entry.visible]), contains(invalid_annotation, "invalid"), contains(duplicated_annotation, "duplicate")]
;
let mixed_visibility = with_annotations([{node:mesh_nodes[0],type:"firstPersonOnly"},
    {node:mesh_nodes[1],type:"thirdPersonOnly"}, {node:mesh_nodes[2],type:"both"}]);
[[for (entry in vrm.first_person_visibility(mixed_visibility, "first")^) entry.visible],
 [for (entry in vrm.first_person_visibility(mixed_visibility, "third")^) entry.visible],
 all([for (entry in vrm.first_person_visibility(opened, "third")^) entry.visible])]
;
let role_edit = vrm.edit_humanoid_nodes(intermediary_doc, {head:intermediary})^
let roles_after_edit = vrm.humanoid_nodes(role_edit)^
let bad_role_edit = vrm.edit_humanoid_nodes(opened.document, {head:avatar_roles.leftHand.node}) ^ {^.message}
let bad_role_name = vrm.edit_humanoid_nodes(opened.document, {unknown:0}) ^ {^.message}
let bad_role_parent = vrm.edit_humanoid_nodes(opened.document, {upperChest:mesh_nodes[0]}) ^ {^.message}
let role_roundtrip = vrm.parse_document(glb.write_document(role_edit)^)^;
[roles_after_edit.head, (vrm.humanoid_nodes(intermediary_doc)^).head,
    (vrm.humanoid_nodes(role_roundtrip)^).head, contains(bad_role_edit, "distinct"),
    contains(bad_role_name, "known roles"), contains(bad_role_parent, "requires its parent")]
;
fn with_head_matrix(matrix) element^ => <'glb-document' json:{*: opened.document.json,
    nodes:[for (i in 0 to len(source_nodes)^ - 1) if (i == head_index)
        {*:map([for (key,value in source_nodes[i] where not contains(["translation","rotation","scale"], string(key)^)^)
            (string(key),value)]), matrix:matrix} else source_nodes[i]]}>
let positive = [2,0,0,0, 0,3,0,0, 0,0,4,0, 0,0,0,1]
let reflected = [-2,0,0,0, 0,3,0,0, 0,0,4,0, 0,0,0,1]
let degenerate = [0,0,0,0, 0,3,0,0, 0,0,4,0, 0,0,0,1]
let shear = [1,0,0,0, 0.5,1,0,0, 0,0,1,0, 0,0,0,1]
let reflected_error = vrm.check_humanoid_hierarchy(with_head_matrix(reflected)^) ^ {^.message}
let degenerate_error = vrm.check_humanoid_hierarchy(with_head_matrix(degenerate)^) ^ {^.message}
let shear_error = vrm.check_humanoid_hierarchy(with_head_matrix(shear)^) ^ {^.message};
[vrm.check_humanoid_hierarchy(with_head_matrix(positive)^)^, contains(reflected_error,"matrix"),
    contains(degenerate_error,"matrix"), contains(shear_error,"matrix")]
;
let mixed_nodes = [for (i in 0 to len(source_nodes)^ - 1)
    if (i == head_index) {*:source_nodes[i],matrix:positive} else source_nodes[i]]
let mixed_transform_doc = <'glb-document' json:{*:opened.document.json,nodes:mixed_nodes}>
let mixed_transform = vrm.check_humanoid_hierarchy(mixed_transform_doc) ^ {^.message};
contains(mixed_transform, "matrix")
;
let external_path = "test/scene3d/assets/vrm/avatar-external.vrm"
let external_bytes = input(external_path, 'binary')^
let external_avatar = vrm.load(external_path, {id:"avatar"})^
let external_with_base = vrm.load(external_bytes, {id:"avatar", 'source-uri':external_path})^
let missing_base = vrm.load(external_bytes) ^ {^.message}
let wrong_base = vrm.load(external_bytes, {'source-uri':"test/scene3d/assets/missing/avatar.vrm"}) ^ {^.message};
[external_avatar.scene == opened.scene, external_with_base.scene == opened.scene,
    external_avatar.document.json.buffers[0].uri, contains(missing_base, "source URI"), contains(wrong_base, "dependency could not be loaded")]
;
let image_path = "test/scene3d/assets/vrm/avatar-external-image.vrm"
let image_avatar = vrm.load(image_path, {id:"avatar"})^
let images = [for (node in model.nodes(image_avatar.scene)^ where name(node)^ == 'texture') node];
[image_avatar.document.json.images[0].uri, any([for (texture in images) ends_with(texture.src, "/avatar-external.png")])]
;
let gaze_config = {type:"expression", rangeMapHorizontalOuter:{inputMaxValue:60,outputScale:0.8},
    rangeMapVerticalUp:{inputMaxValue:30,outputScale:0.6}, rangeMapVerticalDown:{inputMaxValue:45,outputScale:0.9}}
let gaze_expressions = {preset:{happy:{overrideLookAt:"blend",morphTargetBinds:[{node:mesh_nodes[0],index:1,weight:1}]},
    lookLeft:{morphTargetBinds:[{node:mesh_nodes[0],index:0,weight:1}]},
    lookUp:{morphTargetBinds:[{node:mesh_nodes[0],index:0,weight:1}]}}}
fn with_gaze(config, expressions) map => {*:opened, document:<'glb-document' json:{*:opened.document.json,
    extensions:{*:opened.document.json.extensions,VRMC_vrm:{*:original_avatar,lookAt:config,expressions:expressions}}}>}
let gazing = with_gaze(gaze_config,gaze_expressions)
let gaze = vrm.look_at_expression_weights(gazing.document,30,-15)^
let reverse_gaze = vrm.look_at_expression_weights(gazing.document,-90,45)^
let driven = vrm.look_at_morphs(gazing,{happy:0.5},30,-15)^;
[[gaze.lookLeft,gaze.lookRight,gaze.lookUp,gaze.lookDown],
    [reverse_gaze.lookLeft,reverse_gaze.lookRight,reverse_gaze.lookUp,reverse_gaze.lookDown],
    abs(driven[0].weights[0]-0.35) < 0.000001, driven[0].weights[1] == 0.5];
let zero_gaze = with_gaze({type:"expression",rangeMapHorizontalOuter:{inputMaxValue:0,outputScale:0.8}},gaze_expressions)
let zero_center = vrm.look_at_expression_weights(zero_gaze.document,0,0)^
let zero_side = vrm.look_at_expression_weights(zero_gaze.document,0.1,0)^
let bad_gaze = with_gaze({type:"expression",rangeMapVerticalUp:{inputMaxValue:-1}},gaze_expressions)
let bad_range = vrm.look_at_expression_weights(bad_gaze.document,0,0) ^ {^.message}
let bone_gaze = with_gaze({type:"bone"},gaze_expressions)
let wrong_type = vrm.look_at_expression_weights(bone_gaze.document,0,0) ^ {^.message};
[zero_center.lookLeft,zero_side.lookLeft,contains(bad_range,"invalid range"),contains(wrong_type,"expression look-at")]
;
let extended_metadata = with_metadata({*:meta, extensions:{VENDOR_meta:{note:"opaque"}}})
let meta_extension_error = vrm.edit_metadata(extended_metadata,{name:"No"}) ^ {^.message}
let extended_humanoid = <'glb-document' json:{*:opened.document.json,
    extensions:{*:opened.document.json.extensions,VRMC_vrm:{*:original_avatar,
        humanoid:{*:original_avatar.humanoid, extensions:{VENDOR_humanoid:{note:"opaque"}}}}}}>
let humanoid_extension_error = vrm.edit_humanoid_nodes(extended_humanoid,{head:head_index}) ^ {^.message};
[contains(meta_extension_error,"extended metadata"),contains(humanoid_extension_error,"extended humanoid")]
;
let head_avatar = vrm.load("test/scene3d/assets/vrm/avatar-head-skin.vrm",{id:"avatar"})^
let head_first = vrm.first_person_visibility(head_avatar,"first")^
let head_third = vrm.first_person_visibility(head_avatar,"third")^
let masked = [for (entry in head_first where entry.indices != null) entry][0]
let restored = [for (entry in head_third where entry.indices != null) entry][0];
[masked.visible, masked.indices, restored.indices]
;
let all_head = vrm.load("test/scene3d/assets/vrm/avatar-all-head.vrm",{id:"avatar"})^
let all_head_first = [for (entry in vrm.first_person_visibility(all_head,"first")^ where entry.indices != null) entry][0]
let all_head_third = [for (entry in vrm.first_person_visibility(all_head,"third")^ where entry.indices != null) entry][0];
[all_head_first.visible,all_head_third.visible,all_head_first.indices == all_head_third.indices]
;
let gaze_space = transform.compose([3,2,1], [0,0.7071067811865476,0,0.7071067811865476], [1,1,1])^
let gaze_target = transform.point(gaze_space,[1,-1,1])^
let target_angles = vrm.look_at_target_angles(gaze_space,gaze_target)^
let target_driven = vrm.look_at_target_morphs(gazing,{happy:0.5},gaze_space,gaze_target)^
let origin = transform.point(gaze_space,[0,0,0])^
let coincident = vrm.look_at_target_angles(gaze_space,origin) ^ {^.message};
[abs(target_angles.yaw - 45) < 0.00001, abs(target_angles.pitch - 35.264389682754654) < 0.00001,
    abs(target_driven[0].weights[0] - 0.3) < 0.00001, contains(coincident,"coincides")]
;
let saved_vrm = vrm.write_document(vrm.edit_metadata(opened.document,{name:"Edited Avatar"})^)^
let reloaded_vrm = vrm.parse_document(saved_vrm)^
let invalid_vrm_write = vrm.write_document(with_metadata({*:meta,licenseUrl:"invalid"})) ^ {^.message};
[(vrm.describe(reloaded_vrm)^).metadata.name == "Edited Avatar",
 vrm.check_humanoid_hierarchy(reloaded_vrm)^,
 content(reloaded_vrm)[0].data == content(opened.document)[0].data,
 contains(invalid_vrm_write,"license")]
;
let external_source = "test/scene3d/assets/vrm/avatar-external.vrm"
let external_document = vrm.read_document(external_source)^
let embedded_vrm = vrm.write_document(external_document,{'embed-core':true,'source-uri':external_source})^
let standalone = vrm.load(embedded_vrm,{id:"standalone"})^
let invalid_options = vrm.write_document(opened.document,{'embed-core':"yes"}) ^ {^.message};
[starts_with(standalone.document.json.buffers[0].uri,"data:application/octet-stream;base64,"),
 standalone.humanoid.hips == opened.humanoid.hips,
 external_document.json.buffers[0].uri == "avatar-external.bin",contains(invalid_options,"options")]
;
let annotated_doc = vrm.edit_first_person_annotations(opened.document,
    [{node:mesh_nodes[0],type:"firstPersonOnly",extras:{marker:"kept"}},{node:mesh_nodes[1],type:"both"}])^
let changed_doc = vrm.edit_first_person_annotations(annotated_doc,[{node:mesh_nodes[0],type:"thirdPersonOnly"}])^
let saved_annotations = vrm.parse_document(vrm.write_document(changed_doc)^)^
let annotations = saved_annotations.json.extensions.VRMC_vrm.firstPerson.meshAnnotations
let invalid_first = vrm.edit_first_person_annotations(changed_doc,[{node:999,type:"both"}]) ^ {^.message}
let duplicate_first = vrm.edit_first_person_annotations(changed_doc,
    [{node:mesh_nodes[0],type:"both"},{node:mesh_nodes[0],type:"auto"}]) ^ {^.message}
let extended_first = vrm.edit_first_person_annotations(changed_doc,
    [{node:mesh_nodes[0],type:"both",extensions:{EXAMPLE:{}}}]) ^ {^.message};
[len(annotations) == 2,annotations[0].type == "thirdPersonOnly",annotations[0].extras.marker == "kept",
 annotations[1].type == "both",contains(invalid_first,"invalid mesh"),contains(duplicate_first,"duplicate"),
 contains(extended_first,"extension bindings"),annotated_doc.json.extensions.VRMC_vrm.firstPerson.meshAnnotations[0].type == "firstPersonOnly"]
;
let look_doc = vrm.edit_look_at(opened.document,{type:"expression",offsetFromHeadBone:[0,0.1,0],
    rangeMapHorizontalOuter:{inputMaxValue:60,outputScale:0.8}})^
let look_change = vrm.edit_look_at(look_doc,{rangeMapHorizontalOuter:{outputScale:0.6}})^
let look_saved = vrm.parse_document(vrm.write_document(look_change)^)^
let saved_look = look_saved.json.extensions.VRMC_vrm.lookAt
let invalid_look = vrm.edit_look_at(look_doc,{rangeMapHorizontalOuter:{inputMaxValue:181}}) ^ {^.message}
let invalid_look_type = vrm.edit_look_at(look_doc,{type:"invalid"}) ^ {^.message}
let invalid_look_edit = vrm.edit_look_at(look_doc,{rangeMapVerticalUp:{extensions:{EXAMPLE:{}}}}) ^ {^.message};
[saved_look.type == "expression",saved_look.offsetFromHeadBone == [0,0.1,0],
 saved_look.rangeMapHorizontalOuter.inputMaxValue == 60,saved_look.rangeMapHorizontalOuter.outputScale == 0.6,
 look_doc.json.extensions.VRMC_vrm.lookAt.rangeMapHorizontalOuter.outputScale == 0.8,
 contains(invalid_look,"range map"),contains(invalid_look_type,"invalid"),contains(invalid_look_edit,"unsupported")]
;
let edited_expression = vrm.edit_expression_settings(opened,"preset","happy",{isBinary:true,overrideBlink:"block"})^
let expression_roundtrip = vrm.parse_document(vrm.write_document(edited_expression)^)^
let edited_happy = expression_roundtrip.json.extensions.VRMC_vrm.expressions.preset.happy
let expression_preview = vrm.expression_morphs({*:opened,document:edited_expression},{happy:0.7,blink:1})^
let invalid_expression_setting = vrm.edit_expression_settings(opened,"preset","happy",{overrideBlink:"invalid"}) ^ {^.message}
let invalid_expression_key = vrm.edit_expression_settings(opened,"preset","happy",{name:"other"}) ^ {^.message}
let missing_expression = vrm.edit_expression_settings(opened,"custom","missing",{isBinary:true}) ^ {^.message};
[edited_happy.isBinary,edited_happy.overrideBlink == "block",edited_happy.morphTargetBinds[0].weight == 0.8,
 expression_preview[0].weights[0] == 0.8,expression_preview[0].weights[1] == 0,
 opened.document.json.extensions.VRMC_vrm.expressions.preset.happy.isBinary == null,
 contains(invalid_expression_setting,"override"),contains(invalid_expression_key,"unsupported"),contains(missing_expression,"existing")]
;
let changed_weight = vrm.edit_expression_morph_weights(opened,"preset","happy",[{binding:0,weight:0.3}])^
let weight_roundtrip = vrm.parse_document(vrm.write_document(changed_weight)^)^
let weight_preview = vrm.expression_morphs({*:opened,document:changed_weight},{happy:1})^
let bad_morph_weight_edit = vrm.edit_expression_morph_weights(opened,"preset","happy",[{binding:0,weight:1.5}]) ^ {^.message}
let bad_binding = vrm.edit_expression_morph_weights(opened,"preset","happy",[{binding:10,weight:0.3}]) ^ {^.message}
let duplicate_weight = vrm.edit_expression_morph_weights(opened,"preset","happy",
    [{binding:0,weight:0.2},{binding:0,weight:0.3}]) ^ {^.message};
[weight_roundtrip.json.extensions.VRMC_vrm.expressions.preset.happy.morphTargetBinds[0].weight == 0.3,
 weight_preview[0].weights[0] == 0.3,opened.document.json.extensions.VRMC_vrm.expressions.preset.happy.morphTargetBinds[0].weight == 0.8,
 contains(bad_morph_weight_edit,"invalid"),contains(bad_binding,"invalid"),contains(duplicate_weight,"duplicate")]
;
fn expression_source(spec) element^ {
    let json = opened.document.json, extensions = json.extensions, avatar = extensions.VRMC_vrm;
    glb.replace_json(opened.document,{*:json,extensions:{*:extensions,VRMC_vrm:{*:avatar,
        expressions:{preset:{happy:spec},extras:{retained:true}}}}})^
}
let invalid_morph_export = vrm.write_document(expression_source({morphTargetBinds:[{node:999,index:0,weight:1}]})^) ^ {^.message}
let invalid_mesh_export = vrm.write_document(expression_source({morphTargetBinds:[{node:2,index:0,weight:1}]})^) ^ {^.message}
let invalid_target_export = vrm.write_document(expression_source({morphTargetBinds:[{node:mesh_nodes[0],index:999,weight:1}]})^) ^ {^.message}
let invalid_material_export = vrm.write_document(expression_source({materialColorBinds:[{material:999,type:"color",targetValue:[1,1,1,1]}]})^) ^ {^.message}
let invalid_texture_export = vrm.write_document(expression_source({textureTransformBinds:[{material:0,scale:[1]}]})^) ^ {^.message}
let empty_binds_export = vrm.write_document(expression_source({morphTargetBinds:[]})^) ^ {^.message}
let retained_rim = expression_source({materialColorBinds:[{material:0,type:"rimColor",targetValue:[1,1,1,1],
    extensions:{EXAMPLE:{opaque:true}}}]})^
let reopened_rim = vrm.parse_document(vrm.write_document(retained_rim)^)^;
[contains(invalid_morph_export,"morph binding"),contains(invalid_mesh_export,"no mesh"),
 contains(invalid_target_export,"every primitive"),contains(invalid_material_export,"material binding index"),
 contains(invalid_texture_export,"texture transform"),contains(empty_binds_export,"morphTargetBinds"),
 reopened_rim.json.extensions.VRMC_vrm.expressions.extras.retained,
 reopened_rim.json.extensions.VRMC_vrm.expressions.preset.happy.materialColorBinds[0].extensions.EXAMPLE.opaque]
;
let first_json = opened.document.json
let first_avatar = first_json.extensions.VRMC_vrm
let invalid_first_source = glb.replace_json(opened.document,{*:first_json,extensions:{*:first_json.extensions,
    VRMC_vrm:{*:first_avatar,firstPerson:{meshAnnotations:[{node:999,type:"both"}]}}}})^
let invalid_first_export = vrm.write_document(invalid_first_source) ^ {^.message}
let extended_first_source = glb.replace_json(opened.document,{*:first_json,extensions:{*:first_json.extensions,
    VRMC_vrm:{*:first_avatar,firstPerson:{extensions:{EXAMPLE:{opaque:true}},
        meshAnnotations:[{node:mesh_nodes[0],type:"both",extensions:{EXAMPLE:{keep:true}}}]}}}})^
let extended_first_saved = vrm.parse_document(vrm.write_document(extended_first_source)^)^;
[contains(invalid_first_export,"invalid mesh annotation"),
 extended_first_saved.json.extensions.VRMC_vrm.firstPerson.extensions.EXAMPLE.opaque,
 extended_first_saved.json.extensions.VRMC_vrm.firstPerson.meshAnnotations[0].extensions.EXAMPLE.keep]
;
let invalid_look_source = glb.replace_json(opened.document,{*:first_json,extensions:{*:first_json.extensions,
    VRMC_vrm:{*:first_avatar,lookAt:{type:"expression",rangeMapHorizontalOuter:{inputMaxValue:181}}}}})^
let invalid_look_source_export = vrm.write_document(invalid_look_source) ^ {^.message}
let null_look_source = glb.replace_json(opened.document,{*:first_json,extensions:{*:first_json.extensions,
    VRMC_vrm:{*:first_avatar,lookAt:{type:null}}}})^
let null_look_export = vrm.write_document(null_look_source) ^ {^.message}
let extended_look_source = glb.replace_json(opened.document,{*:first_json,extensions:{*:first_json.extensions,
    VRMC_vrm:{*:first_avatar,lookAt:{extensions:{EXAMPLE:{keep:true}},
        rangeMapHorizontalOuter:{outputScale:1,extensions:{EXAMPLE:{keep:true}}}}}}})^
let extended_look_saved = vrm.parse_document(vrm.write_document(extended_look_source)^)^;
[contains(invalid_look_source_export,"range map"),contains(null_look_export,"source settings"),
 extended_look_saved.json.extensions.VRMC_vrm.lookAt.extensions.EXAMPLE.keep,
 extended_look_saved.json.extensions.VRMC_vrm.lookAt.rangeMapHorizontalOuter.extensions.EXAMPLE.keep]
