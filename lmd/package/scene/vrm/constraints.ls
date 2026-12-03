// D9.3.4: glTF source node indices bind constraints independently of names.
import p: .projection
import t: lambda.scene.transform
import model: lambda.scene.model
import scene_dom: lambda.scene.dom
import spring: .spring
import v: lambda.scene.camera

// Source and runtime use the same axis and weight bounds; extensions are retained separately.
pub fn source_parameters_valid(kind, spec) bool^ {
    if (not (spec is map) or not contains(["roll","aim","rotation"],kind)^) false else {
        let keys = [for (key,value in spec) string(key)^]
        let weight_valid = not contains(keys,"weight")^ or (t.numeric(spec.weight) and spec.weight >= 0 and spec.weight <= 1)
        let axis_valid = if (kind == "roll") contains(["X","Y","Z"],spec.rollAxis)^
            else if (kind == "aim") contains(["PositiveX","NegativeX","PositiveY","NegativeY","PositiveZ","NegativeZ"],spec.aimAxis)^
            else true;
        weight_valid and axis_valid
    }
}
fn entry(node, index, count) any^ {
    let extensions = node.extensions
    let ext = if (extensions is map) extensions["VRMC_node_constraint"] else null;
    if (ext == null) null else {
        let constraint = ext.constraint
        let checked = if (not (ext is map and ext.specVersion == "1.0" and constraint is map))
            raise error("vrm constraint: expected VRMC_node_constraint 1.0")
        let kinds = [for (kind in ["roll","aim","rotation"] where constraint[kind] != null) kind]
        let checked_kind = if (len(kinds) != 1) raise error("vrm constraint: expected exactly one constraint")
        let kind = kinds[0], spec = constraint[kind]
        let weight = if (spec.weight == null) 1 else spec.weight
        let checked_spec = if (not (spec is map and spec.source is int and spec.source >= 0 and spec.source < count and
            spec.source != index and source_parameters_valid(kind,spec)^))
            raise error("vrm constraint: invalid source, axis or weight")
        let axis = if (kind == "roll") spec.rollAxis else if (kind == "aim") spec.aimAxis else null
        let unsupported = if (ext.extensions != null or constraint.extensions != null or spec.extensions != null)
            raise error("vrm constraint: unsupported extension");
        {node:index,source:spec.source,kind:kind,axis:axis,weight:weight}
    }
}
// The source's ancestors, and an aim destination's parent, must be updated first.
fn depends(target, candidate, parents, count) bool^ =>
    p.descends_from(target.source,candidate.node,parents,count)^ or
    (target.kind == "aim" and p.descends_from(parents[string(target.node)^],candidate.node,parents,count)^)
fn order(pending, done, parents, count) array^ {
    if (len(pending) == 0) done else {
        let ready = [for (candidate in pending where not any([for (other in pending) depends(candidate,other,parents,count)^])) candidate]
        let checked = if (len(ready) == 0) raise error("vrm constraint: cyclic dependency")
        let ready_nodes = [for (candidate in ready) candidate.node]
        let rest = [for (candidate in pending where not contains(ready_nodes,candidate.node)^) candidate];
        order(rest,[*done,*ready],parents,count)^
    }
}
pub fn profile(document: element) array^ {
    let json = if (name(document) == 'glb-document' and document.json is map) document.json
        else raise error("vrm constraint: expected a GLB document")
    let nodes = if (json.nodes == null) [] else json.nodes
    let parents = if (nodes is array and len(nodes) == 0) {} else p.parents(nodes)^
    let found = [for (i in 0 to len(nodes)^ - 1, let value = entry(nodes[i],i,len(nodes)^)^ where value != null) value];
    order(found,[],parents,len(nodes)^)^
}

fn unit_quaternion(q) bool^ => t.vector(q,4)^ and abs(sum([for (x in q) x*x])-1) < 0.00001
fn axis(name) array^ {
    if (name == "X" or name == "PositiveX") [1,0,0]
    else if (name == "NegativeX") [-1,0,0]
    else if (name == "Y" or name == "PositiveY") [0,1,0]
    else if (name == "NegativeY") [0,-1,0]
    else if (name == "Z" or name == "PositiveZ") [0,0,1]
    else if (name == "NegativeZ") [0,0,-1]
    else raise error("vrm constraint: invalid axis")
}
fn direction(vector) array^ {
    let n = sqrt(v.dot(vector,vector));
    if (n == 0) raise error("vrm constraint: aim direction is undefined") else v.times(vector,1/n)
}
// All quaternions are local except parentWorld; positions use the same world space.
pub fn evaluate(constraint: map, frame: map) array^ {
    let kind = constraint.kind, weight = constraint.weight, dst = frame.dstRest
    let checked = if (not contains(["rotation","roll","aim"],kind)^ or not t.numeric(weight) or
        weight < 0 or weight > 1 or not unit_quaternion(dst)^) raise error("vrm constraint: invalid frame")
    let src = frame.srcRotation, src_rest = frame.srcRest
    let source_checked = if (kind != "aim" and (not unit_quaternion(src)^ or not unit_quaternion(src_rest)^))
        raise error("vrm constraint: invalid source rotation")
    let aim_checked = if (kind == "aim" and (not unit_quaternion(frame.parentWorld)^ or
        not t.vector(frame.srcPosition,3)^ or not t.vector(frame.dstPosition,3)^))
        raise error("vrm constraint: invalid aim frame")
    let goal = if (kind == "rotation") t.quaternion_multiply(dst,
        t.quaternion_multiply(t.quaternion_inverse(src_rest),src))
    else if (kind == "roll") {
        let local = t.quaternion_multiply(t.quaternion_multiply(t.quaternion_inverse(dst),src),
            t.quaternion_multiply(t.quaternion_inverse(src_rest),dst))
        let basis = axis(constraint.axis)^
        let rotated = t.quaternion_rotate(local,basis)
        let correction = spring.between(rotated,basis)^;
        t.quaternion_multiply(t.quaternion_multiply(dst,correction),local)
    } else {
        let parent = frame.parentWorld
        let from = t.quaternion_rotate(parent,t.quaternion_rotate(dst,axis(constraint.axis)^))
        let toward = direction(v.subtract(frame.srcPosition,frame.dstPosition))^
        let correction = spring.between(from,toward)^;
        t.quaternion_multiply(t.quaternion_multiply(t.quaternion_multiply(t.quaternion_inverse(parent),correction),parent),dst)
    };
    t.quaternion_slerp(dst,t.quaternion_normalize(goal),weight)^
}

// The host derives each frame from prior constrained rotations in dependency order.
fn evaluate_ordered(profile, frame_at, index, rotations) array^ {
    if (index >= len(profile)^) rotations else {
        let constraint = profile[index]
        let frame = frame_at(constraint,rotations)^
        let checked = if (not (constraint is map and frame is map)) raise error("vrm constraint: invalid frame callback result")
        let rotation = evaluate(constraint,frame)^;
        evaluate_ordered(profile,frame_at,index+1,[*rotations,{node:constraint.node,rotation:rotation}])^
    }
}
pub fn evaluate_all(profile: array, frame_at) array^ {
    let checked = if (not (frame_at is fn)) raise error("vrm constraint: expected a frame callback");
    evaluate_ordered(profile,frame_at,0,[])^
}

// Primitive children share a source index but inherit their enclosing node's transform.
pub fn targets(loaded: map, rotations: array) array^ {
    let document = loaded.document
    let scene = loaded.scene
    let source = document.json.nodes
    let checked = if (not (document is element and scene is element and source is array))
        raise error("vrm constraint: expected a loaded scene")
    let indices = [for (item in rotations) item.node]
    let invalid = [for (item in rotations where not (item is map and item.node is int and item.node >= 0 and
        item.node < len(source)^ and unit_quaternion(item.rotation)^)) item]
    let checked_input = if (len(invalid) > 0 or len(unique(indices)) != len(indices))
        raise error("vrm constraint: invalid or duplicate rotation")
    let nodes = model.nodes(scene)^
    let groups = [for (item in rotations, let matches = [for (node in nodes where
        node["gltf-node"] == item.node and contains(['group','bone','bone-group'],name(node)^)^) node])
        {item:item,matches:matches}]
    let missing = [for (group in groups where len(group.matches)^ == 0 or any([for (node in group.matches)
        not (node.id is string) or node.matrix != null])) group.item.node]
    let checked_matches = if (len(missing) > 0) raise error("vrm constraint: node projection is incomplete or uses a matrix");
    [for (group in groups) for (node in group.matches) {id:node.id,node:group.item.node,rotation:group.item.rotation}]
}
pub pn apply_targets(owner, loaded: map, rotations: array) {
    let updates = targets(loaded,rotations)^
    let elements = [for (update in updates) scene_dom.node(owner,update.id)]
    if (any([for (target in elements) target == null])) raise error("vrm constraint: scene target is missing")
    if (len(updates) > 0) {
        for (i in 0 to len(updates) - 1) scene_dom.attr(elements[i],"quaternion",updates[i].rotation)^
    }
    return len(updates)
}

// Resolve source-local TRS; matrix nodes need decomposition not yet represented here.
pub fn local_trs(nodes, index, pose) map^ {
    let node = nodes[index]
    let override = pose[string(index)^]
    let checked = if (not (node is map) or node.matrix != null or (override != null and not (override is map)))
        raise error("vrm constraint: source matrix or pose is unsupported")
    let translation = if (override.translation != null) override.translation else if (node.translation != null) node.translation else [0,0,0]
    let rotation = if (override.rotation != null) override.rotation else if (node.rotation != null) node.rotation else [0,0,0,1]
    let scale = if (override.scale != null) override.scale else if (node.scale != null) node.scale else [1,1,1]
    let checked_trs = if (not t.vector(translation,3)^ or not unit_quaternion(rotation)^ or not t.vector(scale,3)^ or
        any([for (component in scale) component <= 0])) raise error("vrm constraint: invalid source TRS");
    {translation:translation,rotation:rotation,scale:scale}
}
// Compose first: nonuniform ancestors can introduce shear into a world frame.
pub fn world_matrix(nodes, parents, index, pose, remaining) array^ {
    if (index == null) [1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]
    else if (remaining < 0) raise error("vrm constraint: cyclic node hierarchy")
    else {
        let local = local_trs(nodes,index,pose)^
        let parent = world_matrix(nodes,parents,parents[string(index)^],pose,remaining-1)^;
        t.multiply(parent,t.compose(local.translation,local.rotation,local.scale))^
    }
}
fn aim_world(nodes, parents, index, pose, count) map^ {
    let matrix = world_matrix(nodes,parents,index,pose,count)^;
    {matrix:matrix,rotation:t.quaternion_from_matrix(matrix)^}
}
// Quaternion ancestry is exact for positive uniform scale; reject shear-prone parent transforms.
pub fn world_trs(nodes, parents, index, pose, remaining) map^ {
    if (index == null) {matrix:[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],rotation:[0,0,0,1]}
    else if (remaining < 0) raise error("vrm constraint: cyclic node hierarchy")
    else {
        let local = local_trs(nodes,index,pose)^
        let checked_scale = if (local.scale[0] != local.scale[1] or local.scale[1] != local.scale[2])
            raise error("vrm constraint: nonuniform scale is unsupported for world frames")
        let parent = world_trs(nodes,parents,parents[string(index)^],pose,remaining-1)^;
        {matrix:t.multiply(parent.matrix,t.compose(local.translation,local.rotation,local.scale))^,
            rotation:t.quaternion_multiply(parent.rotation,local.rotation)}
    }
}
fn solve_ordered(profile, nodes, parents, pose, index, rotations) array^ {
    if (index >= len(profile)^) rotations else {
        let constraint = profile[index]
        let src_rest = local_trs(nodes,constraint.source,{})^
        let dst_rest = local_trs(nodes,constraint.node,{})^
        let src_live = local_trs(nodes,constraint.source,pose)^
        let src_world = if (constraint.kind == "aim") aim_world(nodes,parents,constraint.source,pose,len(nodes)^)^ else null
        let dst_world = if (constraint.kind == "aim") aim_world(nodes,parents,constraint.node,pose,len(nodes)^)^ else null
        let parent = if (constraint.kind == "aim") aim_world(nodes,parents,parents[string(constraint.node)^],pose,len(nodes)^)^ else null
        let frame = {srcRest:src_rest.rotation,srcRotation:src_live.rotation,dstRest:dst_rest.rotation,
            parentWorld:parent.rotation,srcPosition:if (src_world == null) null else t.point(src_world.matrix,[0,0,0])^,
            dstPosition:if (dst_world == null) null else t.point(dst_world.matrix,[0,0,0])^}
        let rotation = evaluate(constraint,frame)^
        let key = string(constraint.node)^
        let previous = if (pose[key] == null) {} else pose[key]
        let next_pose = {*:pose,*:map([(key,{*:previous,rotation:rotation})])};
        solve_ordered(profile,nodes,parents,next_pose,index+1,[*rotations,{node:constraint.node,rotation:rotation}])^
    }
}
// Pose keys are source node indices; each optional value contains local translation, rotation or scale.
pub fn validate_pose(nodes, pose: map) bool^ {
    let node_count = if (nodes == null) 0 else len(nodes)^
    let keys = [for (i in 0 to node_count-1) string(i)^]
    let invalid = [for (key, value in pose where not contains(keys,string(key)^)^ or not (value is map) or
        any([for (field, component in value) not contains(["translation","rotation","scale"],string(field)^)^])) key]
    let checked_pose = if (len(invalid) > 0) raise error("vrm constraint: invalid pose node or field")
    let checked_values = [for (i in 0 to node_count-1 where contains([for (key, value in pose) string(key)^],string(i)^)^)
        local_trs(nodes,i,pose)^];
    true
}
pub fn solve(document: element, pose: map) array^ {
    let ordered = profile(document)^
    let nodes = document.json.nodes
    let node_count = if (nodes == null) 0 else len(nodes)^
    let checked_pose = validate_pose(nodes,pose)^
    let parents = if (node_count == 0) {} else p.parents(nodes)^;
    solve_ordered(ordered,nodes,parents,pose,0,[])^
}
