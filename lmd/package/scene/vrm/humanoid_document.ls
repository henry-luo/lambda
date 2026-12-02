// D9.3.4: shared VRM and VRMA humanoid source-node validation.
import humanoid: lambda.scene.motion.humanoid
import projection: .projection
import transform: lambda.scene.transform

// VRMC_vrm node identities are glTF indices, not node names.
let required_bones = [for (role in humanoid.required) string(role)]
pub let bone_roles = [for (role in humanoid.roles) string(role)]

// resolve the basic role-to-node mapping; hierarchy and the remaining schema are separate checks.
pub fn nodes(bones, source_nodes) map^ {
    let nodes = if (source_nodes is array) source_nodes else raise error("vrm: glTF nodes are required")
    let node_count = len(nodes)^
    let missing = [for (role in required_bones where bones[role] == null) role]
    let checked_required = if (len(missing) != 0) raise error("vrm: required humanoid bone is missing")
    // unknown properties remain in the document and are not interpreted as humanoid roles.
    let recognized = map([for (role, bone in bones where contains(bone_roles, string(role)^)^) (string(role), bone)])
    let invalid = [for (role, bone in recognized where not (bone is map and bone.node is int and
        bone.node >= 0 and bone.node < node_count)) role]
    let checked_indices = if (len(invalid) != 0) raise error("vrm: humanoid bone has an invalid node index")
    let indices = [for (role, bone in recognized) bone.node]
    let checked_unique = if (len(unique(indices)) != len(indices)) raise error("vrm: humanoid bones must use distinct nodes");
    map([for (role, bone in recognized) (string(role), bone.node)])
}

// Find the nearest mapped humanoid parent while allowing intermediary glTF nodes.
fn ancestor_role(index, parents, by_index, remaining) any^ {
    if (remaining < 0) raise error("vrm: cyclic glTF node hierarchy")
    else if (index == null) null
    else if (by_index[string(index)] != null) by_index[string(index)]
    else ancestor_role(parents[string(index)], parents, by_index, remaining - 1)^
}
fn expected_parent(role, roles) any^ {
    let parent = humanoid.parent_roles[role];
    if (parent == null or roles[parent] != null) parent else expected_parent(parent, roles)^
}

// A matrix represents positive TRS when its nonzero basis is orthogonal and right-handed.
fn positive_matrix(m) bool^ {
    if (not transform.vector(m, 16)^) false
    else if (m[3] != 0 or m[7] != 0 or m[11] != 0 or m[15] != 1) false
    else {
        let lengths = [for (c in 0 to 2) sqrt(sum([for (r in 0 to 2) m[c*4+r] * m[c*4+r]]))];
        if (any([for (length in lengths) length == 0])) false else {
            let dots = [for (pair in [[0,1], [0,2], [1,2]])
                abs(sum([for (r in 0 to 2) (m[pair[0]*4+r] / lengths[pair[0]]) *
                    (m[pair[1]*4+r] / lengths[pair[1]])]))];
            transform.determinant(m)^ > 0 and all([for (dot in dots) dot <= 0.00001])
        }
    }
}

// Validate mapped ancestry, including mandatory optional-bone dependencies.
pub fn hierarchy(nodes, roles) bool^ {
    let parents = projection.parents(nodes)^
    let by_index = map([for (role, index in roles) (string(index), string(role))])
    let missing = [for (role in humanoid.parent_required where roles[role] != null and
        roles[humanoid.parent_roles[role]] == null) role]
    let checked_required = if (len(missing) > 0) raise error("vrm: optional humanoid bone requires its parent")
    let bad_scale = [for (role, index in roles, let scale = nodes[index].scale where
        scale != null and (not transform.vector(scale, 3)^ or any([for (v in scale) v <= 0]))) role]
    let bad_matrix = [for (role, index in roles, let matrix = nodes[index].matrix where
        matrix != null and (nodes[index].translation != null or nodes[index].rotation != null or
            nodes[index].scale != null or not positive_matrix(matrix)^)) role]
    let checked_scale = if (len(bad_scale) > 0 or len(bad_matrix) > 0)
        raise error("vrm: humanoid scale must be positive and matrix transforms must be TRS")
    let wrong = [for (role, index in roles where
        ancestor_role(parents[string(index)^], parents, by_index, len(nodes)^)^ != expected_parent(string(role)^, roles)^) role]
    let checked_hierarchy = if (len(wrong) > 0) raise error("vrm: invalid humanoid bone ancestry");
    true
}

