// D9.3.4: expand legacy spring roots into the shared source-indexed spring profile.
import glb: lambda.scene.glb
import graph: .projection
import t: lambda.scene.transform
import spring_document: .spring_document

fn direction(value, fallback, reverse_z = false) array^ {
    let checked = if (value != null and not (value is map)) raise error("vrm 0: invalid spring vector")
    let result = if (value == null) fallback else [if (value.x == null) 0 else value.x,
        if (value.y == null) 0 else value.y,if (value.z == null) 0 else value.z]
    let valid = if (not t.vector(result,3)^) raise error("vrm 0: invalid spring vector");
    if (reverse_z) [result[0],result[1],0-result[2]] else result
}
// A source node follows its first child; additional branches start independent chains.
fn paths(nodes, index, remaining) array^ {
    let checked = if (remaining < 0 or not (index is int and index >= 0 and index < len(nodes)^))
        raise error("vrm 0: invalid spring hierarchy")
    let node = nodes[index]
    let children = if (node.children == null) [] else node.children
    let valid = if (not (node is map and children is array) or node.mesh != null or node.skin != null)
        raise error("vrm 0: spring nodes with meshes or invalid children are unsupported");
    if (len(children) == 0) [[index]] else {
        let branches = [for (child in children) *paths(nodes,child,remaining-1)^];
        [[index,*branches[0]],*slice(branches,1,len(branches)^)^]
    }
}
fn tail_offset(node) array^ {
    let position = if (node.translation == null) [0,0,0] else node.translation
    let checked = if (not t.vector(position,3)^) raise error("vrm 0: invalid spring tail")
    let length = sqrt(sum([for (v in position) v*v]))
    let nonzero = if (length == 0) raise error("vrm 0: terminal spring node needs a nonzero translation");
    [for (v in position) 0.07*v/length]
}
fn group_colliders(group, count) array^ {
    let entries = if (group.colliders == null) [] else group.colliders
    let checked = if (not (group is map and group.node is int and group.node >= 0 and group.node < count and entries is array))
        raise error("vrm 0: invalid collider group");
    [for (entry in entries) {node:group.node,shape:{sphere:{offset:direction(entry.offset,[0,0,0],true)^,
        radius:if (entry.radius == null) 0 else entry.radius}}}]
}
pub fn project(document: element, reverse_forward = false) element^ {
    let json = document.json
    let legacy = json.extensions.VRM.secondaryAnimation;
    if (legacy == null) document else {
        let checked = if (not (legacy is map)) raise error("vrm 0: invalid secondary animation")
        let nodes = if (json.nodes == null) [] else json.nodes
        let groups = if (legacy.boneGroups == null) [] else legacy.boneGroups
        let collider_groups = if (legacy.colliderGroups == null) [] else legacy.colliderGroups
        let arrays = if (not (nodes is array and groups is array and collider_groups is array))
            raise error("vrm 0: invalid spring arrays")
        let parents = graph.parents(nodes)^
        let expanded = [for (group in groups, let roots = if (group.bones == null) [] else group.bones,
            let valid = if (not (group is map and roots is array)) raise error("vrm 0: invalid spring group"))
            for (root in roots) for (path in paths(nodes,root,len(nodes)^)^) {group:group,path:path}]
        let leaves = unique([for (item in expanded) item.path[len(item.path)^-1]])
        let leaf_indices = map([for (i,leaf in leaves) (string(leaf)^,len(nodes)^+i)])
        let augmented = [for (i,node in nodes) if (leaf_indices[string(i)^] == null) node
            else {*:node,children:[leaf_indices[string(i)^]]}]
        let tails = [for (leaf in leaves) {translation:tail_offset(nodes[leaf])^}]
        let all_colliders = [for (group in collider_groups) group_colliders(group,len(nodes)^)^]
        let colliders = [for (items in all_colliders) *items]
        let collider_ranges = [for (i,items in all_colliders, let start = sum([for (j in 0 to i-1) len(all_colliders[j])^]))
            if (len(items) == 0) [] else [for (j in 0 to len(items)^-1) start+j]]
        let empty_groups = if (any([for (items in collider_ranges) len(items) == 0]))
            raise error("vrm 0: empty collider groups are unsupported")
        let mapped_groups = [for (items in collider_ranges) {colliders:items}]
        let springs = [for (item in expanded,
            let group = item.group, let leaf = item.path[len(item.path)^-1],
            let source_gravity = direction(group.gravityDir,[0,-1,0])^,
            let gravity = if (reverse_forward) [0-source_gravity[0],source_gravity[1],0-source_gravity[2]] else source_gravity,
            let settings = {stiffness:if (group.stiffiness == null) 1 else group.stiffiness,
                dragForce:if (group.dragForce == null) 0.4 else group.dragForce,
                gravityPower:if (group.gravityPower == null) 0 else group.gravityPower,
                gravityDir:gravity,hitRadius:if (group.hitRadius == null) 0 else group.hitRadius})
            {joints:[*[for (index in item.path) {*:settings,node:index}],{node:leaf_indices[string(leaf)^]}],
             *:(if (group.center == null or group.center == -1) {} else {center:group.center}),
             *:(if (group.colliderGroups == null or len(group.colliderGroups)^ == 0) {} else {colliderGroups:group.colliderGroups})}]
        let extension = {specVersion:"1.0",*: (if (len(colliders) == 0) {} else {colliders:colliders}),
            *:(if (len(mapped_groups) == 0) {} else {colliderGroups:mapped_groups}),
            *:(if (len(springs) == 0) {} else {springs:springs})};
        glb.replace_json(document,{*:json,nodes:[*augmented,*tails],
            extensions:{*:json.extensions,VRMC_springBone:extension}})^
    }
}

// VRM 0 traverses every child and shares settings across a whole bone group.
pub fn unproject(document: element) map^ {
    let json = document.json, nodes = json.nodes
    let profile = spring_document.profile(document)^
    let checked = if (profile == null or not (nodes is array)) raise error("vrm 0: expected current spring profile")
    let chains = profile.springs, colliders = profile.colliders, groups = profile.colliderGroups
    let invalid_chain = [for (chain in chains where len(chain.joints)^ < 2) chain]
    let checked_chains = if (len(invalid_chain) > 0) raise error("vrm 0: spring requires a terminal joint")
    let terminals = [for (chain in chains) chain.joints[len(chain.joints)^-1].node]
    let paths = [for (chain in chains) for (i in 0 to len(chain.joints)^-2,
        let current = chain.joints[i].node, let next = chain.joints[i+1].node,
        let children = if (nodes[current].children == null) [] else nodes[current].children
        where children != [next] or nodes[current].mesh != null or nodes[current].skin != null) current]
    let invalid_terminal = [for (index in terminals, let node = nodes[index],
        let children = if (node.children == null) [] else node.children
        where not (children is array and len(children)^ == 0) or node.mesh != null or node.skin != null or node.camera != null) index]
    let terminal_offsets = [for (index in terminals) tail_offset(nodes[index])^]
    let skins = if (json.skins == null) [] else json.skins
    let checked_skins = if (not (skins is array) or any([for (skin in skins)
        not (skin is map and skin.joints is array) or any([for (joint in skin.joints)
            not (joint is int and joint >= 0 and joint < len(nodes)^)]) or
        (skin.skeleton != null and not (skin.skeleton is int and skin.skeleton >= 0 and skin.skeleton < len(nodes)^))]))
        raise error("vrm 0: skin references cannot be checked safely")
    let role_nodes = [for (role,bone in json.extensions.VRMC_vrm.humanoid.humanBones) bone.node]
    let referenced = [for (index in terminals where contains(role_nodes,index)^ or
        any([for (skin in skins) skin.skeleton == index or (skin.joints is array and contains(skin.joints,index)^)]) or
        any([for (collider in colliders) collider.node == index])) index]
    let animated = glb.animation_targets_nodes(json,terminals)^
    let checked_graph = if (len(paths) > 0 or len(invalid_terminal) > 0 or len(referenced) > 0 or animated)
        raise error("vrm 0: spring traversal or terminal node is not representable")
    let unequal = [for (chain in chains, let first = chain.joints[0].settings)
        for (i in 0 to len(chain.joints)^-2 where chain.joints[i].settings != first) i]
    let checked_settings = if (len(unequal) > 0) raise error("vrm 0: spring joint settings must match")
    let selected = unique([for (group in groups) for (index in group.colliders) index])
    let unmapped = if (len(selected) != len(colliders)) raise error("vrm 0: ungrouped spring collider is unsupported")
    let legacy_groups = [for (group in groups, let entries = [for (index in group.colliders) colliders[index]],
        let node = entries[0].node,
        let checked = if (any([for (entry in entries) entry.type != "sphere" or entry.node != node]))
            raise error("vrm 0: collider groups need spheres on one node"))
        {node:node,colliders:[for (entry in entries) {offset:{x:entry.offset[0],y:entry.offset[1],z:0-entry.offset[2]},radius:entry.radius}]}]
    let legacy_chains = [for (chain in chains, let settings = chain.joints[0].settings)
        {bones:[chain.joints[0].node],stiffiness:settings.stiffness,dragForce:settings.dragForce,
            gravityPower:settings.gravityPower,gravityDir:{x:settings.gravityDir[0],y:settings.gravityDir[1],z:settings.gravityDir[2]},
            hitRadius:settings.hitRadius,*:(if (chain.center == null) {} else {center:chain.center}),
            *:(if (chain.name == null) {} else {comment:chain.name}),
            *:(if (len(chain.colliderGroups) == 0) {} else {colliderGroups:chain.colliderGroups})}];
    {boneGroups:legacy_chains,colliderGroups:legacy_groups}
}
