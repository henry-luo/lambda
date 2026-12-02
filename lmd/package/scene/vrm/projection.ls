// D9.3.4: VRM bindings address glTF node and primitive identities, not names.
import model: lambda.scene.model
import graph: lambda.scene.gltf_graph

pub fn drawables(scene) array^ => [for (node in model.nodes(scene)^ where
    contains(['mesh', 'points', 'line', 'line-segments'], name(node)^)^ and node["gltf-primitive"] != null) node]

// A binding must cover every source primitive, including split projections.
pub fn check_node(json, drawables, index) bool^ {
    let source_mesh = json.nodes[index].mesh
    let checked_source = if (not (source_mesh is int and json.meshes is array and
        source_mesh >= 0 and source_mesh < len(json.meshes)))
        raise error("vrm: binding must reference a glTF mesh node")
    let primitives = json.meshes[source_mesh].primitives
    let checked_primitives = if (not (primitives is array) or len(primitives) == 0)
        raise error("vrm: mesh has no primitives")
    let targets = [for (drawable in drawables where drawable["gltf-node"] == index) drawable]
    let missing = [for (i in 0 to len(primitives)^ - 1 where
        not any([for (drawable in targets) drawable["gltf-primitive"] == i])) i];
    if (len(targets) == 0 or len(missing) > 0) raise error("vrm: mesh projection is incomplete") else true
}

// Compatibility wrappers keep VRM users on the shared glTF graph validation.
pub fn parents(nodes) map^ => graph.parents(nodes)^
pub fn descends_from(index, ancestor, parents, remaining) bool^ =>
    graph.descends_from(index,ancestor,parents,remaining)^
