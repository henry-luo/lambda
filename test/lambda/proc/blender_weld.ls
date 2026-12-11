import bpy: lambda.scene.blender

pn check() array^ {
    let expected = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.weld
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Weld")^
    let source = [[0,0,0],[0.00005,0,0],[1,0,0],[0,1,0],[2,2,0]]
    let uv = [[0,0],[1,0],[0,1],[0.25,0],[1,0],[0,1],[0,0],[0.25,0],[0,1]]
    bpy.mesh_from_pydata(s,mesh,source,[[1,4]],[[0,2,3],[1,2,3],[0,1,3]])^
    bpy.mesh_set_uvs(s,mesh,uv)^
    let frozen = bpy.data_get(s,mesh,'mesh')^.geometry
    let invalid = bpy.mesh_weld(s,mesh,0.1,[0,5])
    let no_change = bpy.mesh_weld(s,mesh,0.0001,[1,3])^
    let merged = bpy.mesh_weld(s,mesh)^
    let result = bpy.data_get(s,mesh,'mesh')^.geometry
    return [invalid is error, no_change.merged == 0, merged.merged == 1, merged.removed_faces == 2,
        len(frozen.vertices)^ == 5 and len(frozen.faces)^ == 3,
        result.vertices == [[0,0,0],[1,0,0],[0,1,0],[2,2,0]],
        result.faces == [[0,1,2]], result.uvs == [[0,0],[1,0],[0,1]],
        len(result.vertices)^ == expected.vertices and len(result.edges)^ == expected.edges and len(result.faces)^ == expected.polygons,
        result.edges[0] == [0,3]]
}

pn main() {
    return check() ^ {^.message}
}
