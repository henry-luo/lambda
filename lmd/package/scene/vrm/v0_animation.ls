// D9.3.4: retarget VRMA onto a bounded legacy humanoid without rewriting its document.
import glb: lambda.scene.glb
import vrm: lambda.scene.vrm
import v0: .v0
import vrma: .animation
import expression: .expression
import legacy_gaze: .v0_look_at
import legacy_spring: .v0_spring

// VRM 0.x names the thumb joints one segment later than VRM 1.0.
fn role_name(name) string => if (name == "leftThumbProximal") "leftThumbMetacarpal"
    else if (name == "rightThumbProximal") "rightThumbMetacarpal"
    else if (name == "leftThumbIntermediate") "leftThumbProximal"
    else if (name == "rightThumbIntermediate") "rightThumbProximal" else name
fn target_document(document: element) element^ {
    let roles = v0.humanoid_nodes(document)^
    let nodes = document.json.nodes
    let unsupported = [for (role, index in roles, let node = nodes[index] where node.matrix != null or
        (node.rotation != null and node.rotation != [0,0,0,1])) role]
    let checked = if (len(unsupported) > 0) raise error("vrm 0: VRMA requires identity legacy bone rest rotations")
    let mapped = map([for (role, index in roles) (role_name(string(role)^),{node:index})])
    let json = document.json;
    glb.replace_json(document,{*:json,extensions:{*:json.extensions,VRMC_vrm:{specVersion:"1.0",meta:{},humanoid:{humanBones:mapped}}}})^
}
// Rotate animation deltas into the legacy -Z basis while retaining the authored rest translation.
fn legacy_pose(node, source) map^ {
    let rotation = node.rotation
    let translation = node.translation
    let rest = if (source.translation == null) [0,0,0] else source.translation
    let position = if (translation == null) null else [2*rest[0]-translation[0],translation[1],2*rest[2]-translation[2]];
    {node:node.node,rotation:if (rotation == null) null else [0-rotation[0],rotation[1],0-rotation[2],rotation[3]],
     translation:position}
}
pub fn target_frame(animation: map, target: map, clip_index: int, seconds, options = {}) map^ {
    let temporary = target_document(target.document)^
    let sampled = vrma.retarget_sample(animation,temporary,clip_index,seconds)^
    let gaze_type = target.document.json.extensions.VRM.firstPerson.lookAtTypeName
    let checked_gaze = if (sampled.lookAt != null and not contains(["BlendShape","Bone"],gaze_type)^)
        raise error("vrm 0: VRMA look-at requires a supported legacy look-at type")
    let gaze = if (sampled.lookAt == null or gaze_type != "BlendShape") {} else legacy_gaze.expression_weights(target.document,
        sampled.lookAt.yaw,sampled.lookAt.pitch)^
    let eyes = if (sampled.lookAt == null or gaze_type != "Bone") [] else legacy_gaze.bone_rotations(target.document,
        sampled.lookAt.yaw,sampled.lookAt.pitch)^
    let names = v0.expression_names(target.document)^
    let available_gaze = map([for (key, weight in gaze where contains(names,string(key)^)^) (string(key)^,weight)])
    let values = {*:sampled.expressions,*:available_gaze}
    let poses = [for (node in sampled.nodes) legacy_pose(node,target.document.json.nodes[node.node])^]
    let eye_nodes = [for (eye in eyes) eye.node]
    let base_rotations = [*[for (node in poses where (node.rotation != null or node.translation != null) and not contains(eye_nodes,node.node)^)
        {node:node.node,rotation:if (node.rotation == null) [0,0,0,1] else node.rotation}],*eyes]
    let positions = map([for (node in poses where node.translation != null) (string(node.node)^,node.translation)])
    let pose = map([for (node in base_rotations) (string(node.node)^,{rotation:node.rotation,
        *:(if (positions[string(node.node)^] == null) {} else {translation:positions[string(node.node)^]})})])
    let transform = target.scene.quaternion
    let has_spring = target.document.json.extensions.VRM.secondaryAnimation != null
    let checked_transform = if (options.springs == true and has_spring and
        (target.scene.rotation != null or target.scene.matrix != null or target.scene.scale != null or
         (transform != null and transform != [0,0,0,1] and transform != [0,1,0,0])))
        raise error("vrm 0: spring playback requires an identity or forward-rotation scene transform")
    let spring_document = if (options.springs == true) legacy_spring.project(target.document,transform == [0,1,0,0])^ else null
    let steps = if (options["spring-steps"] == null) 0 else options["spring-steps"]
    let checked_steps = if (not (steps is int and steps >= 0 and steps <= 3)) raise error("vrm 0: invalid spring step count")
    let springs = if (options.springs != true) {states:null,rotations:[]}
        else if (options["spring-states"] == null) vrm.spring_initialize_all(spring_document,pose)^
        else if (steps == 0) {states:options["spring-states"],rotations:options["spring-rotations"]}
        else vrma.advance_springs(spring_document,pose,options["spring-states"],steps)^
    let spring_rotations = if (springs.rotations == null) [] else springs.rotations
    let spring_nodes = [for (node in spring_rotations) node.node]
    let rotations = [*[for (node in base_rotations where not contains(spring_nodes,node.node)^) node],*spring_rotations]
    let targets = vrm.constraint_targets(target,rotations)^
    let pose_edits = [for (node in targets) *[{id:node.id,attribute:"quaternion",value:node.rotation},
        *(if (positions[string(node.node)^] == null) [] else [{id:node.id,attribute:"position",value:positions[string(node.node)^]}])]]
    let changes = v0.expression_updates(target,values)^;
    {changes:[*pose_edits,*expression.edits(changes)],states:springs.states,rotations:spring_rotations}
}
pub fn target_edits(animation: map, target: map, clip_index: int, seconds) array^ =>
    target_frame(animation,target,clip_index,seconds)^.changes
pub pn apply_sample(owner, animation: map, target: map, clip_index: int, seconds) {
    let changes = target_edits(animation,target,clip_index,seconds)^
    return expression.apply_edits(owner,changes)
}
pub pn apply_frame(owner, animation: map, target: map, clip_index: int, seconds, options = {}) {
    let prepared = target_frame(animation,target,clip_index,seconds,options)^
    let applied = expression.apply_edits(owner,prepared.changes)^
    return {states:prepared.states,rotations:prepared.rotations}
}
