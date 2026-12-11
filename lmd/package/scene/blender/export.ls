import glb: lambda.scene.glb

fn draw_child(nodes, parent, index) bool^ =>
    starts_with(nodes[index].name,parent.name ++ "-mesh-")^

fn children_of(node) array => if (node.children == null) [] else node.children

pub fn consolidate(bytes, names) binary^ {
    let document = glb.parse_document(bytes)^
    let json = document.json
    let nodes = json.nodes
    let meshes = if (json.meshes == null) [] else json.meshes
    // The scene has no animation or skins. Synthetic nodes only carry a
    // material-specific draw and can be folded into their authoring node.
    let draw_children = map([for (node in nodes, index in children_of(node)^ where draw_child(nodes,node,index)^)
        (string(index)^,true)])
    let kept = [for (i,node in nodes where draw_children[string(i)^] == null) {index:i,node:node}]
    let remap = map([for (i,entry in kept) (string(entry.index)^,i)])
    let collected = [for (entry in kept, let node = entry.node)
        [*(if (node.mesh == null) [] else [node.mesh]),
         *[for (child in children_of(node)^ where draw_child(nodes,node,child)^) nodes[child].mesh]]]
    let mesh_groups = unique([for (refs in collected where len(refs)^ > 0) refs])
    let packed = [for (refs in mesh_groups)
        {primitives:[for (mesh in refs) for (p in meshes[mesh].primitives) p]}]
    let revised = [for (i,entry in kept, let node = entry.node,
        let refs = collected[i],
        let mesh = [for (j,group in mesh_groups where group == refs) j][0],
        let kids = [for (child in children_of(node)^ where draw_children[string(child)^] == null) remap[string(child)^]])
        {*:map([for (key,value in node where not contains(["name","mesh","children"],string(key)^))
            (string(key)^,value)]),
         name:if (names[node.name] == null) node.name else names[node.name],
         *:(if (mesh == null) {} else {mesh:mesh}),
         *:(if (len(kids) == 0) {} else {children:kids})}]
    let roots = [for (stage in json.scenes, let indices = [for (root in stage.nodes) remap[string(root)^]])
        if (len(indices) == 0) map([for (key,value in stage where string(key)^ != "nodes") (string(key)^,value)])
        else {*:stage,nodes:indices}]
    let fields = map([for (key,value in json where not contains(["nodes","meshes","scenes"],string(key)^))
        (string(key)^,value)])
    let result = glb.replace_json(document,{*:fields,scenes:roots,
        *:(if (len(revised) == 0) {} else {nodes:revised}),
        *:(if (len(packed) == 0) {} else {meshes:packed})})^;
    glb.write_document(result)^
}
