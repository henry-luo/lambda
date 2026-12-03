// D9.3.4: VRM 0.x blend-shape look-at uses its legacy degree maps.
import glb: lambda.scene.glb
import look: .look_at
import frames: .constraints
import graph: .projection
import transform: lambda.scene.transform
import v0: .v0

fn range_map(source, default_scale) map^ {
    let checked = if (source != null and not (source is map)) raise error("vrm 0: invalid look-at degree map")
    let supported_curve = if (source.curve != null and source.curve != [0,0,0,1,1,1,1,0])
        raise error("vrm 0: nonlinear look-at curves are unsupported");
    {inputMaxValue:if (source.xRange == null) 90 else source.xRange,
     outputScale:if (source.yRange == null) default_scale else source.yRange}
}
fn converted(document: element, kind) element^ {
    let first = document.json.extensions.VRM.firstPerson
    let expected = if (kind == "expression") "BlendShape" else "Bone"
    let checked = if (not (first is map) or first.lookAtTypeName != expected)
        raise error("vrm 0: VRMA look-at requires a supported legacy look-at type")
    let scale = if (kind == "expression") 1 else 10
    let configuration = {type:kind,rangeMapHorizontalInner:range_map(first.lookAtHorizontalInner,scale)^,
        rangeMapHorizontalOuter:range_map(first.lookAtHorizontalOuter,scale)^,
        rangeMapVerticalUp:range_map(first.lookAtVerticalUp,scale)^,rangeMapVerticalDown:range_map(first.lookAtVerticalDown,scale)^}
    let checked_vertical = if (kind == "bone" and configuration.rangeMapVerticalUp != configuration.rangeMapVerticalDown)
        raise error("vrm 0: asymmetric vertical bone gaze is unsupported")
    let json = document.json
    glb.replace_json(document,{*:json,extensions:{*:json.extensions,VRMC_vrm:{lookAt:configuration}}})^
}
pub fn expression_weights(document: element, yaw, pitch) map^ =>
    look.expression_weights(converted(document,"expression")^,yaw,pitch)^

// Eye rest-parent frames follow the retained hierarchy before the viewer's outer rotation.
pub fn bone_rotations(document: element, yaw, pitch) array^ {
    let nodes = document.json.nodes
    let roles = v0.humanoid_nodes(document)^
    let parents = graph.parents(nodes)^
    let mapped_eyes = [for (role in ["leftEye","rightEye"] where roles[role] != null) role]
    let eyes = [for (role in mapped_eyes, let index = roles[role], let parent = parents[string(index)^],
        let rest = frames.local_trs(nodes,index,{})^,
        let world = frames.world_matrix(nodes,parents,parent,{},len(nodes)^)^)
        (role,{rest:rest.rotation,parentWorld:transform.quaternion_from_matrix(world)^})]
    let rest_frames = {*:map(eyes),faceWorld:[0,1,0,0]};
    look.bone_rotations(converted(document,"bone")^,roles,yaw,pitch,rest_frames)^
}
