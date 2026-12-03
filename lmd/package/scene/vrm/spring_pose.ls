// D9.3.4: derive spring frames from retained source-node transforms.
import graph: .projection
import frames: .constraints
import chains: .spring_chain
import source: .spring_document
import t: lambda.scene.transform
import v: lambda.scene.camera

fn frame(nodes, parents, profile, index, pose, node, child, rotations) map^ {
    let updates = map([for (item in rotations, let previous = pose[string(item.node)^])
        (string(item.node)^,{*:(if (previous == null) {} else previous),rotation:item.rotation})])
    let live = {*:pose,*:updates}
    let count = len(nodes)^
    // Springs use full matrices, so their frames need not decompose scaled ancestors.
    let joint = frames.world_matrix(nodes,parents,node,live,count)^
    let tail = frames.world_matrix(nodes,parents,child,live,count)^
    let origin = t.point(joint,[0,0,0])^
    let tail_world = t.point(tail,[0,0,0])^
    let offset = t.point(t.inverse(joint)^,tail_world)^
    let distance = sqrt(v.dot(v.subtract(tail_world,origin),v.subtract(tail_world,origin)))
    let original = frames.local_trs(nodes,node,pose)^
    let center = profile.springs[index].center
    let collider_nodes = [for (group in profile.springs[index].colliderGroups)
        for (i in profile.colliderGroups[group].colliders) profile.colliders[i].node]
    let matrices = [for (i in 0 to count-1) if (contains(collider_nodes,i)^)
        frames.world_matrix(nodes,parents,i,live,count)^ else null];
    {frame:{origin:origin,restWorld:joint,length:distance},child:offset,
     restRotation:original.rotation,center:if (center == null) null else frames.world_matrix(nodes,parents,center,live,count)^,
     matrices:matrices}
}

// The caller owns history and supplies current non-spring poses each frame.
fn run(document, pose, index, states, delta, initializing) map^ {
    let profile = source.profile(document)^
    let checked = if (profile == null or index < 0 or index >= len(profile.springs)^)
        raise error("vrm spring: invalid spring index")
    let nodes = document.json.nodes
    let checked_values = frames.validate_pose(nodes,pose)^
    let parents = graph.parents(nodes)^
    let chain = profile.springs[index]
    let animated = [for (joint in chain.joints where pose[string(joint.node)^].rotation != null) joint.node]
    let checked_pose = if (len(animated) > 0) raise error("vrm spring: animated spring joint rotation is unsupported")
    let frame_at = (segment,node,child,rotations) map^ => frame(nodes,parents,profile,index,pose,node,child,rotations)^;
    if (initializing) chains.initialize(profile,index,frame_at)^
    else chains.step(profile,index,states,frame_at,delta)^
}
pub fn initialize(document: element, pose: map, index: int) map^ => run(document,pose,index,[],0,true)^
pub fn step(document: element, pose: map, index: int, states: array, delta) map^ =>
    run(document,pose,index,states,delta,false)^

// Ancestor joints and collider transforms must be advanced before a dependent chain.
fn dependencies(profile, parents, count, candidate, other) bool^ {
    let chain = profile.springs[candidate]
    let targets = [chain.joints[0].node, *[for (group in chain.colliderGroups)
        for (i in profile.colliderGroups[group].colliders) profile.colliders[i].node]]
    let joints = profile.springs[other].joints;
    if (len(joints)^ < 2) false else any([for (i in 0 to len(joints)^-2) for (node in targets)
        graph.descends_from(node,joints[i].node,parents,count)^])
}
fn order(profile, parents, count, pending, done) array^ {
    if (len(pending) == 0) done else {
        let ready = [for (candidate in pending where not any([for (other in pending where other != candidate)
            dependencies(profile,parents,count,candidate,other)^])) candidate]
        let checked = if (len(ready) == 0) raise error("vrm spring: cyclic chain dependencies")
        let remaining = [for (candidate in pending where not contains(ready,candidate)^) candidate];
        order(profile,parents,count,remaining,[*done,*ready])^
    }
}
fn advance_all(document, profile, indices, pose, states, delta, initializing, at, done, rotations) map^ {
    if (at == len(indices)) {states:done,rotations:rotations} else {
        let index = indices[at]
        let prior = [for (entry in states where entry.index == index) entry.states]
        let checked = if (not initializing and len(prior) != 1) raise error("vrm spring: invalid chain states")
        let updates = map([for (item in rotations, let previous = pose[string(item.node)^])
            (string(item.node)^,{*:(if (previous == null) {} else previous),rotation:item.rotation})])
        let result = run(document,{*:pose,*:updates},index,if (initializing) [] else prior[0],delta,initializing)^;
        advance_all(document,profile,indices,pose,states,delta,initializing,at+1,
            [*done,{index:index,states:result.states}],[*rotations,*result.rotations])^
    }
}
fn all_chains(document, pose, states, delta, initializing) map^ {
    let profile = source.profile(document)^
    let nodes = document.json.nodes
    let checked_values = frames.validate_pose(nodes,pose)^
    let count = if (nodes == null) 0 else len(nodes)^
    let parents = if (count == 0) {} else graph.parents(nodes)^
    let n = if (profile == null) 0 else len(profile.springs)^
    let checked_states = if (not initializing and len(states) != n) raise error("vrm spring: invalid chain states")
    let checked_delta = if (not initializing and (not t.numeric(delta) or delta < 0))
        raise error("vrm spring: invalid time step")
    let indices = if (n == 0) [] else order(profile,parents,count,[for (i in 0 to n-1) i],[])^;
    advance_all(document,profile,indices,pose,states,delta,initializing,0,[],[])^
}
pub fn initialize_all(document: element, pose: map) map^ => all_chains(document,pose,[],0,true)^
pub fn step_all(document: element, pose: map, states: array, delta) map^ =>
    all_chains(document,pose,states,delta,false)^
