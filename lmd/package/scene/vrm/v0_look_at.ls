// D9.3.4: VRM 0.x blend-shape look-at uses its legacy degree maps.
import look: .look_at
import animation: lambda.scene.animation
import frames: .constraints
import graph: .projection
import transform: lambda.scene.transform
import v0: .v0

fn range_map(source, angle, default_scale) number^ {
    let checked = if (source != null and not (source is map)) raise error("vrm 0: invalid look-at degree map")
    let extensions = if (source.extensions != null) raise error("vrm 0: extended look-at degree map is unsupported")
    let maximum = if (source.xRange == null) 90 else source.xRange
    let scale = if (source.yRange == null) default_scale else source.yRange
    let linear = look.range_map({inputMaxValue:maximum,outputScale:scale},angle,default_scale,false,true)^
    let curve = source.curve;
    if (curve == null) linear else {
        // VRM 0 stores Unity keyframes as time, value, in-tangent, out-tangent.
        let valid = if (not (curve is array) or len(curve)^ == 0 or len(curve)^ % 4 != 0 or
            not all([for (value in curve) transform.numeric(value)^])) raise error("vrm 0: invalid look-at curve")
        let keys = len(curve)^ div 4
        let times = [for (i in 0 to keys-1) curve[4*i]]
        let values = [for (i in 0 to keys-1) curve[4*i+1]]
        let input = if (maximum == 0) (if (angle == 0) 0 else 1) else abs(angle)/maximum
        let track = animation.track("look.curve",times,values,'number',{
            interpolation:'hermite','in-tangents':[for (i in 0 to keys-1) curve[4*i+2]],
            'out-tangents':[for (i in 0 to keys-1) curve[4*i+3]]})
        let sampled = animation.sample(track,input) ^ { raise error("vrm 0: invalid look-at curve keys") }
        let result = sampled[0]*scale
        let finite = if (not transform.numeric(result)^) raise error("vrm 0: invalid look-at curve result");
        result
    }
}
fn ranges(document: element, kind, yaw, pitch) map^ {
    let first = document.json.extensions.VRM.firstPerson
    let expected = if (kind == "expression") "BlendShape" else "Bone"
    let checked = if (not (first is map) or first.lookAtTypeName != expected)
        raise error("vrm 0: VRMA look-at requires a supported legacy look-at type")
    let checked_angles = if (not (transform.numeric(yaw)^ and transform.numeric(pitch)^))
        raise error("vrm 0: invalid look-at angles")
    let scale = if (kind == "expression") 1 else 10
    {inner:range_map(first.lookAtHorizontalInner,yaw,scale)^,outer:range_map(first.lookAtHorizontalOuter,yaw,scale)^,
        up:range_map(first.lookAtVerticalUp,pitch,scale)^,down:range_map(first.lookAtVerticalDown,pitch,scale)^}
}
pub fn expression_weights(document: element, yaw, pitch) map^ {
    let mapped = ranges(document,"expression",yaw,pitch)^;
    look.expression_from_ranges(yaw,pitch,mapped.outer,mapped.up,mapped.down)
}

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
    let rest_frames = {*:map(eyes),faceWorld:[0,1,0,0]}
    let mapped = ranges(document,"bone",yaw,pitch)^;
    look.bone_rotations_from_ranges(roles,yaw,pitch,rest_frames,mapped.inner,mapped.outer,mapped.up,mapped.down)^
}
