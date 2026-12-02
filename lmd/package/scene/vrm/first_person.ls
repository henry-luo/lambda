// D9.3.4/D9.5.6v2: first-person mesh annotations refer to glTF node indices.
import projection: .projection
import scene_dom: lambda.scene.dom
import model: lambda.scene.model
import dom
import transform: lambda.scene.transform

pub fn annotation_map(first_person, source_nodes, preserve_extensions = false) map^ {
    let checked = if (first_person != null and not (first_person is map))
        raise error("vrm first person: expected an object")
    let annotations = if (first_person.meshAnnotations == null) [] else first_person.meshAnnotations
    let checked_array = if (not (annotations is array)) raise error("vrm first person: annotations must be an array")
    let unsupported = if (not preserve_extensions and
        (first_person.extensions != null or any([for (entry in annotations) entry.extensions != null])))
        raise error("vrm first person: extension bindings are unsupported")
    let invalid = [for (entry in annotations where not (entry is map and entry.node is int and
        entry.node >= 0 and entry.node < len(source_nodes)^ and source_nodes[entry.node].mesh is int and
        contains(["auto", "both", "firstPersonOnly", "thirdPersonOnly"], entry.type)^)) entry]
    let checked_entries = if (len(invalid) > 0) raise error("vrm first person: invalid mesh annotation")
    let indices = [for (entry in annotations) entry.node]
    let checked_unique = if (len(unique(indices)) != len(indices)) raise error("vrm first person: duplicate mesh annotation");
    map([for (entry in annotations) (string(entry.node), entry.type)])
}

// glTF skin indices are already remapped to this skeleton's scene palette.
fn head_vertex(vertex, indices, weights, head_bones) bool^ => any([for (lane in 0 to 3)
    weights[vertex * 4 + lane] > 0 and head_bones[int(indices[vertex * 4 + lane])^] == true])
fn head_triangle(offset, triangles, indices, weights, head_bones) bool^ =>
    any([for (corner in 0 to 2) head_vertex(int(triangles[offset + corner])^, indices, weights, head_bones)^])

fn inline_geometry(mesh) element^ {
    let geometries = [for (child in (content(mesh) ^ { [] }) where name(child)^ == 'geometry') child];
    if (mesh.geometry != null or len(geometries) != 1) raise error("vrm first person: inline geometry is required")
    else geometries[0]
}

fn automatic(mesh, nodes, head, parents, count, mode) map^ {
    let on_head = projection.descends_from(mesh["gltf-node"], head, parents, count)^
    if (mesh.skeleton == null) ({visible:not on_head, indices:null})
    else {
        let geometry = inline_geometry(mesh)^
        let triangles = geometry.indices
        let skin_indices = geometry["skin-indices"]
        let skin_weights = geometry["skin-weights"]
        let checked = if (name(mesh) != 'mesh' or not (triangles is array and skin_indices is array and skin_weights is array) or
            len(triangles)^ == 0 or len(triangles)^ % 3 != 0 or len(skin_indices)^ != len(skin_weights)^)
            raise error("vrm first person: unsupported skinned geometry")
        let rigs = [for (node in nodes where name(node)^ == 'skeleton' and node.id == mesh.skeleton) node]
        let checked_rig = if (len(rigs) != 1) raise error("vrm first person: skin palette is missing")
        let bones = [for (bone in model.nodes(rigs[0])^ where name(bone)^ == 'bone') bone]
        let bone_check = if (len(bones) == 0 or any([for (bone in bones)
            not (bone["gltf-node"] is int and bone["gltf-node"] >= 0 and bone["gltf-node"] < count)]))
            raise error("vrm first person: invalid skin palette")
        let vertices = len(skin_indices)^ div 4
        let invalid_lanes = if (len(skin_indices)^ % 4 != 0 or any([for (joint in skin_indices)
            not transform.numeric(joint) or joint < 0 or joint >= len(bones) or floor(joint) != joint]) or
            any([for (weight in skin_weights) not transform.numeric(weight) or weight < 0 or weight > 1]) or
            any([for (index in triangles) not transform.numeric(index) or index < 0 or index >= vertices or floor(index) != index]))
            raise error("vrm first person: invalid skin data")
        let head_bones = [for (bone in bones)
            projection.descends_from(bone["gltf-node"], head, parents, count)^]
        let kept = if (mode == "third" or not any(head_bones)) triangles else
            [for (i in 0 to len(triangles)^ div 3 - 1 where
                not head_triangle(i * 3, triangles, skin_indices, skin_weights, head_bones)^)
                *slice(triangles, i * 3, i * 3 + 3)];
        {visible:if (mode == "third") true else not on_head and len(kept) > 0,
         indices:if (len(kept) > 0) kept else triangles}
    }
}

fn mesh_visibility(mesh, flag, nodes, head, parents, count, mode) map^ {
    if (flag == null or flag == "auto") {
        let result = automatic(mesh, nodes, head, parents, count, mode)^;
        {id:mesh.id, visible:if (mode == "third") true else result.visible, indices:result.indices}
    } else ({id:mesh.id, visible:if (mode == "first") flag != "thirdPersonOnly" else flag != "firstPersonOnly", indices:null})
}

pub fn visibility(loaded: map, mode: string) array^ {
    let checked_mode = if (not contains(["first", "third"], mode)) raise error("vrm first person: invalid view mode")
    let document = loaded.document
    let source_nodes = document.json.nodes
    let scene = loaded.scene
    let head = loaded.humanoid.head
    let checked = if (not (source_nodes is array and scene is element and head is int and head >= 0 and head < len(source_nodes)^))
        raise error("vrm first person: expected a loaded VRM with a head bone")
    let annotations = annotation_map(document.json.extensions.VRMC_vrm.firstPerson, source_nodes)^
    let mesh_nodes = [for (i in 0 to len(source_nodes)^ - 1 where source_nodes[i].mesh != null) i]
    let nodes = model.nodes(scene)^
    let meshes = projection.drawables(scene)^
    let checked_projection = [for (i in mesh_nodes) projection.check_node(document.json, meshes, i)^]
    let parents = projection.parents(source_nodes)^;
    [for (mesh in meshes, let flag = annotations[string(mesh["gltf-node"])^])
        mesh_visibility(mesh, flag, nodes, head, parents, len(source_nodes)^, mode)^]
}

// Validate every mesh and geometry before changing the first DOM attribute.
pub pn apply_visibility(owner, loaded: map, mode: string) {
    let updates = visibility(loaded, mode)^
    let targets = [for (update in updates) scene_dom.node(owner, update.id)]
    if (any([for (target in targets) target == null])) raise error("vrm first person: scene target is missing")
    let geometries = if (len(updates) == 0) [] else [for (i in 0 to len(updates) - 1)
        if (updates[i].indices == null) null else dom.query_selector(targets[i], "geometry")]
    let missing = if (len(updates) == 0) false else
        any([for (i in 0 to len(updates) - 1) updates[i].indices != null and geometries[i] == null])
    if (missing)
        raise error("vrm first person: geometry target is missing")
    if (len(updates) > 0) {
        for (i in 0 to len(updates) - 1) {
            if (updates[i].indices != null) scene_dom.attr(geometries[i], "indices", updates[i].indices)^
            scene_dom.attr(targets[i], "visible", updates[i].visible)^
        }
    }
    return len(updates)
}
