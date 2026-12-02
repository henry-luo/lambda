import s: lambda.scene
import glb: lambda.scene.glb
import media: lambda.doc.media

let source = "test/scene3d/assets/viewer.glb"
let direct = glb.load(source, {id: "fixture"})^
let existing = s.load(source, {id: "fixture"})^;
[name(direct), direct.id, direct == existing];
let gltf = "test/demo/scene3d/assets/loading/lit.gltf"
let loaded = glb.load(gltf, {id: "lit"})^;
loaded == s.load(gltf, {id: "lit"})^;
let stage = s.scene([s.mesh(s.box(), s.material('basic'))])
let bytes = glb.encode(stage)^;
[type(bytes), bytes == format(stage, 'glb')^];
let document = glb.read_document(source)^;
[name(document), document.json.asset.version, name(content(document)[0]), type(content(document)[0].data)];
let reopened = glb.parse_document(glb.write_document(document)^)^;
[name(reopened), reopened.json.asset.version, content(reopened)[0].data == content(document)[0].data]
;
let revised = glb.edit_node_transform(document, 0, {translation:[1,2,3], rotation:[0,0,0,1]})^
let saved = glb.parse_document(glb.write_document(revised)^)^;
[document.json.nodes[0].translation, revised.json.nodes[0].translation, saved.json.nodes[0].rotation,
    revised.json.nodes[0].children == document.json.nodes[0].children,
    content(saved)[0].data == content(document)[0].data];
let invalid_node = glb.edit_node_transform(document, -1, {translation:[1,2,3]}) ^ {^.message}
let invalid_rotation = glb.edit_node_transform(document, 0, {rotation:[0,0,0,2]}) ^ {^.message}
let invalid_field = glb.edit_node_transform(document, 0, {name:"renamed"}) ^ {^.message}
let deleted_field = glb.edit_node_transform(document, 0, {translation:null}) ^ {^.message}
let matrix_nodes = [for (i in 0 to len(document.json.nodes)^ - 1)
    if (i == 0) {*:document.json.nodes[i], matrix:[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]} else document.json.nodes[i]]
let matrix_document = glb.replace_json(document, {*:document.json, nodes:matrix_nodes})^
let matrix_edit = glb.edit_node_transform(matrix_document, 0, {translation:[1,2,3]}) ^ {^.message};
[contains(invalid_node, "index"), contains(invalid_rotation, "invalid node transform"),
    contains(invalid_field, "expected"), contains(deleted_field, "expected"), contains(matrix_edit, "cannot be edited safely")]
;
let virtual_asset = map([("version", "2.0")])
let virtual_nodes = map([("tag", "virtual")])
let virtual_json = map([("asset", virtual_asset), ("extras", virtual_nodes)])
let virtual_doc = <'glb-document' json:virtual_json>
let virtual_roundtrip = glb.parse_document(glb.write_document(virtual_doc)^)^
let invalid_keys = <'glb-document' json:{asset:{version:"2.0"}, extras:map([(1, "bad")])}>
let rejected_keys = glb.write_document(invalid_keys) ^ {^.message};
[virtual_roundtrip.json.asset.version, virtual_roundtrip.json.extras.tag, contains(rejected_keys, "JSON-compatible")]
;
let material_edit = glb.edit_material_factors(document,1,{baseColorFactor:[0.2,0.4,0.6,1],
    metallicFactor:0.3,roughnessFactor:0.7,doubleSided:true,alphaMode:"BLEND"})^
let material_saved = glb.parse_document(glb.write_document(material_edit)^)^
let material = material_saved.json.materials[1];
[material.pbrMetallicRoughness.baseColorFactor == [0.2,0.4,0.6,1],
 material.pbrMetallicRoughness.metallicFactor == 0.3,material.doubleSided,
 material.alphaMode == "BLEND",material.extensions.KHR_materials_unlit != null,
 content(material_saved)[0].data == content(document)[0].data,
 document.json.materials[1].pbrMetallicRoughness.baseColorFactor == [0.05,0.8,0.3,1]];
let invalid_material = glb.edit_material_factors(document,1,{roughnessFactor:2}) ^ {^.message}
let invalid_material_field = glb.edit_material_factors(document,1,{name:"unsafe"}) ^ {^.message}
let changed_materials = [for (i,item in document.json.materials) if (i == 1)
    {*:item,extensions:{EXT_unknown:{}}} else item]
let extended = glb.replace_json(document,{*:document.json,materials:changed_materials})^
let unsafe_material = glb.edit_material_factors(extended,1,{baseColorFactor:[1,1,1,1]}) ^ {^.message};
[contains(invalid_material,"factor"),contains(invalid_material_field,"fields"),contains(unsafe_material,"safely")]
;
let hierarchy = <'glb-document' json:{asset:{version:"2.0"},nodes:[{children:[1]},
    {children:[2]},{},{},{}],scenes:[{nodes:[0,3]}],scene:0}>
let moved = glb.reparent_node(hierarchy,2,3)^
let moved_back = glb.reparent_node(moved,1,null)^
let reopened_hierarchy = glb.parse_document(glb.write_document(moved_back)^)^;
[moved.json.nodes[1].children == null,moved.json.nodes[3].children == [2],
 moved_back.json.nodes[0].children == null,moved_back.json.scenes[0].nodes == [0,3,1],
 reopened_hierarchy.json.nodes[3].children == [2],hierarchy.json.nodes[1].children == [2]];
let rejected_cycle = glb.reparent_node(hierarchy,0,2) ^ {^.message}
let rejected_unreachable = glb.reparent_node(hierarchy,4,0) ^ {^.message}
let with_animation = glb.replace_json(hierarchy,{*:hierarchy.json,animations:[{}]})^
let rejected_animation = glb.reparent_node(with_animation,2,3) ^ {^.message}
let with_extension = glb.replace_json(hierarchy,{*:hierarchy.json,extras:{extensions:{unknown:{}}}})^
let rejected_extension = glb.reparent_node(with_extension,2,3) ^ {^.message};
[contains(rejected_cycle,"cycle"),contains(rejected_unreachable,"reachable"),
 contains(rejected_animation,"safely"),contains(rejected_extension,"safely")]
;
let bad_nodes = glb.replace_json(hierarchy,{*:hierarchy.json,nodes:[{},"invalid"]})^
let invalid_hierarchy_node = glb.reparent_node(bad_nodes,0,1) ^ {^.message}
let cycle_nodes = [{children:[1]},{children:[0]},{},{}]
let bad_cycle = glb.replace_json(hierarchy,{*:hierarchy.json,nodes:cycle_nodes,scenes:[{nodes:[2,3]}]})^
let invalid_cycle = glb.reparent_node(bad_cycle,2,3) ^ {^.message};
[contains(invalid_hierarchy_node,"node"),contains(invalid_cycle,"cyclic")]
;
let external_path = "test/scene3d/assets/vrm/avatar-external.vrm"
let external = glb.read_document(external_path)^
let embedded = glb.embed_core_resources(external,external_path)^
let embedded_bytes = glb.write_document(embedded)^
let embedded_again = glb.parse_document(embedded_bytes)^
let loaded_embedded = glb.load(embedded_bytes,{id:"embedded"})^;
[starts_with(embedded.json.buffers[0].uri,"data:application/octet-stream;base64,"),
 external.json.buffers[0].uri == "avatar-external.bin",embedded_again.json.buffers[0].uri == embedded.json.buffers[0].uri,
 name(loaded_embedded) == 'group'];
let image_path = "test/scene3d/assets/vrm/avatar-external-image.vrm"
let image_source = glb.read_document(image_path)^
let image_embedded = glb.embed_core_resources(image_source,image_path)^
let image_reopened = glb.parse_document(glb.write_document(image_embedded)^)^;
[starts_with(image_embedded.json.images[0].uri,"data:image/png;base64,"),
 image_source.json.images[0].uri == "avatar-external.png",
 content(image_reopened)[0].data == content(image_source)[0].data,
 name(glb.load(glb.write_document(image_embedded)^,{id:"embedded-image"})^) == 'group'];
let no_base = glb.embed_core_resources(external) ^ {^.message}
let remote_json = {*:external.json,buffers:[{*:external.json.buffers[0],uri:"https://example.com/data.bin"}]}
let remote_doc = glb.replace_json(external,remote_json)^
let remote = glb.embed_core_resources(remote_doc,external_path) ^ {^.message}
let wrong_mime_json = {*:image_source.json,images:[{*:image_source.json.images[0],mimeType:"image/jpeg"}]}
let wrong_mime = glb.embed_core_resources(glb.replace_json(image_source,wrong_mime_json)^,image_path) ^ {^.message};
[contains(no_base,"source URI"),contains(remote,"only local"),contains(wrong_mime,"MIME")]

;
let buffer_bytes = input("test/scene3d/assets/vrm/avatar-external.bin",'binary')^
let image_bytes = input("test/scene3d/assets/vrm/avatar-external.png",'binary')^
let too_long_json = {*:external.json,buffers:[{*:external.json.buffers[0],byteLength:len(buffer_bytes)+1}]}
let too_long = glb.embed_core_resources(glb.replace_json(external,too_long_json)^,external_path) ^ {^.message};
[media.data_uri_bytes(embedded.json.buffers[0].uri)^ == buffer_bytes,
 media.data_uri_bytes(image_embedded.json.images[0].uri)^ == image_bytes,
 embedded.json.extensions == external.json.extensions,contains(too_long,"buffer length")]
;
let morph_doc = glb.read_document("test/scene3d/assets/vrm/avatar.vrm")^
let morphed = glb.edit_node_morph_weights(morph_doc,7,[0.25,0.75])^
let morph_reopened = glb.parse_document(glb.write_document(morphed)^)^
let bad_weight_count = glb.edit_node_morph_weights(morph_doc,7,[0.5]) ^ {^.message}
let non_mesh_weight = glb.edit_node_morph_weights(morph_doc,2,[0.5]) ^ {^.message}
let extended_morph_nodes = [for (i,node in morph_doc.json.nodes) if (i == 7)
    {*:node,extensions:{EXAMPLE:{}}} else node]
let extended_morph_doc = glb.replace_json(morph_doc,{*:morph_doc.json,nodes:extended_morph_nodes})^
let extended_morph = glb.edit_node_morph_weights(extended_morph_doc,7,[0.25,0.75]) ^ {^.message};
[morph_reopened.json.nodes[7].weights == [0.25,0.75],morph_doc.json.nodes[7].weights == [0,0],
 content(morph_reopened)[0].data == content(morph_doc)[0].data,contains(bad_weight_count,"match"),
 contains(non_mesh_weight,"mesh"),contains(extended_morph,"safely")]
