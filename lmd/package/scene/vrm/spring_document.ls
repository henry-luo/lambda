// D9.3.4: interpret source identities while retaining the original VRM document.
import p: .projection
import spring: .spring
import t: lambda.scene.transform

fn indices(value, count, label) array^ {
    if (not (value is array) or len(value) == 0 or
        any([for (i in value) not (i is int and i >= 0 and i < count)]))
        raise error("vrm spring: invalid " ++ label)
    else value
}
fn optional_array(value, label) array^ {
    if (value == null) [] else if (value is array and len(value) > 0) value
    else raise error("vrm spring: invalid " ++ label)
}
fn collider(source, count) map^ {
    let shape = source.shape
    let checked = if (not (source is map and source.node is int and source.node >= 0 and source.node < count and
        shape is map and ((shape.sphere is map and shape.capsule == null) or
        (shape.capsule is map and shape.sphere == null))) or not spring.source_collider_shape_valid(shape)^)
        raise error("vrm spring: invalid collider")
    let kind = if (shape.sphere != null) "sphere" else "capsule"
    let data = shape[kind]
    let unsupported = if (source.extensions != null or shape.extensions != null or data.extensions != null)
        raise error("vrm spring: unsupported collider extension")
    let offset = if (data.offset == null) [0,0,0] else data.offset
    let tail = if (data.tail == null) [0,0,0] else data.tail
    let radius = if (data.radius == null) 0 else data.radius
    let checked_data = if (not t.vector(offset,3)^ or not t.vector(tail,3)^ or
        not t.numeric(radius) or radius < 0) raise error("vrm spring: invalid collider shape");
    {node:source.node,type:kind,offset:offset,tail:tail,radius:radius}
}
fn joint(source, count) map^ {
    let checked = if (not (source is map and source.node is int and source.node >= 0 and source.node < count))
        raise error("vrm spring: invalid joint")
    let unsupported = if (source.extensions != null) raise error("vrm spring: unsupported joint extension")
    let settings = spring.settings({stiffness:source.stiffness,dragForce:source.dragForce,
        gravityDir:source.gravityDir,gravityPower:source.gravityPower,hitRadius:source.hitRadius})^;
    {node:source.node,settings:settings}
}
fn group(source, count) map^ {
    let checked = if (not (source is map) or (source.name != null and not (source.name is string)))
        raise error("vrm spring: invalid collider group")
    let unsupported = if (source.extensions != null) raise error("vrm spring: unsupported collider group extension");
    {name:source.name,colliders:indices(source.colliders,count,"collider indices")^}
}
fn chain(source, count, group_count, parents) map^ {
    let checked = if (not (source is map) or (source.name != null and not (source.name is string)))
        raise error("vrm spring: invalid spring")
    let unsupported = if (source.extensions != null) raise error("vrm spring: unsupported spring extension")
    let raw = indices([for (j in optional_array(source.joints,"joints")^) j.node],count,"joints")^
    let joints = [for (j in source.joints) joint(j,count)^]
    let groups = if (source.colliderGroups == null) [] else indices(source.colliderGroups,group_count,"collider group indices")^
    let bad_pairs = [for (i in 1 to len(raw)^ - 1 where raw[i] == raw[i-1] or
        not p.descends_from(raw[i],raw[i-1],parents,count)^) i]
    let checked_pairs = if (len(bad_pairs) > 0) raise error("vrm spring: invalid joint ancestry")
    let center = source.center
    let checked_center = if (center != null and not (center is int and center >= 0 and center < count and
        p.descends_from(raw[0],center,parents,count)^)) raise error("vrm spring: invalid center ancestry");
    {name:source.name,joints:joints,colliderGroups:groups,center:center}
}
// Include skipped nodes in overlap checks, as they belong to the chain's path.
fn chain_contains(c, node, parents, count) bool^ {
    let first = c.joints[0].node, end_node = c.joints[len(c.joints)^ - 1].node;
    p.descends_from(node,first,parents,count)^ and p.descends_from(end_node,node,parents,count)^
}
pub fn profile(document: element) any^ {
    let json = if (name(document) == 'glb-document' and document.json is map) document.json
        else raise error("vrm spring: expected a GLB document")
    let extension = if (json.extensions is map) json.extensions["VRMC_springBone"] else null;
    if (extension == null) null else {
        let checked = if (not (extension is map) or extension.specVersion != "1.0")
            raise error("vrm spring: expected VRMC_springBone 1.0")
        let unsupported = if (extension.extensions != null) raise error("vrm spring: unsupported extension")
        let nodes = if (json.nodes == null) [] else json.nodes
        let parents = if (nodes is array and len(nodes) == 0) {} else p.parents(nodes)^
        let count = len(nodes)^
        let colliders = [for (c in optional_array(extension.colliders,"colliders")^) collider(c,count)^]
        let groups = [for (g in optional_array(extension.colliderGroups,"collider groups")^) group(g,len(colliders)^)^]
        let chains = [for (s in optional_array(extension.springs,"springs")^) chain(s,count,len(groups)^,parents)^]
        let overlaps = [for (a in 0 to len(chains)^ - 1) for (b in a+1 to len(chains)^ - 1)
            for (node in 0 to count-1 where chain_contains(chains[a],node,parents,count)^ and
                chain_contains(chains[b],node,parents,count)^) node]
        let checked_overlap = if (len(overlaps) > 0) raise error("vrm spring: overlapping chains")
        let centers = [for (i in 0 to len(chains)^ - 1 where chains[i].center != null)
            for (j in 0 to len(chains)^ - 1 where i != j)
            for (joint in chains[j].joints where p.descends_from(chains[i].center,joint.node,parents,count)^) joint.node]
        let checked_centers = if (len(centers) > 0) raise error("vrm spring: center depends on another chain");
        {colliders:colliders,colliderGroups:groups,springs:chains}
    }
}

// Resolve local offsets against caller-supplied live node matrices for the joint kernel.
pub fn world_colliders(profile: map, spring_index: int, matrices: array) array^ {
    let chains = profile.springs, groups = profile.colliderGroups, colliders = profile.colliders
    let checked = if (not (chains is array and groups is array and colliders is array and
        spring_index >= 0 and spring_index < len(chains)^)) raise error("vrm spring: invalid profile or spring index")
    let selection = [for (group_index in chains[spring_index].colliderGroups)
        for (collider_index in groups[group_index].colliders) colliders[collider_index]]
    let missing = [for (c in selection where c.node >= len(matrices)^ or not t.affine(matrices[c.node])^) c.node]
    let checked_matrices = if (len(missing) > 0) raise error("vrm spring: missing collider world matrix");
    [for (c in selection, let matrix = matrices[c.node])
        {type:c.type,center:t.point(matrix,c.offset)^,tail:t.point(matrix,c.tail)^,radius:c.radius}]
}
