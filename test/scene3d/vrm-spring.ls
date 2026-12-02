// D9.5.6: a caller-owned spring state drives a native skinned scene.
import dom
import s: lambda.scene
import scene_dom: lambda.scene.dom
import vrm: lambda.scene.vrm
import t: lambda.scene.transform

let frame = {origin:[0,0,0],restWorld:[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],length:1}
let rest = vrm.spring_initialize(frame,[0,1,0],[0,0,0,1])^
let options = {stiffness:1,dragForce:0.5,gravityDir:[1,0,0],gravityPower:4}
let identity = frame.restWorld
let source = <'glb-document' json:{nodes:[{children:[1]},{children:[2]},{}],extensions:{VRMC_springBone:{
    specVersion:"1.0",springs:[{joints:[{node:0,gravityDir:[1,0,0],gravityPower:4},
        {node:1,gravityDir:[1,0,0],gravityPower:4},{node:2}]}]}}}>
let profile = vrm.spring_profile(source)^
fn chain_frame(segment,node,child,rotations) map^ {
    let matrix = if (segment == 0) identity else t.multiply(
        t.compose([0,0,0],rotations[0].rotation,[1,1,1]),t.compose([0,1,0],[0,0,0,1],[1,1,1]))^;
    {frame:{origin:t.point(matrix,[0,0,0])^,restWorld:matrix,length:1},child:[0,1,0],
        restRotation:[0,0,0,1],matrices:[]}
}
let chain_rest = vrm.spring_initialize_chain(profile,0,chain_frame)^
let constraint_source = <'glb-document' json:{nodes:[{}, {extensions:{VRMC_node_constraint:{specVersion:"1.0",
    constraint:{rotation:{source:0}}}}}]}>
let constraints = vrm.constraint_profile(constraint_source)^
fn constraint_frame(constraint, rotations) map => {srcRest:[0,0,0,1],dstRest:[0,0,0,1],
    srcRotation:t.quaternion_axis_angle([0,0,1],1)}
let skeleton = <skeleton id:"rig", <bone id:"joint", 'inverse-bind-matrix':[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1], <bone id:"tip",position:[0,1,0], 'inverse-bind-matrix':[1,0,0,0,0,1,0,0,0,0,1,0,0,-1,0,1], <bone id:"end",position:[0,1,0]>>>>
let geometry = s.geometry([-0.25,0.2,0, 0.25,0.2,0, 0,1.5,0], {
    'skin-indices':[0,0,0,0,0,0,0,0,1,0,0,0],
    'skin-weights':[1,0,0,0,1,0,0,0,1,0,0,0]})
let mesh = s.mesh(geometry,s.material('basic',{color:"#ff0000",side:'double'}),{skeleton:"rig"})^
let stage = s.normalize(s.scene([s.camera({id:"camera",position:[0,0.5,3],target:[0,0.5,0]}),skeleton,mesh],
    {id:"world",camera:"camera",width:256,height:256,background:"#ffffff"}))^
view <spring_test> state joint:rest, chain:chain_rest {
    <div id:"lab",<button id:"step", "Step"> <button id:"reset", "Reset"> <button id:"chain", "Chain"> <button id:"constraint", "Constraint"> stage>
}
on click(evt) {
    let id = dom.get_attribute(evt.target,"id")
    if (id == "step" or id == "reset") {
        let next = if (id == "step") vrm.spring_step(joint,frame,options,0.1)^ else rest
        scene_dom.attr(scene_dom.node(dom.closest(evt.target,"#lab"),"joint"),"quaternion",next.rotation)^
        joint = next
        if (id == "reset") {
            scene_dom.attr(scene_dom.node(dom.closest(evt.target,"#lab"),"tip"),"quaternion",[0,0,0,1])^
            chain = chain_rest
        }
    } else if (id == "chain") {
        let next = vrm.spring_step_chain(profile,0,chain.states,chain_frame,0.1)^
        let container = dom.closest(evt.target,"#lab")
        scene_dom.attr(scene_dom.node(container,"joint"),"quaternion",next.rotations[0].rotation)^
        scene_dom.attr(scene_dom.node(container,"tip"),"quaternion",next.rotations[1].rotation)^
        chain = next
    } else if (id == "constraint") {
        let next = vrm.constraint_rotations(constraints,constraint_frame)^
        scene_dom.attr(scene_dom.node(dom.closest(evt.target,"#lab"),"tip"),"quaternion",next[0].rotation)^
    }
}
;
<html <head <style "html,body{margin:0}">> <body apply(<spring_test>)>>
