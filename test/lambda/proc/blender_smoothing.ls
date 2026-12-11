import bpy: lambda.scene.blender
import mesh: lambda.scene.blender.mesh
import glb: lambda.scene.glb

// Blender's float angle approximation differs slightly from the native
// double-precision angle. Keep the same component bound for draw and API checks.
let NORMAL_TOLERANCE = 0.00002

fn matches_vectors(actual, expected, tolerance = NORMAL_TOLERANCE) bool^ =>
    len(actual) == len(expected) and all([for (i,a in actual, j in 0 to 2)
        abs(a[j]-expected[i][j]) < tolerance])

pn corner_case(reference) bool^ {
    var s = bpy.new_session()^
    let id = bpy.mesh_new(s,"Shaded")^
    bpy.mesh_from_pydata(s,id,reference.positions,[],reference.faces)^
    bpy.mesh_set_face_smooth(s,id,reference.flags)^
    let before = bpy.data_get(s,id,'mesh')^.geometry
    let actual = bpy.mesh_corner_normals(s,id)^
    let invalid = bpy.mesh_set_face_smooth(s,id,[true,0])
    let after = bpy.data_get(s,id,'mesh')^.geometry
    return invalid is error and before == after and
        [for (i,face in before.faces) mesh.face_smooth(before,i)] == reference.flags and
        matches_vectors(actual,reference.normals)^
}

pn indexed_case(ref) bool^ {
    var s = bpy.new_session()^
    let id = bpy.mesh_new(s,"Indexed")^
    bpy.mesh_from_pydata(s,id,ref.positions,[],ref.faces,false)^
    let g = bpy.data_get(s,id,'mesh')^.geometry
    let draw = mesh.draw_buffers(g,0)^
    let normal_at_corner = [for (v in draw.indices) [draw.normals[v*3],draw.normals[v*3+1],draw.normals[v*3+2]]]
    return len(draw.positions) == len(ref.positions)*3 and
        matches_vectors(normal_at_corner,[for (n in ref.normals) mesh.basis_point(n)])^
}

fn area(g, triangle) number^ {
    let a = g.vertices[g.corners[triangle[0]][0]]
    let b = g.vertices[g.corners[triangle[1]][0]]
    let c = g.vertices[g.corners[triangle[2]][0]]
    let u = [for (i in 0 to 2) float(b[i]-a[i])]
    let v = [for (i in 0 to 2) float(c[i]-a[i])]
    let n = [u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]];
    sqrt(sum([for (x in n) x*x]))*0.5
}

fn areas(g) array^ =>
    [for (flag in [false,true]) sum([0,*[for (t in g.triangles
        where mesh.face_smooth(g,g.corners[t[0]][2])^ == flag) area(g,t)^]])]

fn areas_match(g, ref) bool^ => all([for (i,a in areas(g)^) abs(a-ref[i]) < 0.000002])

pn build_sheet(var s, weld = false) string^ {
    let regular = [[0,0,0],[1,0,0],[1,1,0],[0,1,0],[2,0,0],[2,1,0]]
    let verts = if (weld) [*regular,regular[1]] else regular
    let id = bpy.mesh_new(s,"Sheet")^
    bpy.mesh_from_pydata(s,id,verts,[],[[0,1,2,3],[if (weld) 6 else 1,4,5,2]])^
    bpy.mesh_set_face_smooth(s,id,[true,false])^
    return id
}

pn edits(ref) map^ {
    var s = bpy.new_session()^
    let plate = build_sheet(s)^
    let shell = bpy.mesh_copy(s,plate)^
    let weld = build_sheet(s,true)^
    let extrusion = bpy.mesh_new(s,"Free extrusion")^
    bpy.mesh_from_pydata(s,extrusion,[[0,0,0],[1,0,0],[1,1,0],[0,1,0],
        [2,0,0],[3,0,0],[3,1,0],[2,1,0]],[],[[0,1,2,3],[4,5,6,7]])^
    bpy.mesh_set_face_smooth(s,extrusion,[true,false])^
    let obj = bpy.object_new(s,"Triangulated",plate)^
    bpy.collection_link(s,bpy.active_collection(s),obj)^
    bpy.modifier_new(s,obj,'triangulate',{quad_method:'fixed'})^
    let graph = bpy.depsgraph(s)^
    let triangles = bpy.evaluated_geometry(graph,bpy.evaluated_get(graph,obj)^)^
    bpy.mesh_extrude_faces(s,extrusion,[0],[0,0,1])^
    bpy.mesh_solidify(s,shell,1)^
    let welded = bpy.mesh_weld(s,weld)^
    let attached = bpy.primitive_cube_add(s)^
    let attached_mesh = bpy.data_get(s,attached,'object')^.mesh
    bpy.mesh_set_face_smooth(s,attached_mesh,[false,true,true,false,false,false])^
    bpy.mesh_extrude_faces(s,attached_mesh,[1],[0,0,1])^
    let target = bpy.primitive_cube_add(s)^
    let cutter = bpy.primitive_cube_add(s)^
    bpy.object_set_transform(s,cutter,null,null,[0.5,0.5,2])^
    let cut_mesh = bpy.data_get(s,cutter,'object')^.mesh
    bpy.mesh_set_face_smooth(s,cut_mesh,[true,true,true,true,true,true])^
    bpy.modifier_new(s,target,'boolean',{operand:cutter})^
    let cut_graph = bpy.depsgraph(s)^
    let cut_view = bpy.evaluated_get(cut_graph,target)^
    let cut = bpy.evaluated_geometry(cut_graph,cut_view)^
    let normals = bpy.evaluated_corner_normals(cut_graph,cut_view)^
    return {triangulate:areas_match(triangles,ref.triangulate)^,
        extrude:areas_match(bpy.data_get(s,extrusion,'mesh')^.geometry,ref.extrude)^,
        attached:areas_match(bpy.data_get(s,attached_mesh,'mesh')^.geometry,ref.attached)^,
        solidify:areas_match(bpy.data_get(s,shell,'mesh')^.geometry,ref.solidify)^,
        weld:welded.merged == 1 and areas_match(bpy.data_get(s,weld,'mesh')^.geometry,ref.weld)^,
        boolean:areas_match(cut,ref.boolean)^ and len(normals) == len(cut.corners)}
}

pn preview_export(ref) map^ {
    var s = bpy.new_session()^
    let id = bpy.mesh_new(s,"Fold")^
    bpy.mesh_from_pydata(s,id,ref.positions,[],ref.faces)^
    bpy.mesh_set_face_smooth(s,id,ref.flags)^
    let red = bpy.material_new(s,"Red",[1,0,0,1])^
    let blue = bpy.material_new(s,"Blue",[0,0,1,1])^
    bpy.mesh_set_materials(s,id,[red,blue],[0,0,1,1])^
    bpy.mesh_set_uvs(s,id,[for (i in 0 to 11) [i/12,0.25]])^
    let object_id = bpy.object_new(s,"Fold",id)^
    bpy.collection_link(s,bpy.active_collection(s),object_id)^
    let preview = bpy.to_scene(s)^
    let resources = content(preview)^[0]
    let draws = [for (entry in content(resources)^ where name(entry)^ == 'geometry') entry]
    let expected = [for (n in ref.normals) for (c in mesh.basis_point(n)^) c]
    let actual = [for (draw in draws) for (x in draw.normals) x]
    let document = glb.parse_document(bpy.encode_glb(s)^)^.json
    let primitives = document.meshes[0].primitives
    let good_glb = len(primitives) == 2 and all([for (p in primitives)
        document.accessors[p.attributes.NORMAL].count == 6 and document.accessors[p.attributes.TEXCOORD_0].count == 6])
    let overrides = [for (i in 0 to 11) if (i == 0) [1,0,0] else [0,0,0]]
    bpy.mesh_set_corner_normals(s,id,overrides)^
    let retained = bpy.mesh_corner_normals(s,id)^
    return {draw:len(expected) == len(actual) and all([for (i,x in actual) abs(x-expected[i]) < NORMAL_TOLERANCE]),
        glb:good_glb, custom:retained[0] == [1,0,0] and matches_vectors(retained,ref.custom_normals,0.00006)^}
}

pn main() {
    let ref = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.smoothing
    return {point:corner_case(ref.cases.points)^, indexed:indexed_case(ref.cases.points)^, mixed:corner_case(ref.cases.mixed)^,
        same_winding:corner_case(ref.cases.same_winding)^, nonmanifold:corner_case(ref.cases.nonmanifold)^,
        cancelled:corner_case(ref.cases.cancelled)^,
        edits:edits(ref)^, preview_export:preview_export(ref.cases.mixed)^}
}
