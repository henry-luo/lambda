// D9.3.4: validate known source indices without imposing renderer capability limits.
import expression: .expression
import transform: lambda.scene.transform

fn optional_array(value, label, allow_empty = false) array^ {
    if (value == null) [] else if (value is array and (allow_empty or len(value) > 0)) value
    else raise error("vrm references: invalid " ++ label)
}

// Legacy bindings address meshes directly and use -1 for an absent spring center.
pub fn legacy(document: element) bool^ {
    let json = document.json, legacy = json.extensions.VRM
    let nodes = if (json.nodes == null) [] else json.nodes
    let meshes = if (json.meshes == null) [] else json.meshes
    let materials = if (json.materials == null) [] else json.materials
    let checked_arrays = if (not (nodes is array and meshes is array and materials is array))
        raise error("vrm 0 references: invalid glTF arrays")
    let secondary = legacy.secondaryAnimation
    let checked_secondary = if (secondary != null and not (secondary is map)) raise error("vrm 0 references: invalid secondary animation")
    let colliders = optional_array(secondary.colliderGroups,"legacy collider groups",true)^
    let springs = optional_array(secondary.boneGroups,"legacy spring groups",true)^
    let invalid_colliders = [for (entry in colliders where not (entry is map and
        (entry.node == null or index_valid(entry.node,len(nodes)^)^))) entry]
    let checked_colliders = if (len(invalid_colliders) > 0) raise error("vrm 0 references: invalid collider node")
    let invalid_springs = [for (entry in springs where not (entry is map and
        (entry.center == null or entry.center == -1 or index_valid(entry.center,len(nodes)^)^) and
        (entry.bones == null or (entry.bones is array and all([for (node in entry.bones) index_valid(node,len(nodes)^)^])^)) and
        (entry.colliderGroups == null or (entry.colliderGroups is array and
            all([for (index in entry.colliderGroups) index_valid(index,len(colliders)^)^])^)))) entry]
    let checked_springs = if (len(invalid_springs) > 0) raise error("vrm 0 references: invalid spring node or collider group")
    let first = legacy.firstPerson
    let checked_first = if (first != null and not (first is map)) raise error("vrm 0 references: invalid first person")
    let annotations = optional_array(first.meshAnnotations,"legacy mesh annotations",true)^
    let invalid_first = if ((first.firstPersonBone != null and first.firstPersonBone != -1 and
        not index_valid(first.firstPersonBone,len(nodes)^)^) or any([for (entry in annotations)
            not (entry is map and index_valid(entry.mesh,len(meshes)^)^)]))
        raise error("vrm 0 references: invalid first-person node or mesh")
    let master = legacy.blendShapeMaster
    let checked_master = if (master != null and not (master is map)) raise error("vrm 0 references: invalid blend shape master")
    let groups = optional_array(master.blendShapeGroups,"legacy blend shape groups",true)^
    let invalid_groups = if (any([for (group in groups) not (group is map)])) raise error("vrm 0 references: invalid blend shape group")
    let binds = [for (group in groups) *optional_array(group.binds,"legacy morph binds",true)^]
    let checked_binds = [for (bind in binds, let weight = if (bind.weight == null) 100 else bind.weight,
        let valid = if (not (bind is map and transform.numeric(weight)^ and weight >= 0 and weight <= 100))
            raise error("vrm 0 references: invalid blend shape weight"))
        expression.source_mesh_target(meshes,bind.mesh,bind.index)^]
    let material_binds = [for (group in groups) *optional_array(group.materialValues,"legacy material binds",true)^]
    let invalid_material = if (any([for (bind in material_binds) not (bind is map and bind.materialName is string) or
        not any([for (material in materials) material.name == bind.materialName])]))
        raise error("vrm 0 references: material name has no match");
    true
}
pub fn index_valid(value, count) bool => value is int and value >= 0 and value < count

pub fn springs(document: element) bool^ {
    let json = document.json, ext = json.extensions.VRMC_springBone;
    if (ext == null or (ext is map and ext.specVersion != "1.0")) true else {
        let checked = if (not (ext is map and json.nodes is array)) raise error("vrm references: invalid spring extension")
        let nodes = len(json.nodes)^
        let colliders = optional_array(ext.colliders,"spring colliders")^
        let groups = optional_array(ext.colliderGroups,"spring collider groups")^
        let chains = optional_array(ext.springs,"springs")^
        let bad_colliders = [for (entry in colliders where not (entry is map and index_valid(entry.node,nodes)^)) entry]
        let checked_colliders = if (len(bad_colliders) > 0) raise error("vrm references: invalid collider node")
        let bad_groups = [for (group in groups where not (group is map and group.colliders is array and
            len(group.colliders)^ > 0 and all([for (index in group.colliders) index_valid(index,len(colliders)^)^]))) group]
        let checked_groups = if (len(bad_groups) > 0) raise error("vrm references: invalid collider group index")
        let bad_chains = [for (chain in chains where not (chain is map and chain.joints is array and len(chain.joints)^ > 0 and
            all([for (joint in chain.joints) joint is map and index_valid(joint.node,nodes)^]) and
            (chain.center == null or index_valid(chain.center,nodes)^) and
            (chain.colliderGroups == null or (chain.colliderGroups is array and len(chain.colliderGroups)^ > 0 and
                all([for (index in chain.colliderGroups) index_valid(index,len(groups)^)^]))))) chain]
        let checked_chains = if (len(bad_chains) > 0) raise error("vrm references: invalid spring joint, center or collider group index");
        true
    }
}
pub fn constraints(document: element) bool^ {
    let nodes = document.json.nodes
    let checked = if (not (nodes is array)) raise error("vrm references: glTF nodes are required")
    let found = [for (index,node in nodes, let ext = node.extensions.VRMC_node_constraint
        where ext is map and ext.specVersion == "1.0") {node:index,extension:ext}]
    let invalid = [for (entry in found, let constraints = entry.extension.constraint,
        let kinds = [for (kind in ["roll","aim","rotation"] where constraints[kind] != null) kind]
        where not (constraints is map and len(kinds) == 1 and constraints[kinds[0]] is map and
            index_valid(constraints[kinds[0]].source,len(nodes)^)^ and constraints[kinds[0]].source != entry.node)) entry.node]
    let checked_entries = if (len(invalid) > 0) raise error("vrm references: invalid node constraint source");
    true
}
