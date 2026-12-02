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
