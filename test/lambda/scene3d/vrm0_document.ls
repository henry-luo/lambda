// D9.3.4: VRM 0.0 metadata and source bone roles stay versioned on edit and export.
import glb: lambda.scene.glb
import v0: lambda.scene.vrm.v0
import model: lambda.scene.model
import legacy_material: lambda.scene.vrm.v0_material
import legacy_motion: lambda.scene.vrm.v0_animation
import legacy_look: lambda.scene.vrm.v0_look_at
import vrma: lambda.scene.vrm.animation
import vrm: lambda.scene.vrm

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
        '_OutlineColorMode':1,'_OutlineLightingMix':0.25,'_UvAnimScrollX':0.2,'_UvAnimScrollY':0.3,'_UvAnimRotation':0.4,
        '_IndirectLightIntensity':0.25},
    vectorProperties:{*:toon_property.vectorProperties,'_OutlineColor':[0.5,0,0,1]},
    textureProperties:{*:toon_property.textureProperties,'_OutlineWidthTexture':0,'_UvAnimMaskTexture':0}}
let outline_source = glb.replace_json(legacy_toon.document,{*:toon_json,
    extensions:{VRM:{*:toon_ext,materialProperties:[outline_property]}}})^
let outline_projected = (legacy_material.project(outline_source)^).document.json.materials[0].extensions.VRMC_materials_mtoon;
[outline_projected.outlineWidthMode=="screenCoordinates",abs(outline_projected.outlineWidthFactor-0.03)<0.000001,
 abs(outline_projected.outlineColorFactor[0]-0.5**2.2)<0.000001,outline_projected.outlineLightingMixFactor==0.25,
 outline_projected.outlineWidthMultiplyTexture.index==0,outline_projected.uvAnimationMaskTexture.index==0,
 outline_projected.uvAnimationScrollXSpeedFactor==0.2,outline_projected.uvAnimationScrollYSpeedFactor== -0.3,
 outline_projected.uvAnimationRotationSpeedFactor==0.4,outline_projected.giEqualizationFactor==0.75]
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
    firstPerson:{*:gaze_vrm.firstPerson,lookAtHorizontalOuter:{curve:[0,0,1]}}}}})^
let invalid_curve = legacy_motion.target_edits(yaw_motion,{*:gaze_target,document:curved},0,1) ^ {^.message};
[len(gaze_morphs) > 0,abs(gaze_morphs[0].value[0]-0.48) < 0.000001,
 abs(gaze_morphs[0].value[1]-0.2546479) < 0.000001,contains(invalid_curve,"invalid look-at curve")]
;
let eyes_target = v0.load("test/scene3d/assets/vrm/avatar-v0-eyes.vrm",{id:"eyes"})^
let eye_changes = legacy_motion.target_edits(yaw_motion,eyes_target,0,1)^
let left_eye = [for (change in eye_changes where contains(change.id,"node-27")^ and change.attribute == "quaternion") change]
let right_eye = [for (change in eye_changes where contains(change.id,"node-28")^ and change.attribute == "quaternion") change]
let eye_json = eyes_target.document.json
let eye_vrm = eye_json.extensions.VRM
let asymmetric = glb.replace_json(eyes_target.document,{*:eye_json,extensions:{VRM:{*:eye_vrm,
    firstPerson:{*:eye_vrm.firstPerson,lookAtVerticalUp:{yRange:20}}}}})^
let asymmetric_up = legacy_look.bone_rotations(asymmetric,0,-45)^
let asymmetric_down = legacy_look.bone_rotations(asymmetric,0,45)^;
[len(left_eye) == 1,len(right_eye) == 1,
 abs(left_eye[0].value[1]-0.022220392680564527) < 0.000001,
 abs(right_eye[0].value[1]-0.022220392680564527) < 0.000001,
 len(asymmetric_up)==2,len(asymmetric_down)==2,
 abs(asymmetric_up[0].rotation[0]-sin(5*math.pi/180)) < 0.000001,
 abs(asymmetric_down[0].rotation[0]+sin(2.5*math.pi/180)) < 0.000001]
;
// Legacy degree curves use Hermite keyframes and clamp outside their time range.
let smooth_curve = [0,0,0,0,1,1,0,0]
let smooth_first = {*:gaze_vrm.firstPerson,lookAtHorizontalOuter:{xRange:90,yRange:1,curve:smooth_curve},
    lookAtVerticalUp:{xRange:90,yRange:1,curve:smooth_curve}}
let smooth_doc = glb.replace_json(gaze_target.document,{*:gaze_json,extensions:{VRM:{*:gaze_vrm,firstPerson:smooth_first}}})^
let quarter = legacy_look.expression_weights(smooth_doc,22.5,-22.5)^
let end = legacy_look.expression_weights(smooth_doc,180,-180)^
let curved_eye_first = {*:eye_vrm.firstPerson,lookAtVerticalDown:{xRange:90,yRange:40,curve:smooth_curve}}
let curved_eye_doc = glb.replace_json(eyes_target.document,{*:eye_json,extensions:{VRM:{*:eye_vrm,firstPerson:curved_eye_first}}})^
let curved_eyes = legacy_look.bone_rotations(curved_eye_doc,0,22.5)^
let unordered_first = {*:smooth_first,lookAtHorizontalOuter:{curve:[1,0,0,0,0,1,0,0]}}
let unordered_doc = glb.replace_json(gaze_target.document,{*:gaze_json,extensions:{VRM:{*:gaze_vrm,firstPerson:unordered_first}}})^
let unordered = legacy_look.expression_weights(unordered_doc,10,0) ^ {^.message}
let extended_first = {*:smooth_first,lookAtHorizontalOuter:{extensions:{VENDOR_curve:{}}}}
let extended_doc = glb.replace_json(gaze_target.document,{*:gaze_json,extensions:{VRM:{*:gaze_vrm,firstPerson:extended_first}}})^
let extended = legacy_look.expression_weights(extended_doc,10,0) ^ {^.message}
let wide_first = {*:gaze_vrm.firstPerson,lookAtHorizontalOuter:{xRange:360,yRange:1}}
let wide_doc = glb.replace_json(gaze_target.document,{*:gaze_json,extensions:{VRM:{*:gaze_vrm,firstPerson:wide_first}}})^
let wide = legacy_look.expression_weights(wide_doc,180,0)^;
[abs(quarter.lookLeft-0.15625)<0.000001,abs(quarter.lookUp-0.15625)<0.000001,
 end.lookLeft==1,end.lookUp==1,len(curved_eyes)==2,
 abs(curved_eyes[0].rotation[0]+sin(3.125*math.pi/180))<0.000001,
 contains(unordered,"curve keys"),contains(extended,"extended"),wide.lookLeft==0.5]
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
let invalid_legacy_secondary = [null, {boneGroups:null}, {colliderGroups:null},
    {boneGroups:[{stiffiness:"bad"}]}, {boneGroups:[{gravityDir:{x:null}}]},
    {boneGroups:[{comment:0}]}, {boneGroups:[{center:null}]},
    {colliderGroups:[{node:2,colliders:[{radius:"bad"}]}]},
    {colliderGroups:[{node:2,colliders:[{offset:{z:null}}]}]},
    {colliderGroups:[{node:2,colliders:null}]}]
let legacy_secondary_errors = [for (secondary in invalid_legacy_secondary,
    let result = v0.write_document(legacy_source({secondaryAnimation:secondary})^) ^ {^.message})
    contains(result,"vrm 0 references")]
let valid_legacy_secondary = legacy_source({secondaryAnimation:{boneGroups:[{stiffiness:-1,gravityDir:{y:-1},bones:[2]}],
    colliderGroups:[{node:2,colliders:[{offset:{x:1},radius:-1}]}]}})^
let saved_legacy_secondary = v0.parse_document(v0.write_document(valid_legacy_secondary)^)^;
[all(legacy_secondary_errors),saved_legacy_secondary.json.extensions.VRM.secondaryAnimation.boneGroups[0].stiffiness == -1,
 saved_legacy_secondary.json.extensions.VRM.secondaryAnimation.colliderGroups[0].colliders[0].radius == -1]
;
let invalid_legacy_groups = [{name:null},{presetName:"surprise"},{presetName:null},{isBinary:1},
    {binds:null},{materialValues:null},{binds:[{mesh:0,index:0,weight:null}]}]
let legacy_group_errors = [for (group in invalid_legacy_groups,
    let result = v0.write_document(legacy_source({blendShapeMaster:{blendShapeGroups:[group]}})^) ^ {^.message})
    contains(result,"blend shape")]
let legacy_group_valid = legacy_source({blendShapeMaster:{blendShapeGroups:[{presetName:"unknown",name:"custom",isBinary:false}]}})^
let legacy_group_saved = v0.parse_document(v0.write_document(legacy_group_valid)^)^
let named_materials = [for (i,material in original.json.materials) if (i == 0) {*:material,name:"named"} else material]
let invalid_material_binds = [{materialName:"named",propertyName:2},{materialName:"named",targetValue:null},
    {materialName:"named",targetValue:[1,"bad"]}]
let legacy_material_errors = [for (bind in invalid_material_binds,
    let doc = glb.replace_json(original,{*:original.json,materials:named_materials,extensions:{*:extensions,
        VRM:{*:extensions.VRM,blendShapeMaster:{blendShapeGroups:[{materialValues:[bind]}]}}}})^,
    let result = v0.write_document(doc) ^ {^.message}) contains(result,"material binding fields")];
[all(legacy_group_errors),legacy_group_saved.json.extensions.VRM.blendShapeMaster.blendShapeGroups[0].presetName == "unknown",
 all(legacy_material_errors)]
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
;
// Conversion is explicit about metadata and refuses unmapped avatar data.
let v1_fixture = vrm.read_document("test/scene3d/assets/vrm/avatar.vrm")^
let v1_ext = v1_fixture.json.extensions.VRMC_vrm
let convertible0 = glb.replace_json(original,{*:original.json,extensions:{VRM:{specVersion:"0.0",
    exporterVersion:"test",meta:extensions.VRM.meta,humanoid:extensions.VRM.humanoid}}})^
let convertible1 = glb.replace_json(v1_fixture,{*:v1_fixture.json,extensions:{VRMC_vrm:{specVersion:"1.0",
    meta:v1_ext.meta,humanoid:v1_ext.humanoid}}})^
let conversion_plan = vrm.plan_version_conversion(convertible0,"1.0",v1_ext.meta)^
let unaccepted = vrm.convert_version(convertible0,"1.0",v1_ext.meta) ^ {^.message}
let converted1 = vrm.convert_version(convertible0,"1.0",v1_ext.meta,{'accept-losses':true})^
let converted0 = vrm.convert_version(convertible1,"0.0",extensions.VRM.meta,{'accept-losses':true})^
let reopened1 = vrm.parse_document(vrm.write_document(converted1.document)^)^
let reopened0 = v0.parse_document(v0.write_document(converted0.document)^)^
let unsupported0_doc = legacy_source({firstPerson:{lookAtTypeName:"Bone",
    lookAtHorizontalInner:{curve:[0,0,0,0,1,1,0,0]}}})^
let unsupported0 = vrm.plan_version_conversion(unsupported0_doc,"1.0",v1_ext.meta) ^ {^.message}
let unsupported0_material_doc = legacy_source({materialProperties:[{shader:"VRM/UnlitTexture"}]})^
let unsupported0_material = vrm.plan_version_conversion(unsupported0_material_doc,"1.0",v1_ext.meta) ^ {^.message}
let unsupported1 = vrm.plan_version_conversion(v1_fixture,"0.0",extensions.VRM.meta) ^ {^.message}
let opaque0 = glb.replace_json(convertible0,{*:convertible0.json,extras:{other:{}}})^
let opaque_error = vrm.plan_version_conversion(opaque0,"1.0",v1_ext.meta) ^ {^.message};
[conversion_plan.source == "0.0",conversion_plan.target == "1.0",
 contains(conversion_plan.losses,"VRM.meta.licenseName"),contains(conversion_plan.losses,"VRM.exporterVersion"),
 contains(unaccepted,"VRM.meta.licenseName"),reopened1.json.extensions.VRMC_vrm.meta == v1_ext.meta,
 reopened0.json.extensions.VRM.meta == extensions.VRM.meta,
 vrm.humanoid_nodes(reopened1)^.head == roles.head,v0.humanoid_nodes(reopened0)^.head == roles.head,
 content(reopened1)[0].data == content(original)[0].data,content(reopened0)[0].data == content(v1_fixture)[0].data,
 contains(unsupported0,"firstPerson"),contains(unsupported0_material,"materialProperties"),
 contains(unsupported1,"expressions"),contains(opaque_error,"glTF.extras"),
 v0.role_to_v1("leftThumbProximal") == "leftThumbMetacarpal",
 v0.role_to_v0("leftThumbMetacarpal")^ == "leftThumbProximal"]
;
let required0 = glb.replace_json(convertible0,{*:convertible0.json,extensionsRequired:["VRM"]})^
let required1 = vrm.convert_version(required0,"1.0",v1_ext.meta,{'accept-losses':true})^.document
let bad_used0 = glb.replace_json(convertible0,{*:convertible0.json,extensionsUsed:["VRM","VRM"]})^
let bad_used = vrm.plan_version_conversion(bad_used0,"1.0",v1_ext.meta) ^ {^.message}
let missing_scene0 = glb.replace_json(convertible0,{*:convertible0.json,scenes:[{nodes:[]}]})^
let missing_scene = vrm.plan_version_conversion(missing_scene0,"1.0",v1_ext.meta) ^ {^.message}
let bad_target_meta = vrm.plan_version_conversion(convertible0,"1.0",{name:"missing authors"}) ^ {^.message}
let bad_option = vrm.convert_version(convertible0,"1.0",v1_ext.meta,{'accept-losses':"yes"}) ^ {^.message};
[required1.json.extensionsRequired == ["VRMC_vrm"],
 contains(conversion_plan.losses,"glTF.scenes[0].nodes: wrap scene roots for the target forward direction"),
 contains(bad_used,"extensionsUsed"),contains(missing_scene,"scene"),contains(bad_target_meta,"metadata"),
 contains(bad_option,"options"),convertible0.json.extensions.VRM.humanoid == extensions.VRM.humanoid]
;
let thumb_nodes = [*[for (i,node in convertible0.json.nodes) if (i == roles.leftHand) {*:node,children:[27]}
    else if (i == roles.rightHand) {*:node,children:[29]} else node],
    {children:[28]},{},{children:[30]},{}]
let thumb_bones = [*extensions.VRM.humanoid.humanBones,{bone:"leftThumbProximal",node:27},
    {bone:"leftThumbIntermediate",node:28},{bone:"rightThumbProximal",node:29},{bone:"rightThumbIntermediate",node:30}]
let thumb0 = glb.replace_json(convertible0,{*:convertible0.json,nodes:thumb_nodes,extensions:{VRM:{
    *:convertible0.json.extensions.VRM,humanoid:{humanBones:thumb_bones}}}})^
let thumb1 = vrm.convert_version(thumb0,"1.0",v1_ext.meta,{'accept-losses':true})^.document
let thumb_back = vrm.convert_version(thumb1,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document
let thumb_roles = vrm.humanoid_nodes(thumb1)^
let restored_roles = v0.humanoid_nodes(thumb_back)^;
[thumb_roles.leftThumbMetacarpal == 27,thumb_roles.leftThumbProximal == 28,
 thumb_roles.rightThumbMetacarpal == 29,thumb_roles.rightThumbProximal == 30,
 restored_roles.leftThumbProximal == 27,restored_roles.leftThumbIntermediate == 28,
 restored_roles.rightThumbProximal == 29,restored_roles.rightThumbIntermediate == 30]
;
let legacy_morph_plan = vrm.plan_version_conversion(original,"1.0",v1_ext.meta)^
let legacy_morph_converted = vrm.convert_version(original,"1.0",v1_ext.meta,{'accept-losses':true})^.document
let legacy_morph_saved = vrm.parse_document(vrm.write_document(legacy_morph_converted)^)^
let expressions1 = legacy_morph_saved.json.extensions.VRMC_vrm.expressions
let happy1 = expressions1.preset.happy, blink1 = expressions1.preset.blink;
[happy1.morphTargetBinds[0].node == 7,happy1.morphTargetBinds[0].index == 0,
 abs(happy1.morphTargetBinds[0].weight-0.8) < 0.000001,blink1.isBinary,
 blink1.morphTargetBinds[0].index == 1,blink1.morphTargetBinds[0].weight == 1,
 contains(legacy_morph_plan.losses,"VRM.blendShapeMaster.blendShapeGroups[0].name"),
 contains(legacy_morph_plan.losses,"VRM.materialProperties")]
;
let shared_morph_index = len(original.json.nodes)^
let custom_group = {name:"wave",presetName:"unknown",binds:[{mesh:0,index:0,weight:25}]}
let shared_morph_avatar = {*:extensions.VRM,blendShapeMaster:{blendShapeGroups:[custom_group]}}
let shared_morph_doc = glb.replace_json(original,{*:original.json,nodes:[*original.json.nodes,original.json.nodes[7]],
    scenes:[{*:original.json.scenes[0],nodes:[*original.json.scenes[0].nodes,shared_morph_index]}],
    extensions:{VRM:shared_morph_avatar}})^
let shared_morph_v1 = vrm.convert_version(shared_morph_doc,"1.0",v1_ext.meta,{'accept-losses':true})^.document
let shared_morph_binds = shared_morph_v1.json.extensions.VRMC_vrm.expressions.custom.wave.morphTargetBinds
let named_for_convert = [for (i,material in original.json.materials) if (i == 0) {*:material,name:"named"} else material]
let unsupported_material_doc = glb.replace_json(original,{*:original.json,materials:named_for_convert,
    extensions:{VRM:{*:extensions.VRM,blendShapeMaster:{blendShapeGroups:[{name:"other",presetName:"unknown",
        materialValues:[{materialName:"named",propertyName:"_OutlineWidth",targetValue:[1,1,1,1]}]}]}}}})^
let unsupported_material = vrm.plan_version_conversion(unsupported_material_doc,"1.0",v1_ext.meta) ^ {^.message};
[len(shared_morph_binds) == 2,shared_morph_binds[0].node == 7,shared_morph_binds[1].node == shared_morph_index,
 shared_morph_binds[0].weight == 0.25,shared_morph_binds[1].weight == 0.25,
 contains(unsupported_material,"unsupported")]
;
let default_group = {name:"custom",binds:[{mesh:0,index:0}]}
let default_expr_doc = legacy_source({blendShapeMaster:{blendShapeGroups:[default_group]}})^
let default_expr_plan = vrm.plan_version_conversion(default_expr_doc,"1.0",v1_ext.meta)^
let default_expr_v1 = vrm.convert_version(default_expr_doc,"1.0",v1_ext.meta,{'accept-losses':true})^.document
let empty_expr_doc = legacy_source({blendShapeMaster:{blendShapeGroups:[]}})^
let empty_expr_plan = vrm.plan_version_conversion(empty_expr_doc,"1.0",v1_ext.meta)^
let reserved_expr_doc = legacy_source({blendShapeMaster:{blendShapeGroups:[{name:"blink",presetName:"unknown"}]}})^
let reserved_expr_error = vrm.plan_version_conversion(reserved_expr_doc,"1.0",v1_ext.meta) ^ {^.message};
[default_expr_v1.json.extensions.VRMC_vrm.expressions.custom.custom.morphTargetBinds[0].weight == 1,
 contains(default_expr_plan.losses,"VRM.blendShapeMaster.blendShapeGroups[0].presetName"),
 contains(default_expr_plan.losses,"VRM.blendShapeMaster.blendShapeGroups[0].binds[0].weight"),
 contains(empty_expr_plan.losses,"VRM.blendShapeMaster.blendShapeGroups"),contains(reserved_expr_error,"reserved")]
;
let current_expr = {preset:{happy:{morphTargetBinds:[{node:7,index:0,weight:0.8}]},
    blink:{isBinary:true,morphTargetBinds:[{node:7,index:1,weight:1}]}},
    custom:{wave:{morphTargetBinds:[{node:7,index:0,weight:0.25}]}}}
let current_morph_doc = glb.replace_json(convertible1,{*:convertible1.json,extensions:{VRMC_vrm:{
    *:convertible1.json.extensions.VRMC_vrm,expressions:current_expr}}})^
let current_morph_plan = vrm.plan_version_conversion(current_morph_doc,"0.0",extensions.VRM.meta)^
let current_morph_v0 = vrm.convert_version(current_morph_doc,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document
let converted_groups = current_morph_v0.json.extensions.VRM.blendShapeMaster.blendShapeGroups
let joy_group = [for (group in converted_groups where group.presetName == "joy") group][0]
let blink_group = [for (group in converted_groups where group.presetName == "blink") group][0]
let wave_group = [for (group in converted_groups where group.name == "wave") group][0];
[joy_group.binds[0].mesh == 0,joy_group.binds[0].index == 0,joy_group.binds[0].weight == 80,
 blink_group.isBinary,blink_group.binds[0].index == 1,blink_group.binds[0].weight == 100,
 wave_group.presetName == "unknown",wave_group.binds[0].weight == 25,
 contains(current_morph_plan.losses,"VRMC_vrm.expressions.preset.happy.morphTargetBinds")]
;
let shared_v1_index = len(convertible1.json.nodes)^
let shared_v1_json = {*:current_morph_doc.json,nodes:[*current_morph_doc.json.nodes,current_morph_doc.json.nodes[7]],
    scenes:[{*:current_morph_doc.json.scenes[0],nodes:[*current_morph_doc.json.scenes[0].nodes,shared_v1_index]}]}
let shared_v1 = glb.replace_json(current_morph_doc,shared_v1_json)^
let missing_instance = vrm.plan_version_conversion(shared_v1,"0.0",extensions.VRM.meta) ^ {^.message}
let full_binds = [{node:7,index:0,weight:0.8},{node:shared_v1_index,index:0,weight:0.8}]
let full_expr = {preset:{happy:{morphTargetBinds:full_binds}}}
let full_shared = glb.replace_json(shared_v1,{*:shared_v1.json,extensions:{VRMC_vrm:{
    *:shared_v1.json.extensions.VRMC_vrm,expressions:full_expr}}})^
let full_v0 = vrm.convert_version(full_shared,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document
let unequal_expr = {preset:{happy:{morphTargetBinds:[{node:7,index:0,weight:0.8},
    {node:shared_v1_index,index:0,weight:0.4}]}}}
let unequal_doc = glb.replace_json(shared_v1,{*:shared_v1.json,extensions:{VRMC_vrm:{
    *:shared_v1.json.extensions.VRMC_vrm,expressions:unequal_expr}}})^
let unequal = vrm.plan_version_conversion(unequal_doc,"0.0",extensions.VRM.meta) ^ {^.message}
let surprise_doc = glb.replace_json(convertible1,{*:convertible1.json,extensions:{VRMC_vrm:{
    *:convertible1.json.extensions.VRMC_vrm,expressions:{preset:{surprised:{}}}}}})^
let surprise = vrm.plan_version_conversion(surprise_doc,"0.0",extensions.VRM.meta) ^ {^.message};
[contains(missing_instance,"incomplete"),len(full_v0.json.extensions.VRM.blendShapeMaster.blendShapeGroups[0].binds) == 1,
 full_v0.json.extensions.VRM.blendShapeMaster.blendShapeGroups[0].binds[0].weight == 80,
 contains(unequal,"unequal"),contains(surprise,"unsupported")]
;
let first0 = legacy_source({firstPerson:{firstPersonBone:roles.head,
    meshAnnotations:[{mesh:0,firstPersonFlag:"ThirdPersonOnly"}]}})^
let first0_plan = vrm.plan_version_conversion(first0,"1.0",v1_ext.meta)^
let first1 = vrm.convert_version(first0,"1.0",v1_ext.meta,{'accept-losses':true})^.document
let first1_entry = first1.json.extensions.VRMC_vrm.firstPerson.meshAnnotations[0]
let first_back = vrm.convert_version(first1,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document
let first_back_entry = first_back.json.extensions.VRM.firstPerson.meshAnnotations[0]
let other_head = legacy_source({firstPerson:{firstPersonBone:roles.hips,meshAnnotations:[]}})^
let other_head_error = vrm.plan_version_conversion(other_head,"1.0",v1_ext.meta) ^ {^.message};
[first1_entry.node == 7,first1_entry.type == "thirdPersonOnly",first_back_entry.mesh == 0,
 first_back_entry.firstPersonFlag == "ThirdPersonOnly",contains(first0_plan.losses,"VRM.firstPerson.firstPersonBone"),
 contains(first0_plan.losses,"VRM.firstPerson.meshAnnotations"),contains(other_head_error,"humanoid head")]
;
let first_shared_v1 = glb.replace_json(full_shared,{*:full_shared.json,extensions:{VRMC_vrm:{
    *:full_shared.json.extensions.VRMC_vrm,firstPerson:{meshAnnotations:[{node:7,type:"firstPersonOnly"}]}}}})^
let first_missing = vrm.plan_version_conversion(first_shared_v1,"0.0",extensions.VRM.meta) ^ {^.message}
let complete_first_v1 = glb.replace_json(full_shared,{*:full_shared.json,extensions:{VRMC_vrm:{
    *:full_shared.json.extensions.VRMC_vrm,firstPerson:{meshAnnotations:[{node:7,type:"firstPersonOnly"},
        {node:shared_v1_index,type:"firstPersonOnly"}]}}}})^
let complete_first_v0 = vrm.convert_version(complete_first_v1,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document
let unequal_first_v1 = glb.replace_json(full_shared,{*:full_shared.json,extensions:{VRMC_vrm:{
    *:full_shared.json.extensions.VRMC_vrm,firstPerson:{meshAnnotations:[{node:7,type:"firstPersonOnly"},
        {node:shared_v1_index,type:"thirdPersonOnly"}]}}}})^
let unequal_first = vrm.plan_version_conversion(unequal_first_v1,"0.0",extensions.VRM.meta) ^ {^.message};
[contains(first_missing,"incomplete"),len(complete_first_v0.json.extensions.VRM.firstPerson.meshAnnotations) == 1,
 complete_first_v0.json.extensions.VRM.firstPerson.meshAnnotations[0].firstPersonFlag == "FirstPersonOnly",
 contains(unequal_first,"unequal")]
;
let mapped_look0 = legacy_source({firstPerson:{firstPersonBone:roles.head,lookAtTypeName:"BlendShape",
    firstPersonBoneOffset:{x:0.1,y:0.2,z:0.3},lookAtHorizontalInner:{xRange:60,yRange:0.4,
        curve:[0,0,0,1,1,1,1,0]},lookAtVerticalDown:{xRange:45,yRange:0.7}}})^
let mapped_look_plan = vrm.plan_version_conversion(mapped_look0,"1.0",v1_ext.meta)^
let mapped_look1 = vrm.convert_version(mapped_look0,"1.0",v1_ext.meta,{'accept-losses':true})^.document
let look1 = mapped_look1.json.extensions.VRMC_vrm.lookAt
let mapped_look_back = vrm.convert_version(mapped_look1,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document
let look0 = mapped_look_back.json.extensions.VRM.firstPerson
let wide_look0 = legacy_source({firstPerson:{lookAtTypeName:"Bone",lookAtHorizontalInner:{xRange:360}}})^
let wide_look_error = vrm.plan_version_conversion(wide_look0,"1.0",v1_ext.meta) ^ {^.message}
let implicit_look_plan = vrm.plan_version_conversion(complete_first_v1,"0.0",extensions.VRM.meta)^;
[look1.type == "expression",look1.offsetFromHeadBone == [0.1,0.2,-0.3],
 look1.rangeMapHorizontalInner.inputMaxValue == 60,look1.rangeMapHorizontalInner.outputScale == 0.4,
 look0.lookAtTypeName == "BlendShape",look0.firstPersonBoneOffset == {x:0.1,y:0.2,z:0.3},
 look0.lookAtVerticalDown.xRange == 45,look0.lookAtVerticalDown.yRange == 0.7,
 contains(mapped_look_plan.losses,"VRM.firstPerson.lookAtHorizontalInner.curve"),contains(wide_look_error,"look-at range"),
 contains(implicit_look_plan.losses,"VRM.firstPerson.lookAtTypeName: legacy viewers infer bone look-at")]
;
let gaze_angles = [[30,20],[-45,-20],[0,60],[0,-60]]
let gaze_matches = [for (angle in gaze_angles,
    let a = legacy_look.expression_weights(mapped_look0,angle[0],angle[1])^,
    let b = vrm.look_at_expression_weights(mapped_look1,angle[0],angle[1])^)
    all([for (field in ["lookLeft","lookRight","lookUp","lookDown"]) abs(a[field]-b[field]) < 0.000001])];
all(gaze_matches)
;
let toon_conversion_plan = vrm.plan_version_conversion(legacy_toon.document,"1.0",v1_ext.meta)^
let toon_converted = vrm.convert_version(legacy_toon.document,"1.0",v1_ext.meta,{'accept-losses':true})^.document
let toon_out = toon_converted.json.materials[0].extensions.VRMC_materials_mtoon
let toon_happy = toon_converted.json.extensions.VRMC_vrm.expressions.preset.happy
let opaque_toon_source = {*:toon_property,extras:{vendor:{}}}
let opaque_toon = glb.replace_json(legacy_toon.document,{*:toon_json,extensions:{VRM:{*:toon_ext,
    materialProperties:[opaque_toon_source,*slice(toon_ext.materialProperties,1,len(toon_ext.materialProperties)^)^]}}})^
let opaque_toon_error = vrm.plan_version_conversion(opaque_toon,"1.0",v1_ext.meta) ^ {^.message};
[toon_out.specVersion == "1.0",abs(toon_out.shadingShiftFactor+0.28)<0.000001,
 abs(toon_out.shadingToonyFactor-0.92)<0.000001,toon_happy.materialColorBinds[0].type == "shadeColor",
 toon_happy.textureTransformBinds[0].material == 0,contains(toon_converted.json.extensionsUsed,"VRMC_materials_mtoon"),
 contains(toon_converted.json.extensionsUsed,"KHR_texture_transform"),
 contains(toon_conversion_plan.losses,"VRM.materialProperties[0].floatProperties._ShadeToony"),
 contains(toon_conversion_plan.losses,"glTF.materials: legacy MToon projected approximately"),contains(opaque_toon_error,"extras")]
;
let bad_texture_property = {*:toon_property,textureProperties:{*:toon_property.textureProperties,'_MainTex':999}}
let bad_texture_doc = glb.replace_json(legacy_toon.document,{*:toon_json,extensions:{VRM:{*:toon_ext,
    materialProperties:[bad_texture_property,*slice(toon_ext.materialProperties,1,len(toon_ext.materialProperties)^)^]}}})^
let bad_texture_projection = legacy_material.project(bad_texture_doc) ^ {^.message}
let bad_texture_conversion = vrm.plan_version_conversion(bad_texture_doc,"1.0",v1_ext.meta) ^ {^.message}
let null_texture_doc = glb.replace_json(legacy_toon.document,{*:toon_json,textures:[null]})^
let null_texture_projection = legacy_material.project(null_texture_doc) ^ {^.message};
[contains(bad_texture_projection,"texture index"),contains(bad_texture_conversion,"texture index"),
 contains(toon_conversion_plan.losses,"glTF.materials[0].pbrMetallicRoughness.baseColorFactor[0]"),
 contains(null_texture_projection,"texture index")]
;
let v1_named_materials = [for (i,material in convertible1.json.materials) if (i == 0) {*:material,name:"named"} else material]
let color_binding = {material:0,type:"color",targetValue:[0.2,0.4,0.6,1]}
let uv_binding = {material:0,scale:[2,0.5],offset:[0.25,0.4]}
let v1_material_expr = {preset:{happy:{materialColorBinds:[color_binding],textureTransformBinds:[uv_binding]}}}
let v1_material_doc = glb.replace_json(convertible1,{*:convertible1.json,materials:v1_named_materials,
    extensions:{VRMC_vrm:{*:convertible1.json.extensions.VRMC_vrm,expressions:v1_material_expr}}})^
let v1_material_plan = vrm.plan_version_conversion(v1_material_doc,"0.0",extensions.VRM.meta)^
let converted_material_doc = vrm.convert_version(v1_material_doc,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document
let converted_material_binds = converted_material_doc.json.extensions.VRM.blendShapeMaster.blendShapeGroups[0].materialValues
let color_bind0 = [for (binding in converted_material_binds where binding.propertyName == "_Color") binding][0]
let uv_bind0 = [for (binding in converted_material_binds where binding.propertyName == "_MainTex_ST") binding][0]
let missing_material_doc = glb.replace_json(v1_material_doc,{*:v1_material_doc.json,materials:convertible1.json.materials})^
let missing_material_error = vrm.plan_version_conversion(missing_material_doc,"0.0",extensions.VRM.meta) ^ {^.message};
[color_bind0.materialName == "named",color_bind0.targetValue == [0.2,0.4,0.6,1],
 uv_bind0.targetValue[0] == 2,uv_bind0.targetValue[1] == 0.5,uv_bind0.targetValue[2] == 0.25,
 abs(uv_bind0.targetValue[3]-0.1)<0.000001,contains(missing_material_error,"material name"),
 contains(v1_material_plan.losses,"VRMC_vrm.expressions.preset.happy.materialColorBinds"),
 contains(v1_material_plan.losses,"VRMC_vrm.expressions.preset.happy.textureTransformBinds")]
;
let duplicate_materials = [for (material in convertible1.json.materials) {*:material,name:"shared"}]
let single_material_expr = {preset:{happy:{materialColorBinds:[{material:0,type:"color",targetValue:[1,0,0,1]}]}}}
let duplicate_material_doc = glb.replace_json(convertible1,{*:convertible1.json,materials:duplicate_materials,
    extensions:{VRMC_vrm:{*:convertible1.json.extensions.VRMC_vrm,expressions:single_material_expr}}})^
let duplicate_material_error = vrm.plan_version_conversion(duplicate_material_doc,"0.0",extensions.VRM.meta) ^ {^.message}
let complete_material_expr = {preset:{happy:{materialColorBinds:[{material:0,type:"color",targetValue:[1,0,0,1]},
    {material:1,type:"color",targetValue:[1,0,0,1]}]}}}
let complete_material_doc = glb.replace_json(duplicate_material_doc,{*:duplicate_material_doc.json,
    extensions:{VRMC_vrm:{*:duplicate_material_doc.json.extensions.VRMC_vrm,expressions:complete_material_expr}}})^
let complete_material_v0 = vrm.convert_version(complete_material_doc,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document
let different_material_expr = {preset:{happy:{materialColorBinds:[{material:0,type:"color",targetValue:[1,0,0,1]},
    {material:1,type:"color",targetValue:[0,1,0,1]}]}}}
let different_material_doc = glb.replace_json(duplicate_material_doc,{*:duplicate_material_doc.json,
    extensions:{VRMC_vrm:{*:duplicate_material_doc.json.extensions.VRMC_vrm,expressions:different_material_expr}}})^
let different_material_error = vrm.plan_version_conversion(different_material_doc,"0.0",extensions.VRM.meta) ^ {^.message}
let bad_matcap_expr = {preset:{happy:{materialColorBinds:[{material:0,type:"matcapColor",targetValue:[1,1,1,1]}]}}}
let bad_matcap_doc = glb.replace_json(v1_material_doc,{*:v1_material_doc.json,extensions:{VRMC_vrm:{
    *:v1_material_doc.json.extensions.VRMC_vrm,expressions:bad_matcap_expr}}})^
let bad_matcap = vrm.plan_version_conversion(bad_matcap_doc,"0.0",extensions.VRM.meta) ^ {^.message}
let null_uv_expr = {preset:{happy:{textureTransformBinds:[{material:0,scale:null}]}}}
let null_uv_doc = glb.replace_json(v1_material_doc,{*:v1_material_doc.json,extensions:{VRMC_vrm:{
    *:v1_material_doc.json.extensions.VRMC_vrm,expressions:null_uv_expr}}})^
let null_uv = vrm.plan_version_conversion(null_uv_doc,"0.0",extensions.VRM.meta) ^ {^.message};
[contains(duplicate_material_error,"incomplete"),
 len(complete_material_v0.json.extensions.VRM.blendShapeMaster.blendShapeGroups[0].materialValues) == 1,
 contains(different_material_error,"unequal"),contains(bad_matcap,"supported property"),contains(null_uv,"texture transform")]
;
// Reverse conversion only accepts MToon factors representable without textures.
let reverse_toon = {specVersion:"1.0",shadeColorFactor:[0.2,0.4,0.6],shadingShiftFactor:-0.28,
    shadingToonyFactor:0.92,giEqualizationFactor:0.75,outlineWidthMode:"worldCoordinates",
    outlineWidthFactor:0.03,outlineLightingMixFactor:0.25}
let reverse_material = {*:v1_named_materials[0],pbrMetallicRoughness:{baseColorFactor:[0.4,0.6,0.8,1]},
    extensions:{KHR_materials_unlit:{},VRMC_materials_mtoon:reverse_toon}}
let reverse_doc = glb.replace_json(v1_material_doc,{*:v1_material_doc.json,
    materials:[reverse_material,*slice(v1_named_materials,1,len(v1_named_materials)^)^],
    extensionsUsed:[*v1_material_doc.json.extensionsUsed,"VRMC_materials_mtoon"]})^
let reverse_plan = vrm.plan_version_conversion(reverse_doc,"0.0",extensions.VRM.meta)^
let reverse_v0 = vrm.convert_version(reverse_doc,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document
let reverse_property = reverse_v0.json.extensions.VRM.materialProperties[0]
let reverse_projected = legacy_material.project(reverse_v0)^.document.json.materials[0].extensions.VRMC_materials_mtoon
let reverse_bad_toon = {*:reverse_toon,matcapFactor:[0,0,0]}
let reverse_bad_material = {*:reverse_material,extensions:{KHR_materials_unlit:{},VRMC_materials_mtoon:reverse_bad_toon}}
let reverse_bad_doc = glb.replace_json(reverse_doc,{*:reverse_doc.json,materials:[reverse_bad_material]})^
let reverse_bad_error = vrm.plan_version_conversion(reverse_bad_doc,"0.0",extensions.VRM.meta) ^ {^.message};
[reverse_property.shader == "VRM/MToon",abs(reverse_projected.shadingShiftFactor+0.28)<0.000001,
 abs(reverse_projected.shadingToonyFactor-0.92)<0.000001,abs(reverse_projected.shadeColorFactor[1]-0.4)<0.000001,
 abs(reverse_projected.outlineWidthFactor-0.03)<0.000001,reverse_projected.outlineLightingMixFactor == 0.25,
 not contains(reverse_v0.json.extensionsUsed,"VRMC_materials_mtoon"),
 contains(reverse_plan.losses,"glTF.materials[0].extensions.VRMC_materials_mtoon.shadingShiftFactor"),
 contains(reverse_bad_error,"unsupported")]
;
fn reverse_with_toon(toon) element^ => glb.replace_json(reverse_doc,{*:reverse_doc.json,materials:[
    {*:reverse_material,extensions:{KHR_materials_unlit:{},VRMC_materials_mtoon:toon}},
    *slice(v1_named_materials,1,len(v1_named_materials)^)^]})^
let queue_doc = reverse_with_toon({*:reverse_toon,renderQueueOffsetNumber:-1})^
let queue_blend = glb.replace_json(queue_doc,{*:queue_doc.json,materials:[{*:queue_doc.json.materials[0],alphaMode:"BLEND"},
    *slice(queue_doc.json.materials,1,len(queue_doc.json.materials)^)^]})^
let queue_error = vrm.plan_version_conversion(queue_blend,"0.0",extensions.VRM.meta) ^ {^.message}
let shift_error = vrm.plan_version_conversion(reverse_with_toon({*:reverse_toon,shadingShiftFactor:1})^,
    "0.0",extensions.VRM.meta) ^ {^.message}
let transformed_back = vrm.convert_version(toon_converted,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document
let opaque_reverse_error = vrm.plan_version_conversion(reverse_with_toon({*:reverse_toon,extras:{vendor:true}})^,
    "0.0",extensions.VRM.meta) ^ {^.message}
let reverse_required_doc = glb.replace_json(reverse_doc,{*:reverse_doc.json,
    extensionsRequired:["VRMC_vrm","VRMC_materials_mtoon"]})^
let reverse_required_plan = vrm.plan_version_conversion(reverse_required_doc,"0.0",extensions.VRM.meta)^
let reverse_required = vrm.convert_version(reverse_required_doc,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document;
[contains(queue_error,"queue"),contains(shift_error,"represented"),
 abs(transformed_back.json.extensions.VRM.materialProperties[0].vectorProperties['_MainTex'][1]-0.1)<0.000001,
 contains(opaque_reverse_error,"unsupported"),reverse_required.json.extensionsRequired == ["VRM"],
 contains(reverse_required_plan.losses,"glTF.extensionsRequired: VRMC_materials_mtoon replaced by legacy material properties")]
;
// Compatible UV0 maps retain their original glTF texture indices.
let reverse_textured_toon = {*:reverse_toon,shadeMultiplyTexture:{index:0},rimMultiplyTexture:{index:0},
    matcapTexture:{index:0},outlineWidthMultiplyTexture:{index:0},uvAnimationMaskTexture:{index:0}}
let reverse_textured_material = {*:reverse_material,pbrMetallicRoughness:{*:reverse_material.pbrMetallicRoughness,
    baseColorTexture:{index:0,texCoord:0}},normalTexture:{index:0,scale:0.5},emissiveTexture:{index:0},
    extensions:{KHR_materials_unlit:{},VRMC_materials_mtoon:reverse_textured_toon}}
let reverse_textured_doc = glb.replace_json(reverse_doc,{*:reverse_doc.json,materials:[reverse_textured_material,
    *slice(reverse_doc.json.materials,1,len(reverse_doc.json.materials)^)^]})^
let reverse_textured_v0 = vrm.convert_version(reverse_textured_doc,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document
let reverse_textured_property = reverse_textured_v0.json.extensions.VRM.materialProperties[0]
let reverse_textured_projection = legacy_material.project(reverse_textured_v0)^.document.json.materials[0]
let uv1_material = {*:reverse_textured_material,pbrMetallicRoughness:{*:reverse_textured_material.pbrMetallicRoughness,
    baseColorTexture:{index:0,texCoord:1}}}
let uv1_doc = glb.replace_json(reverse_textured_doc,{*:reverse_textured_doc.json,materials:[uv1_material]})^
let uv1_error = vrm.plan_version_conversion(uv1_doc,"0.0",extensions.VRM.meta) ^ {^.message}
let null_map_material = {*:reverse_textured_material,emissiveTexture:null}
let null_map_doc = glb.replace_json(reverse_textured_doc,{*:reverse_textured_doc.json,materials:[null_map_material]})^
let null_map_error = vrm.plan_version_conversion(null_map_doc,"0.0",extensions.VRM.meta) ^ {^.message};
[reverse_textured_property.textureProperties['_MainTex'] == 0,reverse_textured_property.textureProperties['_ShadeTexture'] == 0,
 reverse_textured_property.textureProperties['_SphereAdd'] == 0,reverse_textured_property.textureProperties['_BumpMap'] == 0,
 reverse_textured_property.floatProperties['_BumpScale'] == 0.5,
 reverse_textured_projection.extensions.VRMC_materials_mtoon.rimMultiplyTexture.index == 0,
 reverse_textured_projection.normalTexture.scale == 0.5,contains(uv1_error,"texture coordinates"),
 contains(null_map_error,"texture")]
;
// A single legacy transform cannot represent different or rotated map transforms.
let texture_map = {index:0,extensions:{KHR_texture_transform:{offset:[0.25,0.4],scale:[0.5,0.5]}}}
let mismatched_toon = {*:reverse_textured_toon,shadeMultiplyTexture:texture_map}
let mismatched_material = {*:reverse_textured_material,extensions:{KHR_materials_unlit:{},VRMC_materials_mtoon:mismatched_toon}}
let mismatched_doc = glb.replace_json(reverse_textured_doc,{*:reverse_textured_doc.json,materials:[mismatched_material,
    *slice(reverse_textured_doc.json.materials,1,len(reverse_textured_doc.json.materials)^)^],
    extensionsUsed:[*reverse_textured_doc.json.extensionsUsed,"KHR_texture_transform"]})^
let mismatched_error = vrm.plan_version_conversion(mismatched_doc,"0.0",extensions.VRM.meta) ^ {^.message}
let rotated_toon = {*:reverse_toon,shadeMultiplyTexture:{index:0,extensions:{KHR_texture_transform:{rotation:0.5}}}}
let rotated_doc = glb.replace_json(reverse_doc,{*:reverse_doc.json,
    materials:[{*:reverse_material,extensions:{KHR_materials_unlit:{},VRMC_materials_mtoon:rotated_toon}}],
    extensionsUsed:[*reverse_doc.json.extensionsUsed,"KHR_texture_transform"]})^
let rotated_error = vrm.plan_version_conversion(rotated_doc,"0.0",extensions.VRM.meta) ^ {^.message};
[contains(mismatched_error,"transforms must match"),contains(rotated_error,"rotation"),
 contains(transformed_back.json.extensionsUsed,"KHR_texture_transform")]
;
// Known texture transforms are safe in retained glTF data, not in dropped avatar extensions.
let avatar_with_texture_extension = glb.replace_json(reverse_doc,{*:reverse_doc.json,extensions:{VRMC_vrm:{
    *:reverse_doc.json.extensions.VRMC_vrm,meta:{*:reverse_doc.json.extensions.VRMC_vrm.meta,
        extensions:{KHR_texture_transform:{offset:[0.25,0.4]}}}}}})^
let opaque_avatar_transform = vrm.plan_version_conversion(avatar_with_texture_extension,"0.0",extensions.VRM.meta) ^ {^.message};
[contains(opaque_avatar_transform,"opaque")]
;
let required_toon_source = glb.replace_json(legacy_toon.document,{*:legacy_toon.document.json,extensionsRequired:["VRM"]})^
let required_toon_plan = vrm.plan_version_conversion(required_toon_source,"1.0",v1_ext.meta)^
let required_toon_v1 = vrm.convert_version(required_toon_source,"1.0",v1_ext.meta,{'accept-losses':true})^.document;
[contains(required_toon_v1.json.extensionsRequired,"VRMC_vrm"),
 contains(required_toon_v1.json.extensionsRequired,"VRMC_materials_mtoon"),
 contains(required_toon_v1.json.extensionsRequired,"KHR_texture_transform"),
 contains(required_toon_plan.losses,"glTF.extensionsRequired: legacy VRM feature mapped to VRMC_materials_mtoon")]
;
let toon_only_required = glb.replace_json(reverse_doc,{*:reverse_doc.json,extensionsRequired:["VRMC_materials_mtoon"]})^
let toon_only_plan = vrm.plan_version_conversion(toon_only_required,"0.0",extensions.VRM.meta)^
let toon_only_v0 = vrm.convert_version(toon_only_required,"0.0",extensions.VRM.meta,{'accept-losses':true})^.document;
[toon_only_v0.json.extensionsRequired == ["VRM"],
 contains(toon_only_plan.losses,"glTF.extensionsRequired: legacy VRM required for converted features")]
