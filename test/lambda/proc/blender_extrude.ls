import bpy: lambda.scene.blender

pn checks() array^ {
    let expected = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.extrude
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Sheet")^
    let vertices = [[0,0,0],[1,0,0],[1,1,0],[0,1,0]]
    bpy.mesh_from_pydata(s,mesh,vertices,[],[[0,1,2,3]])^
    bpy.mesh_set_uvs(s,mesh,[[0,0],[1,0],[1,1],[0,1]])^
    let frozen = bpy.data_get(s,mesh,'mesh')^.geometry
    let invalid = bpy.mesh_extrude_faces(s,mesh,[0],[1,0,0])
    let caps = bpy.mesh_extrude_faces(s,mesh,[0],[0,0,2])^
    let box = bpy.data_get(s,mesh,'mesh')^.geometry
    let extra = bpy.mesh_extrude_faces(s,mesh,caps,[0,0,1])^
    let cap = bpy.data_get(s,mesh,'mesh')^.geometry
    return [invalid is error, frozen.vertices == vertices, caps == [1],
        [len(box.vertices)^,len(box.edges)^,len(box.faces)^] == expected.free,
        box.faces[0] == [3,2,1,0], box.faces[1] == [4,5,6,7], len(box.uvs)^ == 24,
        [len(cap.vertices)^,len(cap.edges)^,len(cap.faces)^] == expected.attached and extra == [5]]
}

fn volume(mesh) number^ {
    let total = sum([for (face in mesh.triangles, let a = mesh.vertices[mesh.corners[face[0]][0]],
        let b = mesh.vertices[mesh.corners[face[1]][0]], let c = mesh.vertices[mesh.corners[face[2]][0]])
        a[0]*(b[1]*c[2]-b[2]*c[1])+a[1]*(b[2]*c[0]-b[0]*c[2])+a[2]*(b[0]*c[1]-b[1]*c[0])]);
    total/6
}

pn solidify_checks() array^ {
    let expected = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.solidify
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Shell")^
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[1,0,0],[1,1,0],[0,1,0]],[],[[0,1,2,3]])^
    let obj = bpy.object_new(s,"Shell",mesh)^
    let modifier = bpy.modifier_new(s,obj,'solidify',{thickness:0.25,offset:0.0})^
    let graph = bpy.depsgraph(s)^
    let shell = bpy.evaluated_geometry(graph,bpy.evaluated_get(graph,obj)^)^
    let min_corner = [for (i in 0 to 2) min([for (p in shell.vertices) p[i]])^]
    let max_corner = [for (i in 0 to 2) max([for (p in shell.vertices) p[i]])^]
    let source = bpy.data_get(s,mesh,'mesh')^.geometry
    let rejected = bpy.mesh_solidify(s,mesh,0)
    let applied = bpy.mesh_solidify(s,mesh,0.25,0.0)^
    let baked = bpy.data_get(s,mesh,'mesh')^.geometry
    return [rejected is error, len(source.faces)^ == 1, len(shell.faces)^ == 6,
        [min_corner,max_corner] == expected.bounds, abs(volume(shell)^-expected.volume) < 0.000001,
        applied and baked == shell]
}

pn main() {
    return {extrude:checks() ^ {^.message}, solidify:solidify_checks() ^ {^.message}}
}
