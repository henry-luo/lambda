// D9.5.6: apply retained VRM expression bindings through the scene DOM boundary.
import dom
import s: lambda.scene
import vrm: lambda.scene.vrm
import vrma: lambda.scene.vrm.animation
import transform: lambda.scene.transform

let avatar = vrm.load("test/scene3d/assets/vrm/avatar.vrm", {id:"avatar"})^
let source_nodes = avatar.document.json.nodes
let annotations = [for (i in 0 to len(source_nodes)^ - 1 where source_nodes[i].mesh != null)
    {node:i, type:"thirdPersonOnly"}]
let avatar_json = avatar.document.json
let annotated = {*:avatar, document:<'glb-document' json:{*:avatar_json,
    extensions:{*:avatar_json.extensions, VRMC_vrm:{*:avatar_json.extensions.VRMC_vrm,
        firstPerson:{meshAnnotations:annotations}}}}>}
let gazing = {*:avatar, document:<'glb-document' json:{*:avatar_json,
    extensions:{*:avatar_json.extensions, VRMC_vrm:{*:avatar_json.extensions.VRMC_vrm,
        lookAt:{type:"expression"}, expressions:{preset:{lookLeft:{morphTargetBinds:[
            {node:annotations[0].node,index:0,weight:1}],
            materialColorBinds:[{material:1,type:"color",targetValue:[1,0,0,1]}],
            textureTransformBinds:[{material:0,offset:[0.2,0],scale:[1,1]}]}}}}}}>}
let colored = {*:avatar, document:<'glb-document' json:{*:avatar_json,
    extensions:{*:avatar_json.extensions, VRMC_vrm:{*:avatar_json.extensions.VRMC_vrm,
        expressions:{preset:{happy:{materialColorBinds:[{material:1,type:"color",targetValue:[1,0,0,1]}],
            morphTargetBinds:[{node:annotations[0].node,index:0,weight:0.8}]}}}}}}>} 
let constrained_nodes = [for (i,node in avatar_json.nodes) if (i == avatar.humanoid.hips)
    {*:node,extensions:{*:(if (node.extensions == null) {} else node.extensions),VRMC_node_constraint:{specVersion:"1.0",constraint:{rotation:{source:0}}}}}
    else node]
let constraint_document = <'glb-document' json:{*:avatar_json,nodes:constrained_nodes}>
let eye_roles = {*:avatar_json.extensions.VRMC_vrm.humanoid.humanBones,leftEye:{node:6},rightEye:{node:11}}
let bone_gaze = {*:avatar,document:<'glb-document' json:{*:avatar_json,extensions:{*:avatar_json.extensions,
    VRMC_vrm:{*:avatar_json.extensions.VRMC_vrm,humanoid:{humanBones:eye_roles},lookAt:{type:"bone",
        rangeMapHorizontalInner:{inputMaxValue:90,outputScale:60},rangeMapHorizontalOuter:{inputMaxValue:90,outputScale:60}}}}}>}
let eye_frames = {leftEye:{rest:[0,0,0,1],parentWorld:[0,0,0,1]},
    rightEye:{rest:avatar_json.nodes[11].rotation,parentWorld:[0,0,0,1]}}
let animation = vrma.load("test/scene3d/assets/vrm/avatar-motion.vrma")^
let motion_target = {*:avatar,document:<'glb-document' json:{*:avatar_json,extensions:{*:avatar_json.extensions,
    VRMC_vrm:{*:avatar_json.extensions.VRMC_vrm,lookAt:{type:"expression"}}}} >}
let stage = s.normalize(s.scene([
    s.camera({id:"camera", position:[0.0,0.5,4.0], target:[0.0,0.5,0.0]}),
    s.light('ambient', {intensity:1.0}), avatar.scene],
    {id:"world", camera:"camera", width:256, height:256, background:"#ffffff"}))^
view <expression_lab> {
    <div id:"lab", <button id:"smile", "Smile"> <button id:"reset", "Reset"> <button id:"first", "First person"> <button id:"third", "Third person"> <button id:"look", "Look left"> <button id:"center", "Look center"> <button id:"color", "Color"> <button id:"uncolor", "Reset color"> <button id:"pose", "Pose"> <button id:"unpose", "Reset pose"> <button id:"eyes", "Eyes"> <button id:"eyes-reset", "Reset eyes"> <button id:"motion", "Motion"> <button id:"motion-reset", "Reset motion"> stage>
}
on click(evt) {
    let id = dom.get_attribute(evt.target,"id")
    if (id == "smile" or id == "reset") {
        let owner = dom.closest(evt.target,"#lab")
        vrm.apply_expression_morphs(owner, avatar, {happy:if (id == "smile") 1.0 else 0.0, blink:0})^
    } else if (id == "first" or id == "third") {
        vrm.apply_first_person_visibility(dom.closest(evt.target,"#lab"), annotated, id)^
    } else if (id == "color" or id == "uncolor") {
        vrm.apply_expressions(dom.closest(evt.target,"#lab"),colored,{happy:if (id == "color") 1 else 0})^
    } else if (id == "pose" or id == "unpose") {
        let q = if (id == "pose") transform.quaternion_axis_angle([0,0,1],0.4) else [0,0,0,1]
        let resolved = vrm.solve_constraints(constraint_document,map([("0",{rotation:q})]))^
        vrm.apply_constraint_rotations(dom.closest(evt.target,"#lab"),avatar,resolved)^
    } else if (id == "motion" or id == "motion-reset") {
        vrma.apply_sample(dom.closest(evt.target,"#lab"),animation,motion_target,0,if (id == "motion") 1 else 0)^
    } else if (id == "eyes" or id == "eyes-reset") {
        vrm.apply_look_at_bones(dom.closest(evt.target,"#lab"),bone_gaze,if (id == "eyes") 45 else 0,0,eye_frames)^
    } else if (id == "look" or id == "center") {
        let space = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]
        vrm.apply_look_at_target(dom.closest(evt.target,"#lab"), gazing, {}, space,
            if (id == "look") [1,0,1] else [0,0,1])^
    }
}
;
<html <head <style "html,body{margin:0}">> <body apply(<expression_lab>)>>
