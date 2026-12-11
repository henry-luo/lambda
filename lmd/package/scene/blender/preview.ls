import dom
import scene_dom: lambda.scene.dom
import scene_model: lambda.scene.model

// D5.5.2, D9.5.6v2: build the replacement with typed attributes before
// publishing it. Radiant owns the retained shared-geometry declaration.
pub pn replace_geometry(root, geometry) bool^ {
    if (not (geometry is element) or name(geometry) != 'geometry' or not (geometry.id is string))
        raise error("blender preview: expected a named geometry declaration")
    let current = scene_dom.node(root,geometry.id)^
    let parent = if (current == null) null else dom.parent_node(current)^
    if (parent == null or lower(dom.node_name(current)) != "geometry" or lower(dom.node_name(parent)) != "resources")
        raise error("blender preview: the shared geometry is not mounted")
    let replacement = scene_dom.create_markup(root,geometry)
    if (replacement is error) { return replacement }
    let result = dom.replace_child(parent,replacement,current)
    if (result is error) { return result }
    return true
}

// Named children match by ID. The authoring scene has one unnamed resources
// element, which is keyed separately from the authored objects.
fn child_key(tree) string^ {
    if (tree is element and tree.id is string) tree.id
    else if (tree is element and name(tree) == 'resources') ""
    else raise error("blender preview: scene children require stable IDs")
}

fn names(trees) array^ {
    let result = [for (tree in trees) child_key(tree)^];
    if (len(unique(result)) != len(result))
        raise error("blender preview: scene siblings have duplicate keys")
    else result
}

fn dom_children(parent) array => [for (node in dom.child_nodes(parent) where dom.node_type(node) == 1) node]

fn properties(tree) map => map([for (key, value in tree where key is symbol or key is string)
    (string(key),value)])

fn definition(tree) bool^ => contains(['geometry','material','texture'],name(tree))

pn stage(parent, previous, updated, depth) map^ {
    if (depth > 64) raise error("blender preview: scene hierarchy exceeds preview depth")
    let old_children = content(previous)^
    let new_children = content(updated)^
    let old_keys = names(old_children)^
    let new_keys = names(new_children)^
    let originals = dom_children(parent)
    let matches = len(originals) == len(old_children) and all([for (i,node in originals,
        let declared = old_children[i], let key = if (declared.id == null) null else declared.id)
        dom.get_attribute(node,"id") == key and lower(dom.node_name(node)) == string(name(declared))])
    if (not matches) raise error("blender preview: mounted children differ from the prior scene")
    let old_index = map([for (i,key in old_keys) (key,i)])
    let new_index = map([for (i,key in new_keys) (key,i)])
    let before = properties(previous)
    let after = properties(updated)
    let attrs = [for (key in unique([*[for (key,v in before) string(key)],*[for (key,v in after) string(key)]]),
        let value = after[key] where before[key] != value)
        {key:key,old:dom.get_attribute(parent,key),value:if (value == null) null else scene_dom.attribute(value)^}]
    var rows = []
    var index = 0
    while (index < len(new_children)) {
        let key = new_keys[index]
        let new_child = new_children[index]
        let current_index = old_index[key]
        let current = if (current_index == null) null else originals[current_index]
        let old_child = if (current == null) null else old_children[current_index]
        if (old_child == new_child) {
            rows = [*rows,{node:current,previous:null,child:null}]
        } else if (current != null and name(old_child)^ == name(new_child)^ and not definition(new_child)^) {
            let children = stage(current,old_child,new_child,depth+1)^
            rows = [*rows,{node:current,previous:null,child:children}]
        } else {
            let replacement = scene_dom.create_markup(parent,new_child)^
            rows = [*rows,{node:replacement,previous:current,child:null}]
        }
        index = index+1
    }
    let discarded = [for (i,key in old_keys where new_index[key] == null) originals[i]]
    return {parent:parent,attrs:attrs,rows:rows,discarded:discarded,originals:originals}
}

pn set_attr(node,key,value) {
    if (value == null) dom.remove_attribute(node,key)
    else dom.set_attribute(node,key,value)
}

pn place(parent,nodes) bool^ {
    var reference = null
    var index = len(nodes)-1
    while (index >= 0) {
        let node = nodes[index]
        let successor = dom.next_element_sibling(node)
        let ordered = if (reference == null) successor == null else dom.same_node(successor,reference)
        if (not dom.same_node(dom.parent_node(node),parent) or not ordered) {
            let inserted = if (reference == null) dom.append_child(parent,node) else dom.insert_before(parent,node,reference)
            if (inserted == null or inserted is error) { return false }
        }
        reference = node
        index = index-1
    }
    return true
}

pn publish(plan) bool^ {
    let parent = plan.parent
    for (attribute in plan.attrs) set_attr(parent,attribute.key,attribute.value)
    for (row in plan.rows where row.previous != null) {
        let replaced = dom.replace_child(parent,row.node,row.previous)
        if (replaced == null or replaced is error) { return false }
    }
    for (node in plan.discarded) {
        let removed = dom.remove_child(parent,node)
        if (removed == null or removed is error) { return false }
    }
    if (not place(parent,[for (row in plan.rows) row.node])^) { return false }
    for (row in plan.rows where row.child != null) {
        if (not publish(row.child)^) { return false }
    }
    return true
}

pn restore(plan) bool^ {
    var restored = true
    for (row in plan.rows where row.child != null) {
        let child_restored = restore(row.child) ^ {false}
        restored = restored and child_restored
    }
    for (node in dom_children(plan.parent)^ where not any([for (original in plan.originals) dom.same_node(original,node)])) {
        let removed = dom.remove_child(plan.parent,node)
        restored = restored and removed != null and not (removed is error)
    }
    let children_restored = place(plan.parent,plan.originals) ^ {false}
    for (attribute in plan.attrs) set_attr(plan.parent,attribute.key,attribute.old)
    return restored and children_restored
}

// Prepare detached typed definitions and new branches before changing the live
// scene. Named matches keep their DOM identity unless their declaration changes kind.
pub pn update(root, previous, updated) bool^ {
    if (root == null or lower(dom.node_name(root)) != "scene" or
        not (previous is element and updated is element) or
        name(previous) != 'scene' or name(updated) != 'scene' or
        previous.id != updated.id or previous.id != dom.get_attribute(root,"id"))
        raise error("blender preview: expected the prior and updated descriptions of the mounted scene")
    if (previous == updated) { return true }
    let tree = scene_model.nodes(updated)^
    let ids = [for (node in tree where node.id != null) node.id]
    if (len(tree) > 8192 or len(unique(ids)) != len(ids))
        raise error("blender preview: scene exceeds node limits or has duplicate IDs")
    let plan = stage(root,previous,updated,0)^
    if (not (publish(plan) ^ {false})) {
        let restored = restore(plan) ^ {false}
        if (not restored) raise error("blender preview: could not restore the mounted scene")
        raise error("blender preview: could not publish scene edits")
    }
    return true
}
