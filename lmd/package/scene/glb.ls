// D9.3.4: GLB loading shares the existing scene asset converter.
import assets: .asset
import transform: .transform
import graph: .gltf_graph
import media: lambda.doc.media

pub fn load(source, options = {}) element^ => assets.load(source, options)^
pub fn encode(scene: element) binary^ => format(scene, 'glb')^
// keep the source document and binary chunks before conversion to a scene.
pub fn read_document(source) element^ => input(source, {type: 'glb-document'})^
pub fn parse_document(bytes: binary) element^ => parse(bytes, 'glb-document')^
pub fn write_document(document: element) binary^ => format(document, 'glb')^

// Replace JSON without rebuilding or discarding the Input-owned retained chunks.
pub fn replace_json(document: element, json: map) element^ {
    let checked = if (name(document) != 'glb-document') raise error("glb: expected a retained document")
    let attributes = map([for (key, value in document where key is string or key is symbol)
        (string(key), value)]);
    <'glb-document' *: {*: attributes, json:json}, *((content(document)) ^ { [] })>
}

// Edit TRS in place by glTF index; existing node extensions may depend on its transforms.
pub fn edit_node_transform(document: element, index: int, changes: map) element^ {
    let json = document.json
    let nodes = json.nodes
    let checked = if (name(document) != 'glb-document' or not (json is map and nodes is array) or
        index < 0 or index >= len(nodes)^ or not (nodes[index] is map))
        raise error("glb: invalid document or node index")
    let node = nodes[index]
    let checked_node = if (node.matrix != null or node.extensions != null)
        raise error("glb: matrix or extended node transform cannot be edited safely")
    let keys = [for (key, value in changes) string(key)]
    let checked_keys = if (len(keys) == 0 or any([for (key in keys) not contains(["translation", "rotation", "scale"], key)]) or
        any([for (key in keys) changes[key] == null]))
        raise error("glb: expected translation, rotation or scale edits")
    let updated = {*:node, *:changes}
    let vectors = [for (key in ["translation", "scale"] where updated[key] != null)
        transform.vector(updated[key], 3)^]
    let rotation = updated.rotation
    let checked_trs = if (not all(vectors) or (rotation != null and
        (not transform.vector(rotation, 4)^ or abs(sum([for (x in rotation) x*x]) - 1.0) > 0.00001)))
        raise error("glb: invalid node transform")
    let revised_nodes = [for (i in 0 to len(nodes)^ - 1) if (i == index) updated else nodes[i]];
    replace_json(document, {*:json, nodes:revised_nodes})^
}

// Node weights override mesh defaults without renumbering shared morph targets.
pub fn edit_node_morph_weights(document: element, index: int, weights: array) element^ {
    let json = document.json, nodes = json.nodes, meshes = json.meshes
    let checked = if (name(document) != 'glb-document' or not (json is map and nodes is array and meshes is array) or
        index < 0 or index >= len(nodes)^ or not (nodes[index] is map))
        raise error("glb: invalid document or node index")
    let node = nodes[index], mesh_index = node.mesh
    let checked_node = if (node.extensions != null) raise error("glb: extended node weights cannot be edited safely")
    let checked_mesh = if (not (mesh_index is int and mesh_index >= 0 and mesh_index < len(meshes)^ and meshes[mesh_index] is map))
        raise error("glb: node does not reference a mesh")
    let primitives = meshes[mesh_index].primitives
    let checked_extensions = if (meshes[mesh_index].extensions != null or
        (primitives is array and any([for (primitive in primitives) primitive.extensions != null])))
        raise error("glb: extended mesh weights cannot be edited safely")
    let checked_weights = if (len(weights) == 0 or not all([for (weight in weights) transform.numeric(weight)^]) or
        not (primitives is array) or len(primitives) == 0 or any([for (primitive in primitives)
            not (primitive is map and primitive.targets is array) or len(primitive.targets)^ != len(weights)]))
        raise error("glb: morph weights must match every mesh primitive")
    let revised_nodes = [for (i, item in nodes) if (i == index) {*:item,weights:weights} else item];
    replace_json(document,{*:json,nodes:revised_nodes})^
}

fn external_uri(record) bool^ => record is map and record.uri != null and
    (not (record.uri is string) or not starts_with(record.uri, "data:")^)
fn resolve_record(record, base) map^ {
    if (not (record is map)) raise error("glb: resource must be an object")
    else if (record.uri == null) record
    else if (not (record.uri is string)) raise error("glb: resource URI must be text")
    else if (starts_with(record.uri, "data:")^) record
    else {
        let resolved = url_resolve(base, record.uri)^;
        if (not (resolved is string)) raise error("glb: invalid resource URI") else {*:record, uri:resolved}
    }
}

// Keep the retained source unchanged; project a temporary document with source-relative URIs.
pub fn projection_bytes(document: element, original: binary, source) binary^ {
    let json = document.json
    let buffers = if (json.buffers == null) [] else json.buffers
    let images = if (json.images == null) [] else json.images
    let checked = if (not (buffers is array and images is array)) raise error("glb: invalid resource arrays")
    let external = any([for (record in [*buffers, *images]) external_uri(record)^]);
    if (not external) original else if (source == null) raise error("glb: external resources require a source URI")
    else {
        let base = url_resolve("file://" ++ sys.proc.self.cwd ++ "/", string(source)^)^
        let checked_base = if (not (base is string)) raise error("glb: invalid source URI")
        let changed_buffers = [for (record in buffers) resolve_record(record, base)^]
        let changed_images = [for (record in images) resolve_record(record, base)^]
        let revised = {*:json, *:(if (json.buffers == null) {} else {buffers:changed_buffers}),
            *:(if (json.images == null) {} else {images:changed_images})};
        write_document(replace_json(document, revised)^)^
    }
}

// Update non-indexed material values; unknown extensions can depend on their meaning.
pub fn edit_material_factors(document: element, index: int, changes: map) element^ {
    let json = document.json
    let materials = json.materials
    let checked = if (name(document) != 'glb-document' or not (json is map and materials is array) or
        index < 0 or index >= len(materials)^ or not (materials[index] is map))
        raise error("glb: invalid document or material index")
    let material = materials[index]
    let extensions = if (material.extensions == null) {} else material.extensions
    let pbr = if (material.pbrMetallicRoughness == null) {} else material.pbrMetallicRoughness
    let checked_maps = if (not (extensions is map and pbr is map)) raise error("glb: invalid material object")
    let unsafe = [for (key, value in extensions where string(key)^ != "KHR_materials_unlit" or
        not (value is map) or value.extensions != null) key]
    let checked_extensions = if (len(unsafe) > 0 or pbr.extensions != null)
        raise error("glb: extended material cannot be edited safely")
    let pbr_keys = ["baseColorFactor","metallicFactor","roughnessFactor"]
    let top_keys = ["emissiveFactor","alphaMode","alphaCutoff","doubleSided"]
    let keys = [for (key, value in changes) string(key)^]
    let checked_keys = if (len(keys) == 0 or any([for (key in keys) not contains([*pbr_keys,*top_keys],key)^ or changes[key] == null]))
        raise error("glb: invalid material edit fields")
    let vectors = [for (key in ["baseColorFactor","emissiveFactor"] where changes[key] != null,
        let size = if (key == "baseColorFactor") 4 else 3)
        transform.vector(changes[key],size)^ and all([for (value in changes[key]) value >= 0 and value <= 1])]
    let numeric = [for (key in ["metallicFactor","roughnessFactor","alphaCutoff"] where changes[key] != null)
        transform.numeric(changes[key]) and changes[key] >= 0 and (key == "alphaCutoff" or changes[key] <= 1)]
    let checked_values = if (not all(vectors) or not all(numeric) or
        (changes.alphaMode != null and not contains(["OPAQUE","MASK","BLEND"],changes.alphaMode)^) or
        (changes.doubleSided != null and not (changes.doubleSided is bool)))
        raise error("glb: invalid material factor")
    let top = map([for (key in keys where contains(top_keys,key)^) (key,changes[key])])
    let factors = map([for (key in keys where contains(pbr_keys,key)^) (key,changes[key])])
    let revised = {*:material,*:top,*:(if (len(factors) == 0) {} else {pbrMetallicRoughness:{*:pbr,*:factors}})}
    let updated = [for (i in 0 to len(materials)^ - 1) if (i == index) revised else materials[i]];
    replace_json(document,{*:json,materials:updated})^
}

fn has_extensions(value, depth=0) bool^ {
    if (depth > 48) raise error("glb: document nesting limit exceeded")
    else if (value is map) any([for (key, item in value)
        (string(key)^ == "extensions" and item != null) or has_extensions(item,depth+1)^])
    else if (value is array) any([for (item in value) has_extensions(item,depth+1)^])
    else false
}
fn node_children(node) array^ => if (node.children == null) [] else node.children
fn with_children(node, children) map^ {
    let fields = map([for (key, value in node where string(key)^ != "children") (string(key),value)]);
    if (len(children) == 0) fields else {*:fields,children:children}
}
// Reparent only in an unextended, single-scene static graph; indices never change.
pub fn reparent_node(document: element, index: int, new_parent) element^ {
    let json = document.json
    let nodes = json.nodes, scenes = json.scenes
    let checked = if (name(document) != 'glb-document' or not (json is map and nodes is array and len(nodes) > 0 and
        scenes is array and len(scenes) == 1 and scenes[0] is map and scenes[0].nodes is array and
        index >= 0 and index < len(nodes)^ and (new_parent == null or
            (new_parent is int and new_parent >= 0 and new_parent < len(nodes)^))))
        raise error("glb: invalid single-scene hierarchy edit")
    let unsupported = if ((json.extensionsUsed != null and (not (json.extensionsUsed is array) or len(json.extensionsUsed) > 0)) or
        (json.extensionsRequired != null and (not (json.extensionsRequired is array) or len(json.extensionsRequired) > 0)) or
        (json.skins != null and (not (json.skins is array) or len(json.skins) > 0)) or
        (json.animations != null and (not (json.animations is array) or len(json.animations) > 0)) or has_extensions(json)^)
        raise error("glb: extended, skinned or animated hierarchy cannot be edited safely")
    let checked_nodes = if (any([for (node in nodes) not (node is map)]))
        raise error("glb: invalid hierarchy node")
    let parents = graph.parents(nodes)^
    let count = len(nodes)^
    // Walk every parent chain, including disconnected nodes, before altering edges.
    let cycles = [for (i in 0 to count-1) graph.descends_from(i,-1,parents,count)^]
    let roots = scenes[0].nodes
    let invalid_roots = [for (root in roots where not (root is int and root >= 0 and root < count) or
        parents[string(root)^] != null) root]
    let checked_roots = if (len(invalid_roots) > 0 or len(unique(roots)) != len(roots))
        raise error("glb: invalid scene roots")
    let source_roots = [for (root in roots where graph.descends_from(index,root,parents,count)^) root]
    let parent_roots = if (new_parent == null) source_roots else [for (root in roots where
        graph.descends_from(new_parent,root,parents,count)^) root]
    let checked_reach = if (len(source_roots) != 1 or len(parent_roots) != 1)
        raise error("glb: hierarchy edit requires reachable scene nodes")
    let checked_cycle = if (new_parent != null and graph.descends_from(new_parent,index,parents,count)^)
        raise error("glb: reparenting would create a cycle")
    let old_parent = parents[string(index)^];
    if (old_parent == new_parent) document else {
        let revised_nodes = [for (i in 0 to count-1)
            if (i == old_parent) with_children(nodes[i],[for (child in node_children(nodes[i])^ where child != index) child])^
            else if (i == new_parent) with_children(nodes[i],[*node_children(nodes[i])^,index])^ else nodes[i]]
        let revised_roots = if (old_parent == null) [for (root in roots where root != index) root] else roots
        let new_roots = if (new_parent == null) [*revised_roots,index] else revised_roots
        let revised_scene = {*:scenes[0],nodes:new_roots};
        replace_json(document,{*:json,nodes:revised_nodes,scenes:[revised_scene]})^
    }
}

// Capture source-relative local resources without changing glTF resource indices.
fn embed_records(records, base, kind, remaining, index=0, output=[]) map^ {
    if (index >= len(records)^) {records:output,remaining:remaining} else {
        let record = records[index]
        let checked = if (not (record is map) or (record.uri != null and not (record.uri is string)))
            raise error("glb: invalid resource record")
        let external = record.uri != null and not starts_with(record.uri,"data:")^
        let embedded = if (not external) {record:record,remaining:remaining} else {
            let checked_base = if (base == null) raise error("glb: external resources require a source URI")
            let absolute = url_resolve(base,record.uri)^
            let checked_uri = if (not (absolute is string) or not starts_with(absolute,"file:///")^)
                raise error("glb: only local external resources can be embedded")
            let bytes = input(absolute,'binary')^
            let size = len(bytes)^
            let checked_size = if (size > remaining) raise error("glb: embedded resource budget exceeded")
            let checked_length = if (kind == "buffer" and not (record.byteLength is int and
                record.byteLength >= 0 and record.byteLength <= size)) raise error("glb: invalid external buffer length")
            let image = if (kind == "image") media.sniff_image(bytes)^ else null
            let mime = if (kind == "buffer") "application/octet-stream" else if (image != null and
                contains(["image/png","image/jpeg"],image.type)^) image.type else raise error("glb: external image must be PNG or JPEG")
            let checked_mime = if (kind == "image" and record.mimeType != null and record.mimeType != mime)
                raise error("glb: external image MIME does not match its content")
            let uri = media.data_uri(bytes,mime)^;
            {record:{*:record,uri:uri},remaining:remaining-size}
        };
        embed_records(records,base,kind,embedded.remaining,index+1,[*output,embedded.record])^
    }
}
// Core URIs become data URIs; opaque extensions and non-JSON chunks are untouched.
pub fn embed_core_resources(document: element, source_uri = null) element^ {
    let json = document.json
    let checked = if (name(document) != 'glb-document' or not (json is map)) raise error("glb: expected a retained document")
    let buffers = if (json.buffers == null) [] else json.buffers
    let images = if (json.images == null) [] else json.images
    let checked_arrays = if (not (buffers is array and images is array)) raise error("glb: invalid resource arrays")
    let base = if (source_uri == null) null else url_resolve("file://" ++ sys.proc.self.cwd ++ "/",string(source_uri)^)^
    let captured_buffers = embed_records(buffers,base,"buffer",64*1024*1024)^
    let captured_images = embed_records(images,base,"image",captured_buffers.remaining)^
    let updated = {*:json, *:(if (json.buffers == null) {} else {buffers:captured_buffers.records}),
        *:(if (json.images == null) {} else {images:captured_images.records})}
    let result = replace_json(document,updated)^
    // Keep the output within the retained parser's 72 MiB input envelope.
    let bytes = write_document(result)^
    let checked_output = if (len(bytes)^ > 72*1024*1024) raise error("glb: embedded document exceeds the GLB size limit");
    result
}

// Retained avatar writers share the same explicit core-resource policy.
pub fn prepare_write(document: element, options: map) element^ {
    let keys = [for (key, value in options) string(key)^]
    let checked = if (any([for (key in keys) not contains(["embed-core","source-uri"],key)^]) or
        (options["embed-core"] != null and not (options["embed-core"] is bool)))
        raise error("glb: invalid write options");
    if (options["embed-core"] == true) embed_core_resources(document,options["source-uri"])^ else document
}
