import bpy: lambda.scene.blender
import glb: lambda.scene.glb
import scene: lambda.scene

pn shared_mesh() array^ {
    var s = bpy.new_session()^
    let root = bpy.active_collection(s)
    let mesh = bpy.mesh_new(s,"Panel")^
    let second_mesh = bpy.mesh_new(s,"Panel")^
    let a = bpy.object_new(s,"Panel",mesh)^
    let b = bpy.object_new(s,"Panel",mesh)^
    let detached = bpy.object_new(s,"Detached",mesh)^
    let extra = bpy.collection_new(s,"Extras")^
    bpy.collection_link(s,root,a)^
    bpy.collection_link(s,root,b)^
    bpy.collection_link(s,extra,b)^
    bpy.object_set_transform(s,b,[2,3,4])^
    let mat = bpy.material_new(s,"Paint",[1,0,0,1],0.25,0.75)^
    bpy.mesh_set_material(s,mesh,mat)^
    let before = s
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[1,0,0],[0,1,0]],[],[[0,1,2]])^
    let clear = bpy.data_get(before,mesh,'mesh')^
    let data = bpy.data_get(s,mesh,'mesh')^
    let description = bpy.to_scene(s,scene.camera({id:"preview",position:[4,4,4],target:[0,0,0]}))^
    let json = glb.parse_document(bpy.encode_glb(s)^)^.json
    let nodes = [for (node in json.nodes where node.mesh != null) node]
    let shared = bpy.mesh_users(s,mesh)^ == [a,b,detached]
    let copied = bpy.mesh_copy(s,mesh)^
    bpy.mesh_from_pydata(s,copied,[],[],[])^
    let copy_is_independent = len(bpy.data_get(s,mesh,'mesh')^.geometry.faces)^ == 1
    let remove_in_use = bpy.mesh_remove(s,mesh)
    let wrong_session = bpy.data_get(bpy.new_session()^,mesh,'mesh')
    let wrong_kind = bpy.data_get(s,a,'mesh')
    let renamed = bpy.data_rename(s,'object',a,"Part")^
    let blocked_reference = bpy.object_remove(s,b,false)
    let duplicate_link = bpy.collection_link(s,root,b)
    let snapshot = s
    let invalid_mesh = bpy.mesh_from_pydata(s,mesh,[[0,0,0]],[],[[0,1,2]])
    let no_partial_mesh = s == snapshot
    bpy.object_select(s,b)^
    bpy.set_active_object(s,b)^
    bpy.collection_unlink(s,root,b)^
    let second_membership_keeps_context = bpy.active_object(s) == b and bpy.selected_objects(s) == [b]
    bpy.collection_unlink(s,extra,b)^
    let unlinked_clears_context = bpy.active_object(s) == null and bpy.selected_objects(s) == []
    bpy.object_remove(s,b)^
    let deleted = bpy.data_get(s,b,'object')
    var fork = s
    let first_fork = bpy.mesh_new(fork,"Fork")^
    let second_fork = bpy.mesh_new(s,"Fork")^
    let divergent = bpy.data_get(s,first_fork,'mesh')
    let second_name = bpy.data_get(s,second_mesh,'mesh')^.name
    let retired = bpy.mesh_remove(s,second_mesh)^
    let removed_mesh = bpy.data_get(s,second_mesh,'mesh')
    let material_in_use = bpy.material_remove(s,mat)
    let temp_material = bpy.data_copy(s,'material',mat)^
    let temp_material_name = bpy.data_get(s,temp_material,'material')^.name
    bpy.material_remove(s,temp_material)^
    let removed_material = bpy.data_get(s,temp_material,'material')
    bpy.collection_link(s,extra,detached)^
    bpy.object_select(s,detached)^
    bpy.set_active_object(s,detached)^
    bpy.set_active_collection(s,extra)^
    bpy.collection_remove(s,extra)^
    let retired_collection = bpy.data_get(s,extra,'collection')
    let collection_retired = bpy.active_collection(s) == root and bpy.active_object(s) == null and
        bpy.selected_objects(s) == [] and retired_collection is error
    return [clear.geometry.vertices == [], len(data.geometry.edges)^ == 3, shared,
        second_name == "Panel.001", renamed == "Part",
        bpy.data_find(s,'object',"Part") == a, scene.validate(description)^,
        len(nodes) == 2 and nodes[0].mesh == nodes[1].mesh and nodes[1].matrix[12] == 2 and
            nodes[1].matrix[13] == 4 and nodes[1].matrix[14] == -3,
        json.materials[0].pbrMetallicRoughness.metallicFactor == 0.25,
        copy_is_independent, remove_in_use is error, wrong_session is error, wrong_kind is error,
        blocked_reference is error, duplicate_link is error, invalid_mesh is error, no_partial_mesh,
        second_membership_keeps_context, unlinked_clears_context, deleted is error,
        first_fork != second_fork and divergent is error, retired and removed_mesh is error,
        material_in_use is error, temp_material_name == "Paint.001" and removed_material is error, collection_retired]
}

pn geometry_and_context() array^ {
    var s = bpy.new_session()^
    let parent = bpy.object_new(s,"Parent")^
    bpy.collection_link(s,bpy.active_collection(s),parent)^
    bpy.object_set_transform(s,parent,[2,0,0],[0,0,0],[-2,1,1])^
    let cube = bpy.primitive_cube_add(s,2,[1,2,3])^
    let cube_data = bpy.data_get(s,bpy.data_get(s,cube,'object')^.mesh,'mesh')^.geometry
    let cube_selected = bpy.active_object(s) == cube and bpy.selected_objects(s) == [cube]
    bpy.object_set_parent(s,cube,parent)^
    let cycle = bpy.object_set_parent(s,parent,cube)
    let world = bpy.object_matrix_world(s,cube)^
    let status = bpy.select_all(s,'select')^
    let both_selected = bpy.selected_objects(s) == [parent,cube]
    bpy.select_all(s,'invert')^
    let selection_empty = bpy.selected_objects(s) == [] and bpy.active_object(s) == cube
    let mesh = bpy.mesh_new(s,"Concave")^
    let points = [[0,0,0],[2,0,0],[2,2,0],[1,1,0],[0,2,0],[3,3,0]]
    bpy.mesh_from_pydata(s,mesh,points,[[4,5]],[[0,1,2,3,4],[4,3,0]])^
    let surface = bpy.data_get(s,mesh,'mesh')^.geometry
    bpy.mesh_set_uvs(s,mesh,[[0,0],[1,0],[1,1],[0.5,0.5],[0,1],[1,0],[0.5,0.5],[0,0]])^
    let obj = bpy.object_new(s,"Concave",mesh)^
    bpy.collection_link(s,bpy.active_collection(s),obj)^
    let crossing = bpy.mesh_from_pydata(s,mesh,points,[],[[0,2,4,1]])
    let bad_uvs = bpy.mesh_set_uvs(s,mesh,[[0,0]])
    let json = glb.parse_document(bpy.encode_glb(s)^)^.json
    let concave = [for (node in json.nodes where node.name == "Concave") node][0]
    let primitive = json.meshes[concave.mesh].primitives[0]
    let uv_accessor = json.accessors[primitive.attributes.TEXCOORD_0]
    return [len(cube_data.vertices)^ == 8 and len(cube_data.edges)^ == 12 and len(cube_data.faces)^ == 6,
        cube_selected, cycle is error, world[12] == 0 and world[13] == 2 and world[14] == 3,
        status == 'finished', both_selected, selection_empty, len(surface.triangles)^ == 4,
        surface.edges[0] == [4,5], len(surface.corners)^ == 8,
        crossing is error, bad_uvs is error, uv_accessor.count == 12]
}

pn materials_and_hierarchy() array^ {
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Two materials")^
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[1,0,0],[1,1,0],[0,1,0]],[],[[0,1,2],[0,2,3]])^
    let red = bpy.material_new(s,"Red",[1,0,0,1])^
    let green = bpy.material_new(s,"Green",[0,1,0,1])^
    bpy.mesh_set_materials(s,mesh,[red,green],[0,1])^
    bpy.mesh_set_uvs(s,mesh,[[0,0],[1,0],[1,1],[0.25,0.25],[1,1],[0,1]])^
    bpy.mesh_set_corner_normals(s,mesh,[[0,0,1],[0,0,1],[0,0,1],[1,0,0],[1,0,0],[1,0,0]])^
    let rejected = bpy.mesh_set_materials(s,mesh,[red,green],[0,2])
    let a = bpy.object_new(s,"Parent body",mesh)^
    let b = bpy.object_new(s,"Second body",mesh)^
    let child = bpy.object_new(s,"Child")^
    let c = bpy.active_collection(s)
    bpy.collection_link(s,c,a)^
    bpy.collection_link(s,c,b)^
    bpy.collection_link(s,c,child)^
    bpy.object_set_parent(s,child,a)^
    let bytes = bpy.encode_glb(s)^
    let json = glb.parse_document(bytes)^.json
    let body = [for (node in json.nodes where node.name == "Parent body") node][0]
    let other = [for (node in json.nodes where node.name == "Second body") node][0]
    let draws = json.meshes[body.mesh].primitives
    return [rejected is error, len(json.meshes)^ == 1, len(json.nodes)^ == 3, body.mesh == other.mesh,
        len(body.children)^ == 1 and json.nodes[body.children[0]].name == "Child",
        len(draws)^ == 2 and draws[0].material != draws[1].material,
        all([for (p in draws) json.accessors[p.attributes.POSITION].count == 3 and
            json.accessors[p.attributes.NORMAL].count == 3 and json.accessors[p.attributes.TEXCOORD_0].count == 3]),
        bytes == bpy.encode_glb(s)^]
}

pn edit_shared_data() array^ {
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Original mesh")^
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[1,0,0],[0,1,0]],[],[[0,1,2]])^
    let material = bpy.material_new(s,"Original color",[1,0,0,1])^
    bpy.mesh_set_material(s,mesh,material)^
    let spare = bpy.mesh_copy(s,mesh)^
    let first = bpy.object_new(s,"First",mesh)^
    let second = bpy.object_new(s,"Second",mesh)^
    let root = bpy.active_collection(s)
    bpy.collection_link(s,root,first)^
    bpy.collection_link(s,root,second)^
    let cut = bpy.camera_new(s,"Camera")^
    let wrong_type = bpy.object_set_data(s,first,cut)
    let crossed = bpy.data_get(s,first,'object')^.mesh == mesh
    bpy.object_set_data(s,second,spare)^
    let captured = s
    let changed = bpy.material_set(s,material,[0,1,0,1],null,0.25)^
    let bad = bpy.material_set(s,material,null,1.5)
    let exported = glb.parse_document(bpy.encode_glb(s)^)^.json
    let result = exported.materials[0].pbrMetallicRoughness
    return [wrong_type is error and crossed, bpy.mesh_users(s,mesh)^ == [first], bpy.mesh_users(s,spare)^ == [second],
        changed and bad is error, bpy.data_get(captured,material,'material')^.rgba == [1,0,0,1],
        len(exported.materials)^ == 1 and result.baseColorFactor == [0,1,0,1] and result.roughnessFactor == 0.25]
}

fn triangle_area(topology, tri) number^ {
    let a = topology.vertices[topology.corners[tri[0]][0]]
    let b = topology.vertices[topology.corners[tri[1]][0]]
    let c = topology.vertices[topology.corners[tri[2]][0]];
    ((b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]))/2
}

pn authored_polygons() array^ {
    let ref = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.authored_polygons
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Polygons")^
    bpy.mesh_from_pydata(s,mesh,ref.positions,[],ref.faces)^
    let topology = bpy.data_get(s,mesh,'mesh')^.geometry
    let areas = [for (t in topology.triangles) triangle_area(topology,t)^]
    let provenance = [for (t in topology.triangles) [for (c in t) topology.corners[c][2]]]
    let per_face = [for (face,_ in ref.faces)
        sum([for (i,c in provenance where c[0] == face) areas[i]])]
    let preserves_winding = all([for (i,c in provenance) c[0] == c[1] and c[0] == c[2] and
        areas[i]*ref.signed_xy_areas[c[0]] > 0])
    let crossed = bpy.mesh_from_pydata(s,mesh,ref.crossed.positions,[],ref.crossed.faces)
    let collapsed = bpy.mesh_from_pydata(s,mesh,ref.collapsed.positions,[],ref.collapsed.faces)
    let atomic = bpy.data_get(s,mesh,'mesh')^.geometry == topology
    let loose = bpy.mesh_new(s,"Loose edge")^
    bpy.mesh_from_pydata(s,loose,[[0,0,0],[1,0,0],[2,0,0]],[[1,0]],[])^
    let loose_topology = bpy.data_get(s,loose,'mesh')^.geometry
    return [topology.faces == ref.faces, sort([for (e in topology.edges) sort(e)^])^ == ref.edges,
        len(topology.triangles)^ == ref.triangle_count, preserves_winding,
        all([for (i,a in per_face) abs(a/ref.signed_xy_areas[i] - 1) < 0.000001]),
        crossed is error and collapsed is error and atomic,
        loose_topology.edges == [[1,0]] and loose_topology.triangles == [] and len(loose_topology.vertices)^ == 3]
}

pn main() {
    let empty = glb.parse_document(bpy.encode_glb(bpy.new_session()^)^)^.json
    return {empty:empty.nodes == null and empty.scenes[0].nodes == null,
        shared_mesh:shared_mesh() ^ {^.message}, geometry_and_context:geometry_and_context() ^ {^.message},
        materials_and_hierarchy:materials_and_hierarchy() ^ {^.message},
        edited_data:edit_shared_data() ^ {^.message}, authored_polygons:authored_polygons() ^ {^.message}}
}
