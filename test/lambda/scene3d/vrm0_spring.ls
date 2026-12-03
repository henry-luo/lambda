// D9.3.4/S12.1.1v5: legacy spring roots project to ordered, caller-owned chains.
import v0: lambda.scene.vrm.v0
import legacy: lambda.scene.vrm.v0_spring
import vrm: lambda.scene.vrm
import motion: lambda.scene.vrm.animation
import legacy_motion: lambda.scene.vrm.v0_animation

let original = v0.read_document("test/scene3d/assets/vrm/avatar-v0-spring.vrm")^
let projected = legacy.project(original)^
let profile = vrm.spring_profile(projected)^
let rest = vrm.spring_initialize_all(projected)^
let one = vrm.spring_step_all(projected,{},rest.states,1.0/60.0)^;
[len(profile.springs) == 1,len(profile.springs[0].joints) == 3,len(projected.json.nodes) == len(original.json.nodes)+1,
 original.json.extensions.VRMC_springBone == null,one.rotations[0].node == 27,one.rotations[1].node == 28,
 abs(one.rotations[0].rotation[2]+0.06213744155632879) < 0.000001,
 abs(one.rotations[1].rotation[2]-0.03736735284673877) < 0.000001]
;
let synthetic = <'glb-document' json:{nodes:[{children:[1]},{translation:[0,1,0]},{}],extensions:{VRM:{
    secondaryAnimation:{colliderGroups:[{node:2,colliders:[{offset:{x:0.2,y:0.9,z:0.3},radius:0.2}]}],
    boneGroups:[{bones:[0],center:0,colliderGroups:[0],gravityDir:{x:1,y:0,z:0},gravityPower:2}]}}}}>
let synthetic_doc = legacy.project(synthetic)^
let synthetic_profile = vrm.spring_profile(synthetic_doc)^
let synthetic_rest = vrm.spring_initialize_all(synthetic_doc)^
let synthetic_step = vrm.spring_step_all(synthetic_doc,{},synthetic_rest.states,0.1)^;
[len(synthetic_profile.colliders) == 1,synthetic_profile.colliders[0].offset == [0.2,0.9,-0.3],
 synthetic_profile.springs[0].joints[0].settings.dragForce == 0.4,
 len(synthetic_step.rotations) == 2,synthetic_step.states[0].states[0].centerWorld != null]
;
let branching = <'glb-document' json:{nodes:[{children:[1,2]},{translation:[0,1,0]},{translation:[1,0,0]}],
    extensions:{VRM:{secondaryAnimation:{boneGroups:[{bones:[0]}]}}}}>
let branch_doc = legacy.project(branching)^
let branch_profile = vrm.spring_profile(branch_doc)^
let branch_rest = vrm.spring_initialize_all(branch_doc)^;
[len(branch_profile.springs) == 2,len(branch_doc.json.nodes) == 5,len(branch_rest.rotations) == 3,
 branch_rest.rotations[0].node == 0,branch_rest.rotations[2].node == 2]
;
let avatar = v0.load("test/scene3d/assets/vrm/avatar-v0-spring.vrm",{id:"spring",transform:{quaternion:[0,1,0,0]}})^
let clip = motion.load("test/scene3d/assets/vrm/avatar-motion-v0.vrma")^
let start = legacy_motion.target_frame(clip,avatar,0,0,{springs:true})^
let next = legacy_motion.target_frame(clip,avatar,0,0,{springs:true,'spring-states':start.states,
    'spring-rotations':start.rotations,'spring-steps':1})^
let held = legacy_motion.target_frame(clip,avatar,0,0,{springs:true,'spring-states':next.states,
    'spring-rotations':next.rotations,'spring-steps':0})^;
[len(next.rotations) == 2,abs(next.rotations[0].rotation[2]-0.06213744155632879) < 0.000001,
 abs(next.rotations[1].rotation[2]+0.03736735284673906) < 0.000001,held.rotations == next.rotations]
;
// Version conversion retains source indices and adds explicit terminal joints.
let target_meta = (vrm.read_document("test/scene3d/assets/vrm/avatar.vrm")^).json.extensions.VRMC_vrm.meta
let conversion_plan = vrm.plan_version_conversion(original,"1.0",target_meta)^
let conversion = vrm.convert_version(original,"1.0",target_meta,{'accept-losses':true})^.document
let converted_profile = vrm.spring_profile(conversion)^
let original_count = len(original.json.nodes)^
let converted_chain = converted_profile.springs[0]
let unknown = <'glb-document' json:{*:original.json,extensions:{VRM:{*:original.json.extensions.VRM,
    secondaryAnimation:{*:original.json.extensions.VRM.secondaryAnimation,unknownField:1}}}}>
let unsupported = vrm.plan_version_conversion(unknown,"1.0",target_meta) ^ {^.message};
[converted_chain.joints[0].node == 27,converted_chain.joints[1].node == 28,
 converted_chain.joints[2].node == original_count,conversion.json.nodes[28].children == [original_count],
 conversion.json.nodes[original_count].translation == [0,0.07,0],len(conversion.json.nodes) == original_count+2,
 contains(conversion.json.extensionsUsed,"VRMC_springBone"),
 contains(conversion_plan.losses,"VRM.secondaryAnimation: explicit terminal joints can change multi-joint simulation"),
 contains(conversion_plan.losses,"glTF.nodes[28].children: added legacy spring terminal"),
 contains(unsupported,"unsupported fields")]
;
let required_source = <'glb-document' json:{*:original.json,extensionsRequired:["VRM"]}>
let required_plan = vrm.plan_version_conversion(required_source,"1.0",target_meta)^
let required_converted = vrm.convert_version(required_source,"1.0",target_meta,{'accept-losses':true})^.document;
[contains(required_converted.json.extensionsRequired,"VRMC_vrm"),
 contains(required_converted.json.extensionsRequired,"VRMC_springBone"),
 contains(required_plan.losses,"glTF.extensionsRequired: legacy VRM feature mapped to VRMC_springBone")]
;
let legacy_secondary = original.json.extensions.VRM.secondaryAnimation
let collision_source = <'glb-document' json:{*:original.json,extensions:{VRM:{*:original.json.extensions.VRM,
    secondaryAnimation:{boneGroups:[{*:legacy_secondary.boneGroups[0],bones:[28],colliderGroups:[0]}],
        colliderGroups:[{node:27,colliders:[{offset:{x:0.04,y:0.32,z:0.02},radius:0.08}]}]}}}}>
let collision_v1 = vrm.convert_version(collision_source,"1.0",target_meta,{'accept-losses':true})^.document
let collision_profile = vrm.spring_profile(collision_v1)^;
[len(collision_profile.springs) == 1,collision_profile.springs[0].joints[0].node == 28,
 collision_profile.springs[0].colliderGroups == [0],collision_profile.colliders[0].node == 27,
 collision_profile.colliders[0].offset == [0.04,0.32,-0.02],collision_profile.colliders[0].radius == 0.08]
;
// Material and spring adapters both contribute to one retained conversion.
let toon_source = v0.read_document("test/scene3d/assets/vrm/avatar-v0-mtoon.vrm")^
let combined_source = <'glb-document' json:{*:original.json,extensionsRequired:["VRM"],extensions:{VRM:{
    *:original.json.extensions.VRM,materialProperties:toon_source.json.extensions.VRM.materialProperties}}}>
let combined = vrm.convert_version(combined_source,"1.0",target_meta,{'accept-losses':true})^.document;
[combined.json.extensions.VRMC_springBone != null,
 combined.json.materials[0].extensions.VRMC_materials_mtoon.specVersion == "1.0",
 contains(combined.json.extensionsRequired,"VRMC_springBone"),
 contains(combined.json.extensionsRequired,"VRMC_materials_mtoon"),
 contains(combined.json.extensionsRequired,"KHR_texture_transform")]
;
let current_spring = conversion.json.extensions.VRMC_springBone
let current_chain = current_spring.springs[0]
let reverse_plan = vrm.plan_version_conversion(conversion,"0.0",original.json.extensions.VRM.meta)^
let reverse = vrm.convert_version(conversion,"0.0",original.json.extensions.VRM.meta,{'accept-losses':true})^.document
let reverse_group = reverse.json.extensions.VRM.secondaryAnimation.boneGroups[0]
let unequal_joints = [current_chain.joints[0],{*:current_chain.joints[1],dragForce:0.25},current_chain.joints[2]]
let unequal_current = <'glb-document' json:{*:conversion.json,extensions:{*:conversion.json.extensions,
    VRMC_springBone:{*:current_spring,springs:[{*:current_chain,joints:unequal_joints}]}}}>
let unequal_error = vrm.plan_version_conversion(unequal_current,"0.0",original.json.extensions.VRM.meta) ^ {^.message}
let terminal_index = current_chain.joints[2].node
let referenced_skins = [for (i,skin in conversion.json.skins) if (i == 0) {*:skin,joints:[*skin.joints,terminal_index]} else skin]
let referenced_current = <'glb-document' json:{*:conversion.json,skins:referenced_skins}>
let terminal_error = vrm.plan_version_conversion(referenced_current,"0.0",original.json.extensions.VRM.meta) ^ {^.message}
let required_current = <'glb-document' json:{*:conversion.json,extensionsRequired:["VRMC_springBone"]}>
let required_reverse = vrm.convert_version(required_current,"0.0",original.json.extensions.VRM.meta,{'accept-losses':true})^.document;
[reverse_group.bones == [27],reverse_group.gravityDir.x == 1,reverse_group.stiffiness == 1,
 reverse_group.dragForce == 0.5,not contains(reverse.json.extensionsUsed,"VRMC_springBone"),
 contains(reverse_plan.losses,"VRMC_springBone: legacy traversal additionally simulates terminal nodes"),
 contains(unequal_error,"settings must match"),contains(terminal_error,"terminal node"),
 required_reverse.json.extensionsRequired == ["VRM"]]
;
let extra_node = len(conversion.json.nodes)^
let branch_nodes = [*[for (i,node in conversion.json.nodes) if (i == 27) {*:node,children:[28,extra_node]} else node],{}]
let branch_current = <'glb-document' json:{*:conversion.json,nodes:branch_nodes}>
let branch_error = vrm.plan_version_conversion(branch_current,"0.0",original.json.extensions.VRM.meta) ^ {^.message}
let capsule_spring = {*:current_spring,colliders:[{node:27,shape:{capsule:{offset:[0,0,0],tail:[0,0.1,0],radius:0.1}}}],
    colliderGroups:[{colliders:[0]}],springs:[{*:current_chain,colliderGroups:[0]}]}
let capsule_current = <'glb-document' json:{*:conversion.json,extensions:{*:conversion.json.extensions,VRMC_springBone:capsule_spring}}>
let capsule_error = vrm.plan_version_conversion(capsule_current,"0.0",original.json.extensions.VRM.meta) ^ {^.message}
let opaque_current = <'glb-document' json:{*:conversion.json,extensions:{*:conversion.json.extensions,
    VRMC_springBone:{*:current_spring,customField:1}}}>
let opaque_error = vrm.plan_version_conversion(opaque_current,"0.0",original.json.extensions.VRM.meta) ^ {^.message};
[contains(branch_error,"traversal"),contains(capsule_error,"unsupported fields"),contains(opaque_error,"unsupported fields")]
;
let sphere_a = {node:27,shape:{sphere:{offset:[0,0,0],radius:0.1}}}
let sphere_b = {node:26,shape:{sphere:{offset:[0,0,0],radius:0.1}}}
let ungrouped_spring = {*:current_spring,colliders:[sphere_a]}
let ungrouped_doc = <'glb-document' json:{*:conversion.json,extensions:{*:conversion.json.extensions,VRMC_springBone:ungrouped_spring}}>
let ungrouped_error = vrm.plan_version_conversion(ungrouped_doc,"0.0",original.json.extensions.VRM.meta) ^ {^.message}
let mixed_spring = {*:current_spring,colliders:[sphere_a,sphere_b],colliderGroups:[{colliders:[0,1]}],
    springs:[{*:current_chain,colliderGroups:[0]}]}
let mixed_doc = <'glb-document' json:{*:conversion.json,extensions:{*:conversion.json.extensions,VRMC_springBone:mixed_spring}}>
let mixed_error = vrm.plan_version_conversion(mixed_doc,"0.0",original.json.extensions.VRM.meta) ^ {^.message};
[contains(ungrouped_error,"ungrouped"),contains(mixed_error,"one node")]
;
let animation0 = conversion.json.animations[0]
let target_channel = {*:animation0.channels[0],target:{node:terminal_index,path:"rotation"}}
let target_animations = [{*:animation0,channels:[*animation0.channels,target_channel]},
    *slice(conversion.json.animations,1,len(conversion.json.animations)^)^]
let animated_terminal = <'glb-document' json:{*:conversion.json,animations:target_animations}>
let animated_error = vrm.plan_version_conversion(animated_terminal,"0.0",original.json.extensions.VRM.meta) ^ {^.message}
let malformed_animation = <'glb-document' json:{*:conversion.json,animations:[{channels:null}]}>
let malformed_error = vrm.plan_version_conversion(malformed_animation,"0.0",original.json.extensions.VRM.meta) ^ {^.message}
let combined_back = vrm.convert_version(combined,"0.0",original.json.extensions.VRM.meta,{'accept-losses':true})^.document;
[contains(animated_error,"terminal node"),contains(malformed_error,"animation references"),
 combined_back.json.extensions.VRM.secondaryAnimation != null,
 combined_back.json.extensions.VRM.materialProperties[0].shader == "VRM/MToon",
 contains(combined_back.json.extensionsRequired,"VRM")]
;
let invalid_skin_doc = <'glb-document' json:{*:conversion.json,skins:[{joints:null}]}>
let invalid_skin_error = vrm.plan_version_conversion(invalid_skin_doc,"0.0",original.json.extensions.VRM.meta) ^ {^.message}
let invalid_channel = {*:animation0.channels[0],target:{node:999,path:"rotation"}}
let invalid_animation_doc = <'glb-document' json:{*:conversion.json,animations:[{*:animation0,channels:[invalid_channel]}]}>
let invalid_animation_error = vrm.plan_version_conversion(invalid_animation_doc,"0.0",original.json.extensions.VRM.meta) ^ {^.message};
[contains(invalid_skin_error,"skin references"),contains(invalid_animation_error,"animation references")]
