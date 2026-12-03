// D9.3.4: VRM 0.0 metadata and source bone roles stay versioned on edit and export.
import glb: lambda.scene.glb
import v0: lambda.scene.vrm.v0
import model: lambda.scene.model
import legacy_material: lambda.scene.vrm.v0_material
import legacy_motion: lambda.scene.vrm.v0_animation
import vrma: lambda.scene.vrm.animation

let path = "test/scene3d/assets/vrm/avatar-v0.vrm"
let original = v0.read_document(path)^
let details = v0.describe(original)^
let roles = v0.humanoid_nodes(original)^
let bytes = v0.write_document(original)^
let reopened = v0.parse_document(bytes)^;
[details.version == "0.0",details.metadata.title == "Lambda Legacy Fixture",details.metadata.author == "Lambda",
 details.metadata.licenseName == "CC0",roles.hips == 2,roles.spine == 3,roles.head == 14,
 reopened.json.extensions.VRM == original.json.extensions.VRM,content(reopened)^ == content(original)^]
;
let edited = v0.edit_metadata(original,{title:"Edited Legacy",author:"Another Author",licenseName:"CC_BY"})^
let roundtrip = v0.parse_document(v0.write_document(edited)^)^
let metadata = v0.describe(roundtrip)^.metadata;
[metadata.title == "Edited Legacy",metadata.author == "Another Author",metadata.licenseName == "CC_BY",
 v0.describe(original)^.metadata.title == "Lambda Legacy Fixture",content(roundtrip)^ == content(original)^]
;
let invalid_license = v0.edit_metadata(original,{licenseName:"invalid"}) ^ {^.message}
let invalid_field = v0.edit_metadata(original,{name:"incorrect 1.0 field"}) ^ {^.message}
let invalid_texture = v0.edit_metadata(original,{texture:999}) ^ {^.message}
let invalid_null = v0.edit_metadata(original,{title:null}) ^ {^.message}
let extensions = original.json.extensions
let bad_version = glb.replace_json(original,{*:original.json,extensions:{VRM:{*:extensions.VRM,specVersion:"1.0"}}})^
let invalid_version = v0.describe(bad_version) ^ {^.message}
let bones = extensions.VRM.humanoid.humanBones
let duplicate = glb.replace_json(original,{*:original.json,extensions:{VRM:{*:extensions.VRM,
    humanoid:{humanBones:[*bones,bones[0]]}}}})^
let invalid_bone = v0.humanoid_nodes(duplicate) ^ {^.message};
[contains(invalid_license,"metadata"),contains(invalid_field,"unsupported"),contains(invalid_texture,"metadata"),
 contains(invalid_version,"0.0"),contains(invalid_bone,"duplicate"),contains(invalid_null,"metadata")]
;
let thumb_doc = glb.replace_json(original,{*:original.json,extensions:{VRM:{*:extensions.VRM,
    humanoid:{humanBones:[*bones,{bone:"leftThumbIntermediate",node:0}]}}}})^
let thumb = v0.humanoid_nodes(thumb_doc)^;
[thumb.leftThumbIntermediate == 0,thumb.leftThumbMetacarpal == null]
;
let loaded = v0.load(path,{id:"legacy"})^
let oriented = v0.load(path,{id:"legacy",transform:{quaternion:[0,1,0,0]}})^
let scene_nodes = model.nodes(loaded.scene)^
let clips = [for (node in scene_nodes where name(node)^ == 'animation-clip') node];
[loaded.humanoid.hips == 2,loaded.document.json.extensions.VRM.meta.title == "Lambda Legacy Fixture",
 len(clips) == 1,clips[0].duration > 0,oriented.scene.quaternion == [0,1,0,0]]
;
let external_path = "test/scene3d/assets/vrm/avatar-v0-external.vrm"
let external = v0.read_document(external_path)^
let embedded = v0.parse_document(v0.write_document(external,{'embed-core':true,'source-uri':external_path})^)^
let invalid_options = v0.write_document(original,{'embed-core':"yes"}) ^ {^.message};
[starts_with(embedded.json.buffers[0].uri,"data:")^,external.json.buffers[0].uri == "avatar-external.bin",
 embedded.json.extensions.VRM == external.json.extensions.VRM,contains(invalid_options,"write options")]
;
let legacy_toon = v0.load("test/scene3d/assets/vrm/avatar-v0-mtoon.vrm",{id:"legacy"})^
let projected_nodes = model.nodes(legacy_toon.scene)^
let toon_material = [for (node in projected_nodes where name(node)^ == 'material' and node.mtoon == true) node][0]
let toon_texture = [for (node in projected_nodes where name(node)^ == 'texture' and node.id == toon_material["mtoon-shade-texture"]) node][0];
[toon_material["mtoon-shade"] == "#3066cd",abs(toon_material["mtoon-shift"] + 0.28) < 0.000001,
 abs(toon_material["mtoon-toony"] - 0.92) < 0.000001,
 toon_texture["gltf-uv-offset"] == [0.25,0.4],toon_texture["gltf-uv-scale"] == [0.5,0.5],
 legacy_toon.document.json.extensions.VRM.materialProperties[0].shader == "VRM/MToon"]
;
let toon_json = legacy_toon.document.json
let toon_ext = toon_json.extensions.VRM
let toon_property = toon_ext.materialProperties[0]
fn bad_toon(floats) element^ => glb.replace_json(legacy_toon.document,{*:toon_json,
    extensions:{VRM:{*:toon_ext,materialProperties:[{*:toon_property,floatProperties:floats},
        *slice(toon_ext.materialProperties,1,len(toon_ext.materialProperties)^)^]}}})^
let bad_toony = legacy_material.project(bad_toon({*:toon_property.floatProperties,'_ShadeToony':1.5})^) ^ {^.message}
let bad_cull = legacy_material.project(bad_toon({*:toon_property.floatProperties,'_CullMode':1})^) ^ {^.message};
[contains(bad_toony,"unsupported"),contains(bad_cull,"unsupported")]
;
let rim_property = {*:toon_property,
    floatProperties:{*:toon_property.floatProperties,'_RimLightingMix':0.25,'_RimFresnelPower':3,'_RimLift':0.1},
    vectorProperties:{*:toon_property.vectorProperties,'_RimColor':[0.5,0.25,0,1]},
    textureProperties:{*:toon_property.textureProperties,'_RimTexture':0,'_SphereAdd':0}}
let rim_source = glb.replace_json(legacy_toon.document,{*:toon_json,
    extensions:{VRM:{*:toon_ext,materialProperties:[rim_property]}}})^
let rim_projected = (legacy_material.project(rim_source)^).document.json.materials[0].extensions.VRMC_materials_mtoon
let invalid_rim = legacy_material.project(bad_toon({*:toon_property.floatProperties,'_RimFresnelPower':-1})^) ^ {^.message};
[abs(rim_projected.parametricRimColorFactor[0]-0.5**2.2)<0.000001,
 rim_projected.rimLightingMixFactor==0.25,rim_projected.parametricRimFresnelPowerFactor==3,
 rim_projected.parametricRimLiftFactor==0.1,rim_projected.rimMultiplyTexture.index==0,
 rim_projected.matcapTexture.index==0,contains(invalid_rim,"unsupported")]
;
let outline_property = {*:toon_property,
    floatProperties:{*:toon_property.floatProperties,'_OutlineWidthMode':2,'_OutlineWidth':3,
        '_OutlineColorMode':1,'_OutlineLightingMix':0.25,'_UvAnimScrollX':0.2,'_UvAnimScrollY':0.3,'_UvAnimRotation':0.4},
    vectorProperties:{*:toon_property.vectorProperties,'_OutlineColor':[0.5,0,0,1]},
    textureProperties:{*:toon_property.textureProperties,'_OutlineWidthTexture':0,'_UvAnimMaskTexture':0}}
let outline_source = glb.replace_json(legacy_toon.document,{*:toon_json,
    extensions:{VRM:{*:toon_ext,materialProperties:[outline_property]}}})^
let outline_projected = (legacy_material.project(outline_source)^).document.json.materials[0].extensions.VRMC_materials_mtoon;
[outline_projected.outlineWidthMode=="screenCoordinates",abs(outline_projected.outlineWidthFactor-0.03)<0.000001,
 abs(outline_projected.outlineColorFactor[0]-0.5**2.2)<0.000001,outline_projected.outlineLightingMixFactor==0.25,
 outline_projected.outlineWidthMultiplyTexture.index==0,outline_projected.uvAnimationMaskTexture.index==0,
 outline_projected.uvAnimationScrollXSpeedFactor==0.2,outline_projected.uvAnimationScrollYSpeedFactor== -0.3,
 outline_projected.uvAnimationRotationSpeedFactor==0.4]
;
let expressions = v0.expression_names(loaded.document)^
let weights = v0.expression_updates(loaded,{happy:0.5,blink:1})^
let morph = weights.morphs[0].weights;
[expressions == ["happy","blink"],len(weights.morphs) > 0,abs(morph[0]-0.4) < 0.000001,
 abs(morph[1]-1) < 0.000001]
;
let legacy_json = loaded.document.json
let legacy_ext = legacy_json.extensions.VRM
fn expression_document(groups) element^ => glb.replace_json(loaded.document,{*:legacy_json,
    extensions:{VRM:{*:legacy_ext,blendShapeMaster:{blendShapeGroups:groups}}}})^
let invalid_expression = v0.expression_names(expression_document([
    {name:"bad",presetName:"joy",binds:[{mesh:0,index:0,weight:101}]}])^) ^ {^.message}
let duplicate_expression = v0.expression_names(expression_document([
    {name:"joy",presetName:"joy"},{name:"happy",presetName:"unknown"}])^) ^ {^.message}
let unsupported_expression = v0.expression_names(expression_document([
    {name:"bad",materialValues:[{materialName:"m",propertyName:"_OutlineWidth",targetValue:[1,1,1,1]}]}])^) ^ {^.message};
[contains(invalid_expression,"binding"),contains(duplicate_expression,"duplicate"),contains(unsupported_expression,"unsupported")]
;
let legacy_mixed = v0.expression_updates(legacy_toon,{happy:0.5})^
let legacy_texture = legacy_mixed.textures[0].value;
[len(legacy_mixed.morphs) > 0,abs(legacy_mixed.morphs[0].weights[0]-0.4) < 0.000001,
 len(legacy_mixed.materials) == 1,legacy_mixed.materials[0].attribute == "mtoon-shade",
 legacy_mixed.materials[0].value == "#be4996",len(legacy_mixed.textures) == 2,
 abs(legacy_texture[0]-1.25) < 0.000001,abs(legacy_texture[4]-0.5) < 0.000001]
;
// Legacy rim expressions use the same retained material binding as VRM 1.0.
let legacy_toon_json = legacy_toon.document.json
let legacy_toon_vrm = legacy_toon_json.extensions.VRM
let legacy_groups = legacy_toon_vrm.blendShapeMaster.blendShapeGroups
let rim_group = {*:legacy_groups[0],materialValues:[*legacy_groups[0].materialValues,
    {materialName:"legacy-toon",propertyName:"_RimColor",targetValue:[0,1,0,1]}]}
let rim_document = glb.replace_json(legacy_toon.document,{*:legacy_toon_json,
    extensions:{*:legacy_toon_json.extensions,VRM:{*:legacy_toon_vrm,blendShapeMaster:{blendShapeGroups:[rim_group]}}}})^
let rim_updates = v0.expression_updates({*:legacy_toon,document:rim_document},{happy:1})^
let rim_colors = [for (entry in rim_updates.materials where entry.attribute=="mtoon-rim") entry];
[len(rim_colors)==1,rim_colors[0].value=="#00ff00"]
;
let motion = vrma.load("test/scene3d/assets/vrm/avatar-motion-v0.vrma")^
let motion_changes = legacy_motion.target_edits(motion,loaded,0,1)^
let hips_changes = [for (change in motion_changes where contains(change.id,"node-2")^ and change.attribute == "quaternion") change]
let motion_morphs = [for (change in motion_changes where change.attribute == "morph-weights") change]
let gaze_motion = vrma.load("test/scene3d/assets/vrm/avatar-motion.vrma")^
let unsupported_gaze = legacy_motion.target_edits(gaze_motion,loaded,0,1) ^ {^.message}
let rotated_nodes = [for (i,node in loaded.document.json.nodes) if (i == 2) {*:node,rotation:[0,0,0.1,0.994987437]} else node]
let rotated_document = glb.replace_json(loaded.document,{*:loaded.document.json,nodes:rotated_nodes})^
let rotated_changes = legacy_motion.target_edits(motion,{*:loaded,document:rotated_document},0,1)^
let rotated_hips = [for (change in rotated_changes where contains(change.id,"node-2")^ and change.attribute == "quaternion") change][0];
[len(hips_changes) >= 2,abs(hips_changes[0].value[2]+0.3894183338) < 0.000001,
 len(motion_morphs) > 0,abs(motion_morphs[0].value[0]-0.48) < 0.000001,contains(unsupported_gaze,"look-at"),
 abs(rotated_hips.value[2]-(-0.29536025194236276)) < 0.000001 and
 abs(rotated_hips.value[3]-0.9553859366554752) < 0.000001]
;
let gaze_target = v0.load("test/scene3d/assets/vrm/avatar-v0-gaze.vrm",{id:"gaze"})^
let yaw_motion = vrma.load("test/scene3d/assets/vrm/avatar-motion-gaze.vrma")^
let gaze_changes = legacy_motion.target_edits(yaw_motion,gaze_target,0,1)^
let gaze_morphs = [for (change in gaze_changes where change.attribute == "morph-weights") change]
let gaze_json = gaze_target.document.json
let gaze_vrm = gaze_json.extensions.VRM
let curved = glb.replace_json(gaze_target.document,{*:gaze_json,extensions:{VRM:{*:gaze_vrm,
    firstPerson:{*:gaze_vrm.firstPerson,lookAtHorizontalOuter:{curve:[0,0,1,0]}}}}})^
let unsupported_curve = legacy_motion.target_edits(yaw_motion,{*:gaze_target,document:curved},0,1) ^ {^.message};
[len(gaze_morphs) > 0,abs(gaze_morphs[0].value[0]-0.48) < 0.000001,
 abs(gaze_morphs[0].value[1]-0.2546479) < 0.000001,contains(unsupported_curve,"nonlinear")]
;
let eyes_target = v0.load("test/scene3d/assets/vrm/avatar-v0-eyes.vrm",{id:"eyes"})^
let eye_changes = legacy_motion.target_edits(yaw_motion,eyes_target,0,1)^
let left_eye = [for (change in eye_changes where contains(change.id,"node-27")^ and change.attribute == "quaternion") change]
let right_eye = [for (change in eye_changes where contains(change.id,"node-28")^ and change.attribute == "quaternion") change]
let eye_json = eyes_target.document.json
let eye_vrm = eye_json.extensions.VRM
let asymmetric = glb.replace_json(eyes_target.document,{*:eye_json,extensions:{VRM:{*:eye_vrm,
    firstPerson:{*:eye_vrm.firstPerson,lookAtVerticalUp:{yRange:20}}}}})^
let unsupported_asymmetric = legacy_motion.target_edits(yaw_motion,{*:eyes_target,document:asymmetric},0,1) ^ {^.message};
[len(left_eye) == 1,len(right_eye) == 1,
 abs(left_eye[0].value[1]-0.022220392680564527) < 0.000001,
 abs(right_eye[0].value[1]-0.022220392680564527) < 0.000001,contains(unsupported_asymmetric,"asymmetric")]
;
fn legacy_source(changes) element^ => glb.replace_json(original,{*:original.json,
    extensions:{*:extensions,VRM:{*:extensions.VRM,*:changes}}})^
let legacy_bad_mesh = v0.write_document(legacy_source({blendShapeMaster:{blendShapeGroups:[{binds:[{mesh:999,index:0,weight:50}]}]}})^) ^ {^.message}
let legacy_bad_target = v0.write_document(legacy_source({blendShapeMaster:{blendShapeGroups:[{binds:[{mesh:0,index:999,weight:50}]}]}})^) ^ {^.message}
let legacy_bad_spring = v0.write_document(legacy_source({secondaryAnimation:{boneGroups:[{bones:[999]}]}})^) ^ {^.message}
let legacy_bad_collider = v0.write_document(legacy_source({secondaryAnimation:{boneGroups:[{bones:[2],colliderGroups:[0]}]}})^) ^ {^.message}
let legacy_bad_first = v0.write_document(legacy_source({firstPerson:{firstPersonBone:999}})^) ^ {^.message}
let legacy_bad_material = v0.write_document(legacy_source({blendShapeMaster:{blendShapeGroups:[{materialValues:[{materialName:"missing"}]}]}})^) ^ {^.message}
let legacy_opaque = legacy_source({secondaryAnimation:{extensions:{EXAMPLE:{keep:true}},boneGroups:[{bones:[2],center:-1}]}})^
let legacy_opaque_saved = v0.parse_document(v0.write_document(legacy_opaque)^)^;
[contains(legacy_bad_mesh,"mesh index"),contains(legacy_bad_target,"target index"),contains(legacy_bad_spring,"spring node"),
 contains(legacy_bad_collider,"collider group"),contains(legacy_bad_first,"first-person"),contains(legacy_bad_material,"material name"),
 legacy_opaque_saved.json.extensions.VRM.secondaryAnimation.extensions.EXAMPLE.keep]
;
// VRM 0 annotations select meshes, and the first-person bone need not be the humanoid head.
fn legacy_first(entries, bone = null) map^ {
    let document = glb.replace_json(loaded.document,{*:legacy_json,extensions:{*:legacy_json.extensions,
        VRM:{*:legacy_ext,firstPerson:{meshAnnotations:entries,firstPersonBone:bone}}}})^;
    {*:loaded,document:document}
}
let legacy_mesh = [for (node in legacy_json.nodes where node.mesh is int) node.mesh][0]
let hidden_legacy = legacy_first([{mesh:legacy_mesh,firstPersonFlag:"ThirdPersonOnly"}])^
let legacy_first_view = v0.first_person_visibility(hidden_legacy,"first")^
let legacy_third_view = v0.first_person_visibility(hidden_legacy,"third")^
let invalid_legacy_flag = v0.first_person_visibility(legacy_first([{mesh:legacy_mesh,firstPersonFlag:"wrong"}])^,"first") ^ {^.message}
let duplicate_legacy_mesh = v0.first_person_visibility(legacy_first([{mesh:legacy_mesh,firstPersonFlag:"Both"},
    {mesh:legacy_mesh,firstPersonFlag:"Both"}])^,"first") ^ {^.message}
let invalid_legacy_head = v0.first_person_visibility(legacy_first([],999)^,"first") ^ {^.message};
[len(legacy_first_view) > 0,any([for (entry in legacy_first_view) not entry.visible]),
 all([for (entry in legacy_third_view) entry.visible]),contains(invalid_legacy_flag,"invalid"),
 contains(duplicate_legacy_mesh,"duplicate"),contains(invalid_legacy_head,"bone")]
;
let legacy_root_view = v0.first_person_visibility(legacy_first([],2)^,"first")^
let legacy_head_view = v0.first_person_visibility(legacy_first([],14)^,"first")^
let legacy_default_view = v0.first_person_visibility(legacy_first([],-1)^,"first")^;
[not legacy_root_view[0].visible,legacy_head_view[0].visible,legacy_default_view == legacy_head_view]
;
let editable_first = legacy_source({firstPerson:{extras:{kept:true},meshAnnotations:[
    {mesh:legacy_mesh,firstPersonFlag:"Both",extras:{original:true}}]}})^
let edited_first = v0.edit_first_person_annotations(editable_first,[{mesh:legacy_mesh,firstPersonFlag:"ThirdPersonOnly"}])^
let saved_first = v0.parse_document(v0.write_document(edited_first)^)^
let legacy_entry = saved_first.json.extensions.VRM.firstPerson.meshAnnotations[0]
let invalid_first_edit = v0.edit_first_person_annotations(editable_first,[{mesh:999,firstPersonFlag:"Both"}]) ^ {^.message}
let duplicate_first_edit = v0.edit_first_person_annotations(editable_first,[{mesh:legacy_mesh,firstPersonFlag:"Both"},
    {mesh:legacy_mesh,firstPersonFlag:"Auto"}]) ^ {^.message};
[legacy_entry.firstPersonFlag == "ThirdPersonOnly",legacy_entry.extras.original,
 saved_first.json.extensions.VRM.firstPerson.extras.kept,content(saved_first)^ == content(original)^,
 contains(invalid_first_edit,"invalid"),contains(duplicate_first_edit,"duplicate"),
 editable_first.json.extensions.VRM.firstPerson.meshAnnotations[0].firstPersonFlag == "Both"]
;
// A glTF mesh may be instanced by more than one source node.
let shared_index = len(legacy_json.nodes)^
let shared_json = {*:legacy_json,nodes:[*legacy_json.nodes,legacy_json.nodes[7]],
    scenes:[{*:legacy_json.scenes[0],nodes:[*legacy_json.scenes[0].nodes,shared_index]}],
    extensions:{*:legacy_json.extensions,VRM:{*:legacy_ext,
        firstPerson:{meshAnnotations:[{mesh:legacy_mesh,firstPersonFlag:"ThirdPersonOnly"}]}}}}
let shared_doc = glb.replace_json(loaded.document,shared_json)^
let shared = v0.load(glb.write_document(shared_doc)^,{id:"shared"})^
let shared_visibility = v0.first_person_visibility(shared,"first")^
let original_node = [for (entry in shared_visibility where contains(entry.id,"node-7-primitive")^) entry]
let duplicate_node = [for (entry in shared_visibility where contains(entry.id,"node-27-primitive")^) entry];
[len(original_node) == 1,len(duplicate_node) == 1,not original_node[0].visible,not duplicate_node[0].visible]
;
// Legacy render queues retain their relative order within each depth-write group.
fn legacy_queue_doc(depth) element^ {
    let first = {*:toon_property,renderQueue:3000,keywordMap:{*:toon_property.keywordMap,'_ALPHABLEND_ON':true},
        floatProperties:{*:toon_property.floatProperties,'_ZWrite':depth}}
    let second = {*:first,renderQueue:3100};
    glb.replace_json(legacy_toon.document,{*:toon_json,extensions:{VRM:{*:toon_ext,materialProperties:[first,second]}}})^
}
let blended = (legacy_material.project(legacy_queue_doc(0)^)^).document.json.materials
let depth_blended = (legacy_material.project(legacy_queue_doc(1)^)^).document.json.materials
let blend0 = blended[0].extensions.VRMC_materials_mtoon, blend1 = blended[1].extensions.VRMC_materials_mtoon
let depth0 = depth_blended[0].extensions.VRMC_materials_mtoon, depth1 = depth_blended[1].extensions.VRMC_materials_mtoon;
[blended[0].alphaMode=="BLEND",blend0.renderQueueOffsetNumber == -1,blend1.renderQueueOffsetNumber == 0,
 depth0.transparentWithZWrite,depth0.renderQueueOffsetNumber == 0,depth1.renderQueueOffsetNumber == 1]
