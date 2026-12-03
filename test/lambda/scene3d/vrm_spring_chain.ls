// D9.3.4/S12.1.1v5: spring segments evaluate from parent to child.
import vrm: lambda.scene.vrm
import t: lambda.scene.transform
fn near(a,b) bool^ => len(a) == len(b) and all([for (i in 0 to len(a)^ - 1) abs(a[i]-b[i]) < 0.000001])
let identity = [1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]
let position = [0,1,0]
let initial = [0,0,0,1]
let document = <'glb-document' json:{nodes:[{children:[1]},{children:[2]},{}],extensions:{VRMC_springBone:{
    specVersion:"1.0",springs:[{joints:[{node:0,gravityDir:[1,0,0],gravityPower:2},
        {node:1,gravityDir:[1,0,0],gravityPower:2},{node:2}]}]}}}>
let profile = vrm.spring_profile(document)^
fn live(segment,node,child,rotations) map^ {
    let parent = if (segment == 0) identity else t.compose([0,0,0],rotations[0].rotation,[1,1,1])
    let matrix = if (segment == 0) identity else t.multiply(parent,t.compose(position,initial,[1,1,1]))^
    let origin = t.point(matrix,[0,0,0])^;
    {frame:{origin:origin,restWorld:matrix,length:1},child:position,restRotation:initial,matrices:[]}
}
let rest = vrm.spring_initialize_chain(profile,0,live)^
let one = vrm.spring_step_chain(profile,0,rest.states,live,0.1)^
let two = vrm.spring_step_chain(profile,0,one.states,live,0.1)^;
[len(rest.states) == 2, one.rotations[0].node == 0, one.rotations[1].node == 1,
 near(one.rotations[0].rotation,[0,0,-0.08980559531591707,0.9959593139531121])^,
 near(one.rotations[1].rotation,[0,0,0.07237279868527376,0.9973776506471663])^,
 near(two.rotations[0].rotation,[0,0,-0.2038540507689029,0.9790012900834756])^,
 near(two.rotations[1].rotation,[0,0,0.13507466354530434,0.9908354228973261])^];
let bad_state = vrm.spring_step_chain(profile,0,[],live,0.1) ^ {^.message}
let bad_frame = vrm.spring_initialize_chain(profile,0,null) ^ {^.message}
let bad_index = vrm.spring_initialize_chain(profile,1,live) ^ {^.message};
[contains(bad_state,"state"),contains(bad_frame,"callback"),contains(bad_index,"index")]
;
let collider_doc = <'glb-document' json:{nodes:[{children:[1,3]},{children:[2]},{},{}],
    extensions:{VRMC_springBone:{specVersion:"1.0",colliders:[{node:3,
        shape:{sphere:{offset:[0.2,0.9,0],radius:0.2}}}],colliderGroups:[{colliders:[0]}],
        springs:[{center:0,joints:[{node:1,hitRadius:0.1,gravityDir:[1,0,0],gravityPower:2},
            {node:2}],colliderGroups:[0]}]}}}>
let collider_profile = vrm.spring_profile(collider_doc)^
fn live_center(segment,node,child,rotations) map => {frame:{origin:[0,0,0],restWorld:identity,length:1},
    child:position,restRotation:initial,center:identity,matrices:[identity,identity,identity,identity]}
let centered = vrm.spring_initialize_chain(collider_profile,0,live_center)^
let collided = vrm.spring_step_chain(collider_profile,0,centered.states,live_center,0.1)^;
[near(collided.states[0].current,[0.10584002098611481,0.9943831705925331,0])^,
 collided.states[0].centerWorld == identity]
;
let pose_document = <'glb-document' json:{nodes:[{children:[1]},{translation:[0,1,0],children:[2]},
    {translation:[0,1,0]}],extensions:document.json.extensions}>
let pose_rest = vrm.spring_initialize_pose(pose_document,{},0)^
let pose_one = vrm.spring_step_pose(pose_document,{},0,pose_rest.states,0.1)^
let pose_two = vrm.spring_step_pose(pose_document,{},0,pose_one.states,0.1)^
let animated = vrm.spring_initialize_pose(pose_document,map([("0",{rotation:initial})]),0) ^ {^.message};
[near(pose_one.rotations[0].rotation,one.rotations[0].rotation)^,
 near(pose_one.rotations[1].rotation,one.rotations[1].rotation)^,
 near(pose_two.rotations[0].rotation,two.rotations[0].rotation)^,
 near(pose_two.rotations[1].rotation,two.rotations[1].rotation)^,contains(animated,"animated")]
;
// Nonuniform ancestors still define exact joint and child world positions.
let scaled_pose = <'glb-document' json:{*:pose_document.json,nodes:[{scale:[3,2,1],children:[1]},
    {translation:[0,1,0],children:[2]},{translation:[0,1,0]}]}>
let scaled_rest = vrm.spring_initialize_pose(scaled_pose,{},0)^
let scaled_step = vrm.spring_step_pose(scaled_pose,{},0,scaled_rest.states,0.1)^;
[near(scaled_rest.states[0].current,[0,2,0])^,scaled_step.states[0].current[0]>0,
 abs(sum([for (v in scaled_step.states[0].current) v*v])-4)<0.000001]
;
let pose_collider_document = <'glb-document' json:{*:collider_doc.json,
    nodes:[{children:[1,3]},{children:[2]},{translation:[0,1,0]},{}]}>
let pose_centered = vrm.spring_initialize_pose(pose_collider_document,{},0)^
let pose_collided = vrm.spring_step_pose(pose_collider_document,{},0,pose_centered.states,0.1)^
let moved_center = vrm.spring_step_pose(pose_collider_document,map([("0",{translation:[2,0,0]})]),0,pose_centered.states,0.1)^
let invalid_pose = vrm.spring_initialize_pose(pose_document,map([("99",{rotation:initial})]),0) ^ {^.message};
[near(pose_collided.states[0].current,collided.states[0].current)^,
 near(moved_center.states[0].current,[2.105840020986115,0.9943831705925331,0])^,contains(invalid_pose,"pose")]
;
let multi = <'glb-document' json:{nodes:[{children:[1]},{translation:[0,1,0],children:[2]},
    {translation:[0,1,0],children:[3]},{translation:[0,1,0]}],extensions:{VRMC_springBone:{specVersion:"1.0",
    springs:[{joints:[{node:2,gravityDir:[1,0,0],gravityPower:2},{node:3}]},
        {joints:[{node:0,gravityDir:[1,0,0],gravityPower:2},{node:1}]}]}}}>
let all_rest = vrm.spring_initialize_all(multi)^
let all_step = vrm.spring_step_all(multi,{},all_rest.states,0.1)^
let no_states = vrm.spring_step_all(multi,{},[],0.1) ^ {^.message}
let empty = vrm.spring_initialize_all(<'glb-document' json:{nodes:[]}>)^;
[all_step.states[0].index == 1,all_step.states[1].index == 0,
 all_step.rotations[0].node == 0,all_step.rotations[1].node == 2,
 near(all_step.rotations[0].rotation,one.rotations[0].rotation)^,
 contains(no_states,"states"),len(empty.states) == 0]
;
let ext = multi.json.extensions.VRMC_springBone
let cyclic = <'glb-document' json:{*:multi.json,extensions:{VRMC_springBone:{*:ext,
    colliders:[{node:2,shape:{sphere:{}}}],colliderGroups:[{colliders:[0]}],
    springs:[ext.springs[0],{*:ext.springs[1],colliderGroups:[0]}]}}}>
let cycle = vrm.spring_initialize_all(cyclic) ^ {^.message};
contains(cycle,"cyclic")
