import bpy: lambda.scene.blender
import glb: lambda.scene.glb

fn box_vertices(x,y,z) array => [[0-x,0-y,0-z],[x,0-y,0-z],[x,y,0-z],[0-x,y,0-z],
    [0-x,0-y,z],[x,0-y,z],[x,y,z],[0-x,y,z]]
let BOX_FACES = [[3,2,1,0],[4,5,6,7],[0,1,5,4],[1,2,6,5],[2,3,7,6],[3,0,4,7]]

pn box(var s, object_name, size, slots, material_index) string^ {
    let mesh = bpy.mesh_new(s,object_name)^
    bpy.mesh_from_pydata(s,mesh,box_vertices(size[0],size[1],size[2]),[],BOX_FACES)^
    let indices = [for (face in BOX_FACES) material_index]
    bpy.mesh_set_materials(s,mesh,slots,indices)^
    let id = bpy.object_new(s,object_name,mesh)^
    bpy.collection_link(s,bpy.active_collection(s),id)^
    return id
}

fn volume(mesh) number^ {
    let times_six = sum([for (tri in mesh.triangles,
        let a = mesh.vertices[mesh.corners[tri[0]][0]],
        let b = mesh.vertices[mesh.corners[tri[1]][0]],
        let c = mesh.vertices[mesh.corners[tri[2]][0]])
        a[0]*(b[1]*c[2]-b[2]*c[1])+a[1]*(b[2]*c[0]-b[0]*c[2])+a[2]*(b[0]*c[1]-b[1]*c[0])]);
    times_six/6
}

fn bounds(mesh) array^ => [for (axis in 0 to 2, let coords = [for (p in mesh.vertices) p[axis]])
    [min(coords)^,max(coords)^]]

fn evaluate(graph, id) map^ => bpy.evaluated_geometry(graph,bpy.evaluated_get(graph,id)^)^
fn close_volume(mesh, expected) bool^ => abs(volume(mesh)^-expected) < 0.000002

fn contains_points(vertices, samples, tolerance_squared) bool =>
    all([for (p in samples)
        any([for (v in vertices, let x = v[0]-p[0], let y = v[1]-p[1], let z = v[2]-p[2])
            x*x+y*y+z*z < tolerance_squared])])

pn checks() map^ {
    let expected = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.modifier_meshes
    var s = bpy.new_session()^
    let steel = bpy.material_new(s,"Steel")^
    let cut = bpy.material_new(s,"Cut")^
    let target = box(s,"Bracket",[2,1,0.5],[steel,cut],0)^
    let cutter = box(s,"Cutter",[0.5,0.4,2],[steel,cut],1)^
    bpy.object_set_visibility(s,cutter,true,true)^
    let modifier = bpy.modifier_new(s,target,'boolean',{operand:cutter})^
    let graph = bpy.depsgraph(s)^
    let difference = evaluate(graph,target)^
    let difference_ok = close_volume(difference,expected.difference.volume)^ and bounds(difference)^ == [[-2,2],[-1,1],[-0.5,0.5]] and
        sort(unique(difference.material_indices)^)^ == [0,1]
    bpy.modifier_set(s,target,modifier,{operation:'union'})^
    let union_ok = close_volume(evaluate(bpy.depsgraph(s,graph)^,target)^,expected.union.volume)^
    bpy.modifier_set(s,target,modifier,{operation:'intersect'})^
    let intersection_ok = close_volume(evaluate(bpy.depsgraph(s,graph)^,target)^,expected.intersect.volume)^
    bpy.modifier_set(s,target,modifier,{operation:'difference'})^
    bpy.object_set_transform(s,cutter,[1.9,0,0])^
    let moved = bpy.depsgraph(s,graph)^
    let moved_ok = close_volume(evaluate(moved,target)^,expected.move_partial.volume)^ and evaluate(graph,target)^ == difference
    bpy.object_set_transform(s,cutter,[2.5,0,0])^
    let touching_ok = close_volume(evaluate(bpy.depsgraph(s,moved)^,target)^,expected.touching.volume)^
    bpy.modifier_set(s,target,modifier,null,false)^
    let bad = bpy.modifier_new(s,target,'bevel',{width:0.125,segments:33})
    let bevel = bpy.modifier_new(s,target,'bevel',{width:0.125})^
    let solid = bpy.depsgraph(s)^
    let bevel_ok = close_volume(evaluate(solid,target)^,expected.bevel["1"].volume)^
    var round_ok = true
    var segments = 2
    while (segments <= 8) {
        bpy.modifier_set(s,target,bevel,{segments:segments})^
        let current = evaluate(bpy.depsgraph(s,solid)^,target)^
        let reference = expected.bevel[string(segments)]
        let samples_ok = contains_points(current.vertices,reference.corner_samples,0.000000063)
        round_ok = round_ok and close_volume(current,reference.volume)^ and
            len(current.vertices) == reference.vertices and samples_ok
        segments = segments+1
    }
    bpy.modifier_set(s,target,bevel,{width:1.0,segments:3})^
    let clamped = evaluate(bpy.depsgraph(s,solid)^,target)^
    let clamp_ok = close_volume(clamped,expected.bevel_overlap["3"].volume)^ and
        len(clamped.vertices) == expected.bevel_overlap["3"].vertices
    bpy.modifier_set(s,target,bevel,{use_clamp_overlap:false})^
    let unclamped = bpy.depsgraph(s,solid)
    bpy.modifier_set(s,target,bevel,{width:0.125,segments:1,edge:[0,1],use_clamp_overlap:true})^
    let edge_ok = close_volume(evaluate(bpy.depsgraph(s,solid)^,target)^,expected.selected_edge_bevel.volume)^
    bpy.modifier_set(s,target,bevel,{width:2.0})^
    let edge_clamp_ok = close_volume(evaluate(bpy.depsgraph(s,solid)^,target)^,expected.selected_edge_overlap.volume)^
    bpy.modifier_set(s,target,bevel,{width:0.125,edge:null})^
    bpy.modifier_move(s,target,bevel,0)^
    bpy.modifier_set(s,target,modifier,null,true)^
    bpy.object_set_transform(s,cutter,[0,0,0])^
    let combined = bpy.depsgraph(s)^
    let stack_ok = close_volume(evaluate(combined,target)^,expected.bevel_then_difference.volume)^
    let document = glb.parse_document(bpy.encode_glb(s)^)^
    let bracket_node = [for (node in document.json.nodes where node.name == "Bracket") node][0]
    let export_ok = len(document.json.meshes[bracket_node.mesh].primitives)^ == 2 and len(document.json.nodes)^ == 1
    let cycle_link = bpy.modifier_new(s,cutter,'boolean',{operand:target})^
    let cycle = bpy.depsgraph(s)
    bpy.modifier_remove(s,cutter,cycle_link)^
    let transfer_material = bpy.material_new(s,"Transferred cut",[0,0,1,1])^
    let cutter_mesh = bpy.data_get(s,cutter,'object')^.mesh
    bpy.mesh_set_material(s,cutter_mesh,transfer_material)^
    bpy.modifier_set(s,target,modifier,{material_mode:'transfer'})^
    let transfer_doc = glb.parse_document(bpy.encode_glb(s)^)^
    let transfer_node = [for (node in transfer_doc.json.nodes where node.name == "Bracket") node][0]
    let transfer_ok = len(transfer_doc.json.meshes[transfer_node.mesh].primitives)^ == 2 and
        len(transfer_doc.json.materials)^ == 2 and any([for (m in transfer_doc.json.materials)
            m.pbrMetallicRoughness.baseColorFactor == [0,0,1,1]])
    let directions = [[0,0,-1],[0,0,1],[0,-1,0],[1,0,0],[0,1,0],[-1,0,0]]
    bpy.mesh_set_corner_normals(s,cutter_mesh,[for (n in directions) for (i in 0 to 3) n])^
    let with_normals = evaluate(bpy.depsgraph(s)^,target)^
    let cut_normals = [for (i,c in with_normals.corners where
        with_normals.material_indices[c[2]] != 0) with_normals.normals[i]]
    let normals_ok = len(cut_normals) > 0 and all([for (n in cut_normals) abs(n[0])+abs(n[1]) == 1 and n[2] == 0])
    let no_cycle = close_volume(evaluate(bpy.depsgraph(s)^,target)^,expected.bevel_then_difference.volume)^
    return {difference:difference_ok, union:union_ok, intersection:intersection_ok, moved:moved_ok,
        touching:touching_ok, invalid_bevel:bad is error, bevel:bevel_ok, round:round_ok, clamp:clamp_ok, overlap_error:unclamped is error,
        selected_edge:edge_ok, selected_edge_clamp:edge_clamp_ok, stack:stack_ok,
        export:export_ok, cycle:cycle is error, transferred:transfer_ok, normals:normals_ok, recovered:no_cycle}
}

pn selected_bevels() map^ {
    let expected = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.modifier_meshes.selected_edges
    var s = bpy.new_session()^
    let id = box(s,"Selected bracket",[2,1,0.5],[],0)^
    let base = bpy.depsgraph(s)^
    let modifier = bpy.modifier_new(s,id,'bevel',{width:0.125,edges:[]})^
    let empty = evaluate(bpy.depsgraph(s,base)^,id)^ == evaluate(base,id)^
    let bad_segments = bpy.modifier_set(s,id,modifier,{segments:0,edges:[[0,1],[0,4]]})
    let duplicate = bpy.modifier_set(s,id,modifier,{edges:[[0,1],[1,0]]})
    let conflicting = bpy.modifier_set(s,id,modifier,{edge:[0,1],edges:[[0,4]]})
    let bad_shape = bpy.modifier_set(s,id,modifier,{edges:[[0],[0,4]]})
    let atomic = evaluate(bpy.depsgraph(s,base)^,id)^ == evaluate(base,id)^
    bpy.modifier_set(s,id,modifier,{edges:[[0,6]]})^
    let missing = bpy.depsgraph(s)
    let selections = {separate:[[0,1],[6,7]],opposite_on_face:[[0,1],[2,3]],
        right_angle:[[0,1],[0,4]],corner:[[0,1],[0,4],[0,3]],
        rim:[[0,1],[1,2],[2,3],[3,0]]}
    let names = ["separate","opposite_on_face","right_angle","corner","rim"]
    var geometry_ok = true
    var clamp_ok = true
    var index = 0
    while (index < len(names)) {
        let name = names[index]
        let pairs = selections[name]
        bpy.modifier_set(s,id,modifier,{edges:pairs,width:0.125})^
        let result = evaluate(bpy.depsgraph(s,base)^,id)^
        let reference = expected[name]["0.125"]
        geometry_ok = geometry_ok and close_volume(result,reference.volume)^ and
            contains_points(result.vertices,reference.positions,0.00000000001) and
            contains_points(reference.positions,result.vertices,0.00000000001)
        bpy.modifier_set(s,id,modifier,{width:2.0})^
        let clamped = evaluate(bpy.depsgraph(s,base)^,id)^
        clamp_ok = clamp_ok and close_volume(clamped,expected[name]["2.0"].volume)^
        index = index+1
    }
    bpy.modifier_set(s,id,modifier,{edges:[[0,1],[0,4],[0,3]],width:0.125})^
    let corner = evaluate(bpy.depsgraph(s,base)^,id)^
    bpy.modifier_set(s,id,modifier,{edges:[[3,0],[4,0],[1,0]]})^
    let unordered = evaluate(bpy.depsgraph(s,base)^,id)^ == corner
    bpy.modifier_set(s,id,modifier,{segments:8,edges:[[0,1],[6,7]]})^
    let rounded = evaluate(bpy.depsgraph(s,base)^,id)^
    let expected_round = expected.separate.rounded["8"]
    let round_ok = close_volume(rounded,expected_round.volume)^ and len(rounded.vertices) == expected_round.vertices
    return {geometry:geometry_ok,clamp:clamp_ok,empty:empty,unordered:unordered,round:round_ok,
        errors:duplicate is error and conflicting is error and bad_shape is error and missing is error and bad_segments is error and atomic}
}

pn concave_bevels() map^ {
    let expected = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.concave_bevel
    var s = bpy.new_session()^
    let profile = [[0,0],[3,0],[3,1],[1,1],[1,3],[0,3]]
    let vertices = [for (z in [0,2]) for (p in profile) [p[0],p[1],z]]
    let faces = [[5,4,3,2,1,0],[6,7,8,9,10,11],
        *[for (i in 0 to 5, let j = (i+1)%6) [i,j,j+6,i+6]]]
    let mesh = bpy.mesh_new(s,"Notched prism")^
    bpy.mesh_from_pydata(s,mesh,vertices,[],faces)^
    let obj = bpy.object_new(s,"Notched prism",mesh)^
    bpy.collection_link(s,bpy.active_collection(s),obj)^
    let modifier = bpy.modifier_new(s,obj,'bevel',{width:0.125})^
    let names = ["all","notch","mixed","corner"]
    let selections = {all:null,notch:[[3,9]],mixed:[[3,9],[1,7]],corner:[[3,9],[2,3],[3,4]]}
    var index = 0
    var geometry_ok = true
    var clamped_ok = true
    while (index < len(names)) {
        let name = names[index]
        bpy.modifier_set(s,obj,modifier,{width:0.125,edges:selections[name]})^
        let current = evaluate(bpy.depsgraph(s)^,obj)^
        let reference = expected[name]["0.125"]
        geometry_ok = geometry_ok and close_volume(current,reference.volume)^ and
            len(current.vertices) == reference.vertices and
            contains_points(current.vertices,reference.positions,0.00000000001)
        bpy.modifier_set(s,obj,modifier,{width:4.0})^
        let clamped = evaluate(bpy.depsgraph(s)^,obj)^
        let limit = expected[name]["4.0"]
        clamped_ok = clamped_ok and close_volume(clamped,limit.volume)^ and len(clamped.vertices) == limit.vertices
        index = index+1
    }
    bpy.modifier_set(s,obj,modifier,{width:0.125,segments:8,edges:[[3,9],[1,7]]})^
    let mixed = evaluate(bpy.depsgraph(s)^,obj)^
    let round_mixed = expected.mixed.rounded["8"]
    bpy.modifier_set(s,obj,modifier,{segments:2,edge:[3,9],edges:null})^
    let notch = evaluate(bpy.depsgraph(s)^,obj)^
    let round_notch = expected.notch.rounded["2"]
    let round_ok = close_volume(mixed,round_mixed.volume)^ and len(mixed.vertices) == round_mixed.vertices and
        close_volume(notch,round_notch.volume)^ and len(notch.vertices) == round_notch.vertices
    let junction_names = ["all","corner","mixed_pair","convex_pair"]
    let junction_edges = {all:null,corner:[[3,9],[2,3],[3,4]],mixed_pair:[[3,9],[8,9]],convex_pair:[[0,1],[0,5]]}
    var junctions_ok = true
    var i = 0
    while (i < len(junction_names)) {
        let name = junction_names[i]
        bpy.modifier_set(s,obj,modifier,{width:0.125,segments:8,edge:null,edges:junction_edges[name]})^
        let result = evaluate(bpy.depsgraph(s)^,obj)^
        let reference = expected[name].rounded["8"]
        junctions_ok = junctions_ok and close_volume(result,reference.volume)^ and len(result.vertices) == reference.vertices
        if (name == "all") {
            let cap = [for (p in result.vertices where abs(p[0]-1)<0.14 and abs(p[1]-1)<0.14 and p[2]>1.85) p]
            junctions_ok = junctions_ok and len(cap) == len(reference.corner)^ and
                contains_points(cap,reference.corner,0.0000021) and contains_points(reference.corner,cap,0.0000021)
        }
        i = i+1
    }
    bpy.modifier_set(s,obj,modifier,{width:4.0,segments:1,edge:null,edges:null,use_clamp_overlap:false})^
    let invalid = bpy.depsgraph(s)
    let original = bpy.data_get(s,mesh,'mesh')^.geometry
    bpy.modifier_set(s,obj,modifier,{width:0.125,use_clamp_overlap:true})^
    let exported = glb.parse_document(bpy.encode_glb(s)^)^
    return {geometry:geometry_ok,clamp:clamped_ok,round:round_ok,junctions:junctions_ok,atomic:invalid is error and original.faces == faces and
        original.vertices == vertices,export:len(exported.json.meshes[0].primitives)^ == 1}
}

pn boolean_then_bevel() map^ {
    let expected = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.boolean_then_bevel
    var s = bpy.new_session()^
    let steel = bpy.material_new(s,"Reverse steel")^
    let cut = bpy.material_new(s,"Reverse cut")^
    let bracket = box(s,"Reverse stack",[2,1,0.5],[steel,cut],0)^
    let tool = box(s,"Reverse cutter",[0.5,0.4,2],[steel,cut],1)^
    let second = box(s,"Second bore",[0.5,0.4,2],[steel,cut],1)^
    bpy.object_set_visibility(s,tool,true,true)^
    bpy.object_set_visibility(s,second,true,true)^
    bpy.modifier_new(s,bracket,'boolean',{operand:tool})^
    let second_cut = bpy.modifier_new(s,bracket,'boolean',{operand:second})^
    bpy.modifier_set(s,bracket,second_cut,null,false)^
    let bevel = bpy.modifier_new(s,bracket,'bevel',{width:0.125,loop_slide:false})^
    let initial = bpy.depsgraph(s)^
    let centered = evaluate(initial,bracket)^
    bpy.modifier_set(s,bracket,bevel,{segments:3})^
    let round_bore = evaluate(bpy.depsgraph(s,initial)^,bracket)^
    let rounded = expected.center.rounded["3"]
    let round_ok = abs(volume(round_bore)^-rounded.volume) < 0.0018 and len(round_bore.vertices) == rounded.vertices
    bpy.modifier_set(s,bracket,bevel,{segments:1})^
    let bore_wall_triangles = [for (i,f in centered.faces, let points = [for (v in f) centered.vertices[v]])
        if (all([for (p in points) abs(p[0]-0.5) < 0.0000001]) or
            all([for (p in points) abs(p[0]+0.5) < 0.0000001]) or
            all([for (p in points) abs(p[1]-0.4) < 0.0000001]) or
            all([for (p in points) abs(p[1]+0.4) < 0.0000001])) centered.material_indices[i] else null]
    let wall_materials = [for (id in bore_wall_triangles where id != null) id]
    let labels = ["center","near","partial","disjoint","two_bores"]
    let positions = [0,1.2,1.9,3,-1]
    var correct = len(wall_materials) == 8 and all([for (m in wall_materials) m == 1])
    var clamped = true
    var index = 0
    while (index < len(labels)) {
        let name = labels[index]
        bpy.object_set_transform(s,tool,[positions[index],0,0])^
        if (name == "two_bores") {
            bpy.object_set_transform(s,second,[1,0,0])^
            bpy.modifier_set(s,bracket,second_cut,null,true)^
        }
        bpy.modifier_set(s,bracket,bevel,{width:0.125})^
        let result = evaluate(bpy.depsgraph(s,initial)^,bracket)^
        let reference = expected[name]["0.125"]
        correct = correct and close_volume(result,reference.volume)^ and
            len(result.vertices) == reference.vertices and
            contains_points(result.vertices,reference.positions,0.00000000001) and
            sort(unique(result.material_indices)^)^ == reference.material_indices
        bpy.modifier_set(s,bracket,bevel,{width:0.75})^
        let limited = evaluate(bpy.depsgraph(s,initial)^,bracket)^
        clamped = clamped and close_volume(limited,expected[name]["0.75"].volume)^
        index = index+1
    }
    bpy.modifier_set(s,bracket,bevel,{width:0.125,loop_slide:true})^
    let unavailable = bpy.depsgraph(s,initial)
    bpy.modifier_set(s,bracket,bevel,{loop_slide:false})^
    let exported = glb.parse_document(bpy.encode_glb(s)^)^
    let mesh = bpy.data_get(s,bpy.data_get(s,bracket,'object')^.mesh,'mesh')^.geometry
    return {geometry:correct,clamp:clamped,round:round_ok,export:len(exported.json.meshes[0].primitives)^ == 2,
        snapshots:unavailable is error and evaluate(initial,bracket)^ == centered and mesh.faces == BOX_FACES}
}

fn matches_uv_reference(mesh, rows) bool =>
    all([for (i,c in mesh.corners, let v = mesh.vertices[c[0]], let uv = mesh.uvs[i])
        any([for (r in rows)
            abs(v[0]-r[0])+abs(v[1]-r[1])+abs(v[2]-r[2])+abs(uv[0]-r[3])+abs(uv[1]-r[4]) < 0.000003])])

pn bevel_uvs() map^ {
    let oracle = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.bevel_uv
    var s = bpy.new_session()^
    let id = box(s,"Mapped bracket",[2,1,0.5],[],0)^
    let mesh = bpy.data_get(s,id,'object')^.mesh
    let vertices = box_vertices(2,1,0.5)
    let uv = [for (face in BOX_FACES) for (i in face, let p = vertices[i])
        [0.5+(p[0]+p[1]+2*p[2])/4,0.25+(p[0]-2*p[1]+p[2])/5]]
    bpy.mesh_set_uvs(s,mesh,uv)^
    let bevel = bpy.modifier_new(s,id,'bevel',{width:0.125})^
    let first = bpy.depsgraph(s)^
    let all_edges = evaluate(first,id)^
    let model = glb.parse_document(bpy.encode_glb(s)^)^
    let exported = model.json.meshes[0].primitives[0].attributes.TEXCOORD_0 is int
    bpy.modifier_set(s,id,bevel,{edge:[0,1]})^
    let selected = evaluate(bpy.depsgraph(s,first)^,id)^
    bpy.modifier_set(s,id,bevel,{segments:2})^
    let rounded = bpy.depsgraph(s,first)
    bpy.modifier_set(s,id,bevel,{segments:1})^
    bpy.mesh_set_uvs(s,mesh,[[42,42], *[for (i,p in uv where i != 0) p]])^
    let seam = bpy.depsgraph(s,first)
    return {all:matches_uv_reference(all_edges,oracle.all),selected:matches_uv_reference(selected,oracle.selected),
        glb:exported,errors:rounded is error and seam is error and
            evaluate(first,id)^ == all_edges}
}

pn oblique_bevel_case(vertices, expected) bool^ {
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Tetrahedron")^
    bpy.mesh_from_pydata(s,mesh,vertices,[],[[0,2,1],[0,1,3],[1,2,3],[2,0,3]])^
    let id = bpy.object_new(s,"Tetrahedron",mesh)^
    bpy.collection_link(s,bpy.active_collection(s),id)^
    let bevel = bpy.modifier_new(s,id,'bevel',{width:0.125,segments:2})^
    let small = evaluate(bpy.depsgraph(s)^,id)^
    let small_reference = expected["2"]
    bpy.modifier_set(s,id,bevel,{segments:8})^
    let rounded = evaluate(bpy.depsgraph(s)^,id)^
    let large_reference = expected["8"]
    return len(small.vertices) == small_reference.vertices and
        contains_points(small.vertices,small_reference.positions,0.00000000001) and
        abs(volume(small)^-small_reference.volume) < 0.00008 and
        len(rounded.vertices) == large_reference.vertices and abs(volume(rounded)^-large_reference.volume) < 0.00008
}

pn oblique_bevels() bool^ {
    let oracle = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.oblique_bevel
    return oblique_bevel_case([[-2,-1,-0.5],[2,-1,-0.5],[0,1,-0.5],[0,0,1]],oracle.skew)^ and
        oblique_bevel_case([[0,0,0],[3,0,0],[0,2,0],[0,0,1]],oracle.right)^ and
        oblique_bevel_case([[1,1,1],[-1,-1,1],[-1,1,-1],[1,-1,-1]],oracle.regular)^
}

fn ray_matches(s, result, reference) bool^ {
    let object_name = if (result.object == null) null else bpy.data_get(s,result.object,'object')^.name;
    result.hit == reference.hit and object_name == reference.object and
        contains_points([result.location],[reference.location],0.00000000001) and
        contains_points([result.normal],[reference.normal],0.00000000001) and
        (reference.matrix == null or all([for (i,v in reference.matrix) abs(result.matrix[i]-v)<0.000001])) and
        (reference.index == null or result.index == reference.index)
}

pn ray_picking() map^ {
    let expected = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.ray_cast
    var s = bpy.new_session()^
    let bracket = box(s,"Ray bracket",[2,1,0.5],[],0)^
    let cutter = box(s,"Ray cutter",[0.5,0.4,2],[],0)^
    let copy = bpy.object_new(s,"Shared user",bpy.data_get(s,bracket,'object')^.mesh)^
    bpy.collection_link(s,bpy.active_collection(s),copy)^
    bpy.object_set_transform(s,copy,[7,0,0])^
    bpy.object_set_visibility(s,cutter,true,true)^
    let authored = bpy.depsgraph(s)^
    let original = ray_matches(s,bpy.ray_cast(authored,[1.5,0.2,3],[0,0,-4],100)^,expected.original)^ and
        ray_matches(s,bpy.ray_cast(authored,[8.5,0.2,3],[0,0,-4],100)^,expected.shared)^ and
        ray_matches(s,bpy.ray_cast(authored,[1.5,0.2,3],[0,0,-1.0e-220],100)^,expected.original)^
    bpy.object_set_transform(s,bracket,null,null,[-1,1,1])^
    let reflected = ray_matches(s,bpy.ray_cast(bpy.depsgraph(s,authored)^,[1.5,0.2,3],[0,0,-1])^,expected.reflected)^
    bpy.object_set_transform(s,bracket,null,null,[1,1,0])^
    let collapsed = bpy.depsgraph(s,authored)^
    let collapsed_ok = ray_matches(s,bpy.ray_cast(collapsed,[1.5,0.2,3],[0,0,-1])^,expected.collapsed)^ and
        ray_matches(s,bpy.ray_cast(collapsed,[8.5,0.2,3],[0,0,-1])^,expected.past_collapsed)^
    bpy.object_set_transform(s,bracket,null,null,[1,1,1])^
    bpy.modifier_new(s,bracket,'boolean',{operand:cutter})^
    let center = bpy.depsgraph(s,authored)^
    let cut = ray_matches(s,bpy.ray_cast(center,[0,0,3],[0,0,-4])^,expected.center_hole)^ and
        ray_matches(s,bpy.ray_cast(center,[0,0,0],[4,0,0])^,expected.wall)^ and
        ray_matches(s,bpy.ray_cast(center,[1.5,0.2,3],[0,0,-4],2.4)^,expected.short)^
    bpy.object_set_transform(s,cutter,[1.2,0,0])^
    let shifted = bpy.depsgraph(s,center)^
    let movement = ray_matches(s,bpy.ray_cast(shifted,[0,0,3],[0,0,-1])^,expected.old_hole_closed)^ and
        ray_matches(s,bpy.ray_cast(shifted,[1.2,0,3],[0,0,-1])^,expected.new_hole)^ and
        not bpy.ray_cast(center,[0,0,3],[0,0,-1])^.hit
    bpy.object_set_visibility(s,cutter,null,false)^
    let shown = ray_matches(s,bpy.ray_cast(bpy.depsgraph(s,shifted)^,[1.2,0,3],[0,0,-1])^,expected.visible_cutter)^
    let bad = bpy.ray_cast(shifted,[0,0,3],[0,0,0])
    return {authored:original,reflected:reflected,collapsed:collapsed_ok,cut:cut,movement:movement,visibility:shown,invalid:bad is error}
}

pn reference_trace() bool^ {
    let oracle = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^
    let expected = oracle.authoring
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,expected.mesh_names[0])^
    let second = bpy.mesh_new(s,expected.mesh_names[0])^
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[1,0,0],[0,1,0]],[],[[0,1,2]])^
    let one = bpy.object_new(s,expected.object_names[0],mesh)^
    let two = bpy.object_new(s,expected.object_names[0],mesh)^
    let main = bpy.active_collection(s)
    let other = bpy.collection_new(s,"Oracle Copy")^
    bpy.collection_link(s,main,one)^
    bpy.collection_link(s,main,two)^
    bpy.collection_link(s,other,two)^
    bpy.collection_unlink(s,main,two)^
    let mesh_data = bpy.data_get(s,mesh,'mesh')^.geometry
    let cube = bpy.primitive_cube_add(s)^
    let modifier = bpy.modifier_new(s,cube,'triangulate')^
    let cube_mesh = bpy.data_get(s,bpy.data_get(s,cube,'object')^.mesh,'mesh')^.geometry
    let evaluated = evaluate(bpy.depsgraph(s)^,cube)^
    return [for (id in [mesh,second]) bpy.data_get(s,id,'mesh')^.name] == expected.mesh_names and
        [for (id in [one,two]) bpy.data_get(s,id,'object')^.name] == expected.object_names and
        len(bpy.mesh_users(s,mesh)^)== expected.shared_users and mesh_data.faces == expected.faces and
        sort([for (edge in mesh_data.edges) sort(edge)^]) == expected.edges and
        len([for (c in bpy.data_blocks(s,'collection')^ where contains(c.objects,two)^) c]) == expected.remaining_memberships and
        len(cube_mesh.faces)^ == oracle.triangulation.original_faces and
        len(evaluated.faces)^ == oracle.triangulation.evaluated_faces
}

pn boolean_lifecycle() bool^ {
    let ref = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.boolean_lifecycle
    var s = bpy.new_session()^
    let target = bpy.primitive_cube_add(s)^
    let modifier = bpy.modifier_new(s,target,'boolean')^
    let initial = bpy.depsgraph(s)^
    let unassigned = close_volume(evaluate(initial,target)^,ref.unassigned.volume)^
    let invalid = bpy.modifier_set(s,target,modifier,{operand:"invalid"})
    let untouched = bpy.object_modifiers(s,target)^ == bpy.object_modifiers(initial.authored,target)^
    let cutter = bpy.primitive_cube_add(s,1)^
    bpy.object_set_transform(s,cutter,null,null,[1,1,4])^
    bpy.modifier_set(s,target,modifier,{operand:cutter})^
    let assigned_graph = bpy.depsgraph(s,initial)^
    let assigned = close_volume(evaluate(assigned_graph,target)^,ref.assigned.volume)^
    let empty = bpy.object_new(s,"Cutter parent")^
    bpy.object_set_transform(s,empty,[3,0,0])^
    bpy.object_set_parent(s,cutter,empty)^
    let reparented_graph = bpy.depsgraph(s,assigned_graph)^
    let reparented = close_volume(evaluate(reparented_graph,target)^,ref.reparented.volume)^
    bpy.collection_unlink(s,bpy.active_collection(s),cutter)^
    let blocked = bpy.object_remove(s,cutter,false)
    bpy.object_remove(s,cutter)^
    let removed_graph = bpy.depsgraph(s,reparented_graph)^
    let removed = close_volume(evaluate(removed_graph,target)^,ref.removed.volume)^
    let retained = bpy.object_modifiers(s,target)^
    let cleared = len(retained)^ == ref.stack_size and retained[0].id == modifier and
        (retained[0].settings.operand == null) == ref.operand_cleared
    let replacement = bpy.primitive_cube_add(s,1)^
    bpy.object_set_transform(s,replacement,null,null,[1,1,4])^
    bpy.modifier_set(s,target,modifier,{operand:replacement})^
    let reassigned = close_volume(evaluate(bpy.depsgraph(s,removed_graph)^,target)^,ref.reassigned.volume)^
    return unassigned and assigned and reparented and removed and cleared and reassigned and
        invalid is error and untouched and blocked is error and close_volume(evaluate(assigned_graph,target)^,ref.assigned.volume)^
}

pn main() {
    return {*:checks() ^ {^.message}, selected_edges:selected_bevels() ^ {^.message}, concave:concave_bevels() ^ {^.message},
        reverse_stack:boolean_then_bevel() ^ {^.message}, uvs:bevel_uvs() ^ {^.message},
        oblique:oblique_bevels() ^ {^.message}, picking:ray_picking() ^ {^.message},
        reference_trace:reference_trace() ^ {^.message}, lifecycle:boolean_lifecycle() ^ {^.message}}
}
