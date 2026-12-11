import bpy: lambda.scene.blender
import glb: lambda.scene.glb
import scene: lambda.scene

fn near(uv, expected) bool^ =>
    all([for (i,x in uv) abs(x-expected[i]) < 0.00001])

pn first_layer(reference) bool^ {
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Default UV polygons")^
    let vertices = [[0,0,0],[1,0,0],[0,1,0], [2,0,0],[3,0,0],[3,1,0],[2,1,0],
        [4,0,0],[5,0,0],[6,1,0],[5,2,0],[4,1,0]]
    bpy.mesh_from_pydata(s,mesh,vertices,[],[[0,1,2],[3,4,5,6],[7,8,9,10,11]])^
    bpy.mesh_uv_layer_new(s,mesh)^
    let actual = bpy.mesh_uv_layers(s,mesh)^.layers[0].coords
    return len(actual)^ == len(reference)^ and all([for (i,pair in actual) near(pair,reference[i])^])
}

pn authored(reference) array^ {
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Patch")^
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[1,0,0],[1,1,0],[0,1,0]],[],[[0,1,2,3]])^
    let layout = bpy.mesh_uv_layer_new(s,mesh,"Layout")^
    let uv0 = [[0.1,0.2],[0.3,0.4],[0.5,0.6],[0.7,0.8]]
    let uv1 = [[0.2,0.1],[0.4,0.3],[0.6,0.5],[0.8,0.7]]
    bpy.mesh_uv_layer_set(s,mesh,layout,uv0)^
    let detail = bpy.mesh_uv_layer_new(s,mesh,"Layout")^
    let copied = bpy.mesh_uv_layers(s,mesh)^
    let detail_name = bpy.mesh_uv_layer_rename(s,mesh,detail,"Detail")^
    bpy.mesh_uv_layer_set(s,mesh,detail_name,uv1)^
    bpy.mesh_uv_layer_select(s,mesh,detail_name,true)^
    let before = bpy.mesh_uv_layers(s,mesh)^
    let failed_new = bpy.mesh_uv_layer_new(s,mesh,"Third")
    let failed_set = bpy.mesh_uv_layer_set(s,mesh,detail_name,[[0,0]])
    let failed_select = bpy.mesh_uv_layer_select(s,mesh,"Missing")
    let unchanged = bpy.mesh_uv_layers(s,mesh)^ == before
    let duplicate = bpy.mesh_copy(s,mesh)^
    let obj = bpy.object_new(s,"Patch",mesh)^
    bpy.collection_link(s,bpy.active_collection(s),obj)^
    bpy.modifier_new(s,obj,'triangulate')^
    let graph = bpy.depsgraph(s)^
    let evaluated_object = bpy.evaluated_get(graph,obj)^
    let triangulated = bpy.evaluated_uv_layers(graph,evaluated_object)^
    let geometry = bpy.evaluated_geometry(graph,evaluated_object)^
    let survived = len(geometry.corners)^ == 6 and
        triangulated.layers[0].coords == [for (c in geometry.corners) uv0[c[0]]] and
        triangulated.layers[1].coords == [for (c in geometry.corners) uv1[c[0]]]
    bpy.mesh_uv_layer_select(s,mesh,detail_name)^
    bpy.mesh_uv_layer_remove(s,mesh,detail_name)^
    let after = bpy.mesh_uv_layers(s,mesh)^
    let reset = bpy.mesh_uv_layer_new(s,mesh,"Detail",false)^
    let zeros = bpy.mesh_uv_layers(s,mesh)^.layers[1].coords
    let legacy = [[1,1],[1,1],[1,1],[1,1]]
    bpy.mesh_set_uvs(s,mesh,legacy)^
    let updated = bpy.mesh_uv_layers(s,mesh)^
    bpy.mesh_set_uvs(s,mesh,null)^
    let removed = bpy.mesh_uv_layers(s,mesh)^
    return [layout == "Layout" and detail == reference.duplicate and (copied.layers[1].coords == uv0) == reference.copied,
        detail_name == "Detail" and [before.active,before.render] == ["Layout","Detail"],
        failed_new is error and failed_set is error and failed_select is error and unchanged,
        bpy.mesh_uv_layers(s,duplicate)^ == before, survived and triangulated.render == before.render,
        [after.active,after.render] == reference.removed_selected and reset == "Detail",
        zeros == [[0,0],[0,0],[0,0],[0,0]] and updated.layers[0].coords == legacy and updated.layers[1].coords == zeros,
        removed.active == "Detail" and removed.render == "Detail" and removed.layers[0].coords == zeros,
        bpy.evaluated_uv_layers(graph,evaluated_object)^ == triangulated]
}

pn edits() array^ {
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Patch")^
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[1,0,0],[1,1,0],[0,1,0],[0,0,0]],[],[[4,1,2,3]])^
    let first = bpy.mesh_uv_layer_new(s,mesh,"Layout")^
    let second = bpy.mesh_uv_layer_new(s,mesh,"Detail")^
    let a = [[0,0],[1,0],[1,1],[0,1]]
    let b = [[0.8,0.9],[0.7,0.6],[0.5,0.4],[0.3,0.2]]
    bpy.mesh_uv_layer_set(s,mesh,first,a)^
    bpy.mesh_uv_layer_set(s,mesh,second,b)^
    let initial = bpy.mesh_uv_layers(s,mesh)^
    let weld = bpy.mesh_weld(s,mesh)^
    let welded = bpy.mesh_uv_layers(s,mesh)^
    let shell = bpy.mesh_copy(s,mesh)^
    bpy.mesh_solidify(s,shell,0.25)^
    let shelled = bpy.mesh_uv_layers(s,shell)^
    bpy.mesh_extrude_faces(s,mesh,[0],[0,0,1])^
    let extruded = bpy.mesh_uv_layers(s,mesh)^
    return [weld.merged == 1 and welded == initial,
        len(extruded.layers[1].coords)^ == 24 and all([for (pair in b) contains(extruded.layers[1].coords,pair)^]),
        len(shelled.layers[1].coords)^ == 24 and all([for (pair in b) contains(shelled.layers[1].coords,pair)^]),
        extruded.layers[0].coords != extruded.layers[1].coords and shelled.layers[0].coords != shelled.layers[1].coords]
}

pn shifted_boolean(reference) array^ {
    var s = bpy.new_session()^
    let obj = bpy.primitive_cube_add(s)^
    let cutter = bpy.primitive_cube_add(s,2,[0.8,0.1,0.2])^
    let target_mesh = bpy.data_get(s,obj,'object')^.mesh
    let cutter_mesh = bpy.data_get(s,cutter,'object')^.mesh
    let a = bpy.mesh_uv_layer_new(s,target_mesh,"Layout")^
    let b = bpy.mesh_uv_layer_new(s,target_mesh,"Detail")^
    let cb = bpy.mesh_uv_layer_new(s,cutter_mesh,"Detail")^
    bpy.mesh_uv_layer_set(s,target_mesh,a,[for (i in 1 to 24) [0.1,0.11]])^
    bpy.mesh_uv_layer_set(s,target_mesh,b,[for (i in 1 to 24) [0.2,0.21]])^
    bpy.mesh_uv_layer_set(s,cutter_mesh,cb,[for (i in 1 to 24) [0.5,0.51]])^
    bpy.mesh_uv_layer_select(s,target_mesh,b)^
    bpy.mesh_uv_layer_select(s,target_mesh,b,true)^
    bpy.modifier_new(s,obj,'boolean',{operand:cutter})^
    let graph = bpy.depsgraph(s)^
    let evaluated_object = bpy.evaluated_get(graph,obj)^
    let layers = bpy.evaluated_uv_layers(graph,evaluated_object)^
    let matched = all([for (layer in layers.layers, let expected = reference.boolean_uvs[layer.name])
        all([for (pair in layer.coords) any([for (candidate in expected) near(pair,candidate)^])]) and
        all([for (pair in expected) any([for (candidate in layer.coords) near(pair,candidate)^])])])
    let hit = bpy.ray_cast(graph,[-3,0,0],[1,0,0])^
    let added = bpy.mesh_uv_layer_new(s,cutter_mesh,"Cutter only")^
    let failed = bpy.depsgraph(s,graph)
    let old = bpy.evaluated_uv_layers(graph,evaluated_object)^
    return [matched and [layers.active,layers.render] == reference.boolean_selected,
        hit.hit and hit.object == obj, added == "Cutter only" and failed is error and old == layers]
}

fn affine(p, lane) array =>
    if (lane == 0) [0.2+0.15*p[0],0.3+0.11*p[2]] else [0.7-0.13*p[1],0.6+0.09*p[0]]

pn bevel() array^ {
    var s = bpy.new_session()^
    let obj = bpy.primitive_cube_add(s)^
    let mesh = bpy.data_get(s,obj,'object')^.mesh
    let a = bpy.mesh_uv_layer_new(s,mesh,"Layout")^
    let b = bpy.mesh_uv_layer_new(s,mesh,"Detail")^
    let source = bpy.data_get(s,mesh,'mesh')^.geometry
    bpy.mesh_uv_layer_set(s,mesh,a,[for (corner in source.corners) affine(source.vertices[corner[0]],0)])^
    bpy.mesh_uv_layer_set(s,mesh,b,[for (corner in source.corners) affine(source.vertices[corner[0]],1)])^
    bpy.mesh_uv_layer_select(s,mesh,b,true)^
    let image = bpy.image_load(s,"Texture","test/scene3d/assets/pbr/checker.png")^
    let material = bpy.material_new(s,"Surface",[1,1,1,1])^
    bpy.material_set_image(s,material,'base-color',image,"Missing")^
    bpy.material_set_image(s,material,'normal',image,"Layout")^
    bpy.material_set_image(s,material,'metallic-roughness',image,"Detail")^
    bpy.material_set_image(s,material,'occlusion',image,"Layout")^
    bpy.material_set_image(s,material,'emissive',image)^
    bpy.material_set_emission(s,material,[1,1,1],0.25)^
    bpy.mesh_set_material(s,mesh,material)^
    bpy.modifier_new(s,obj,'bevel',{width:0.125})^
    let graph = bpy.depsgraph(s)^
    let evaluated_object = bpy.evaluated_get(graph,obj)^
    let evaluated = bpy.evaluated_geometry(graph,evaluated_object)^
    let layers = bpy.evaluated_uv_layers(graph,evaluated_object)^
    let sampled = all([for (lane,layer in layers.layers)
        len(layer.coords)^ == len(evaluated.corners)^ and
        all([for (i,c in evaluated.corners) near(layer.coords[i],affine(evaluated.vertices[c[0]],lane))^])])
    let camera = scene.camera({id:"camera",position:[2,2,2],target:[0,0,0]})
    let stage = bpy.evaluated_scene(graph,camera)^
    let valid = scene.validate(stage)^
    let gltf = glb.parse_document(bpy.encode_glb(s)^)^.json
    let attrs = gltf.meshes[0].primitives[0].attributes
    let gltf_material = gltf.materials[gltf.meshes[0].primitives[0].material]
    let pbr = gltf_material.pbrMetallicRoughness
    return [sampled and len(evaluated.corners)^ > 24, valid and attrs.TEXCOORD_0 != null and attrs.TEXCOORD_1 != null,
        pbr.baseColorTexture.texCoord == 1 and pbr.metallicRoughnessTexture.texCoord == 1 and
            gltf_material.emissiveTexture.texCoord == 1,
        gltf_material.normalTexture != null and gltf_material.normalTexture.texCoord == null and
            gltf_material.occlusionTexture != null and gltf_material.occlusionTexture.texCoord == null and len(gltf.images)^ == 1]
}

pn wall_attributes(var s, mesh) bool^ {
    let geometry = bpy.data_get(s,mesh,'mesh')^.geometry
    let slots = [for (index,face in geometry.faces) bpy.material_new(s,"Wall slot")^]
    bpy.mesh_set_materials(s,mesh,slots,[for (index,face in geometry.faces) index])^
    let first = bpy.mesh_uv_layer_new(s,mesh,"Layout")^
    let second = bpy.mesh_uv_layer_new(s,mesh,"Detail")^
    bpy.mesh_uv_layer_set(s,mesh,first,[for (index,corner in geometry.corners) [index+1,corner[2]+0.25]])^
    return bpy.mesh_uv_layer_set(s,mesh,second,[for (index,corner in geometry.corners) [index+101,corner[2]+0.5]])^
}

fn walls(mesh, bottom, top, reference) bool^ {
    let rows = [for (index,face in mesh.faces,
        let points = [for (v in face) mesh.vertices[v]], let zs = unique([for (p in points) p[2]])^,
        let axis = if (all([for (point in points) point[0] == points[0][0]])) 0 else 1
        where len(zs)^ == 2 and contains(zs,bottom)^ and contains(zs,top)^)
        for (i,c in mesh.corners where c[2] == index)
            [axis,*mesh.vertices[c[0]],*mesh.uvs[i],*mesh.uvs1[i],mesh.material_indices[index]]];
    len(rows)^ == 16 and len(rows)^ == len(reference)^ and
        all([for (row in rows) contains(reference,row)^]) and all([for (row in reference) contains(rows,row)^])
}

pn wall_checks(reference) array^ {
    var s = bpy.new_session()^
    let panel = bpy.mesh_new(s,"Panel")^
    bpy.mesh_from_pydata(s,panel,[[0,0,0],[2,0,0],[2,2,0],[0,2,0]],[],[[0,1,2,3]])^
    wall_attributes(s,panel)^
    let shell = bpy.mesh_copy(s,panel)^
    let obj = bpy.primitive_cube_add(s)^
    let attached = bpy.data_get(s,obj,'object')^.mesh
    wall_attributes(s,attached)^
    bpy.mesh_extrude_faces(s,panel,[0],[0,0,1])^
    bpy.mesh_extrude_faces(s,attached,[1],[0,0,1])^
    bpy.mesh_solidify(s,shell,1,0)^
    return [walls(bpy.data_get(s,panel,'mesh')^.geometry,0,1,reference.free)^,
        walls(bpy.data_get(s,attached,'mesh')^.geometry,1,2,reference.attached)^,
        walls(bpy.data_get(s,shell,'mesh')^.geometry,-0.5,0.5,reference.solidify)^]
}

pn checks() map^ {
    let reference = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^
    return {initialized:first_layer(reference.uv_layers.seeded)^,authored:authored(reference.uv_layers)^,
        edits:edits()^,boolean:shifted_boolean(reference.uv_layers)^,
        bevel:bevel()^,walls:wall_checks(reference.wall_uvs)^}
}

pn main() {
    return checks() ^ {^.message}
}
