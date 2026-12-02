// D9.3.4: shared source-indexed glTF node graph validation.
fn children(node) array^ {
    let children = if (node.children == null) [] else node.children;
    if (children is array) children else raise error("gltf: invalid glTF node children")
}

// Build a single parent table for humanoid validation and first-person masking.
pub fn parents(nodes) map^ {
    let checked = if (not (nodes is array) or len(nodes) == 0) raise error("gltf: glTF nodes are required")
    let edges = [for (i in 0 to len(nodes)^ - 1) for (child in children(nodes[i])^) {parent:i, child:child}]
    let invalid = [for (edge in edges where not (edge.child is int and edge.child >= 0 and edge.child < len(nodes)^)) edge]
    let checked_edges = if (len(invalid) > 0) raise error("gltf: invalid glTF child index")
    let children = [for (edge in edges) edge.child]
    let checked_unique = if (len(unique(children)) != len(children)) raise error("gltf: glTF node has multiple parents");
    map([for (edge in edges) (string(edge.child), edge.parent)])
}

pub fn descends_from(index, ancestor, parents, remaining) bool^ {
    if (index == null) false
    else if (remaining < 0) raise error("gltf: cyclic glTF node hierarchy")
    else if (index == ancestor) true
    else descends_from(parents[string(index)], ancestor, parents, remaining - 1)^
}
