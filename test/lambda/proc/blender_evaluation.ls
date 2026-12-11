import bpy: lambda.scene.blender
import glb: lambda.scene.glb

pn checks() array^ {
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Quad")^
    let positions = [[0,0,0],[2,0,0],[2,2,0],[0,2,0]]
    let uv = [[0,0],[1,0],[1,1],[0,1]]
    bpy.mesh_from_pydata(s,mesh,positions,[],[[0,1,2,3]])^
    bpy.mesh_set_uvs(s,mesh,uv)^
    let quad = bpy.object_new(s,"Original",mesh)^
    let modified = bpy.object_new(s,"Evaluated",mesh)^
    bpy.collection_link(s,bpy.active_collection(s),quad)^
    bpy.collection_link(s,bpy.active_collection(s),modified)^
    let wrong = bpy.modifier_new(s,modified,'triangulate',{quad_method:'invalid'})
    let main = bpy.modifier_new(s,modified,'triangulate')^
    let other = bpy.modifier_new(s,modified,'triangulate',{quad_method:'fixed_alternate'})^
    var graph = bpy.depsgraph(s)^
    let source_view = bpy.evaluated_get(graph,quad)^
    let first_view = bpy.evaluated_get(graph,modified)^
    let original = bpy.evaluated_geometry(graph,source_view)^
    let evaluated = bpy.evaluated_geometry(graph,first_view)^
    let oracle = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^
    let temporary = bpy.to_mesh(graph,first_view)^
    let authored_temp = bpy.to_mesh(graph,modified)^
    let authored_held = bpy.temporary_geometry(graph,authored_temp)^
    bpy.to_mesh_clear(graph,modified)^
    let authored_freed = bpy.temporary_geometry(graph,authored_temp)
    let held = bpy.temporary_geometry(graph,temporary)^
    let paired = oracle.temporary_mesh
    let temporary_matches = (authored_temp != temporary) == paired.separate and
        len(authored_held.faces)^ == paired.original_faces and authored_held == original and
        authored_freed is error and len(held.faces)^ == paired.evaluated_faces_after_clear
    bpy.to_mesh_clear(graph,first_view)^
    let freed = bpy.temporary_geometry(graph,temporary)
    let orig = bpy.data_get(s,mesh,'mesh')^.geometry
    bpy.modifier_move(s,modified,other,0)^
    let next = bpy.depsgraph(s,graph)^
    let alternate = bpy.evaluated_geometry(next,bpy.evaluated_get(next,modified)^)^
    let expired = bpy.evaluated_geometry(next,first_view)
    bpy.modifier_set(s,modified,other,null,false)^
    let disabled_graph = bpy.depsgraph(s,next)^
    let restored = bpy.evaluated_geometry(disabled_graph,bpy.evaluated_get(disabled_graph,modified)^)^
    let document = glb.parse_document(bpy.encode_glb(s)^)^.json
    bpy.modifier_remove(s,modified,main)^
    let empty_stack = bpy.depsgraph(s,disabled_graph)^
    let back_to_quad = bpy.evaluated_geometry(empty_stack,bpy.evaluated_get(empty_stack,modified)^)^
    let first_snapshot = bpy.scene_snapshot(empty_stack)^
    let unchanged = bpy.scene_snapshot(bpy.depsgraph(s,empty_stack)^,null,first_snapshot)^
    let matches_authored_scene = bpy.evaluated_scene(empty_stack)^ == bpy.to_scene(s)^
    let reference = oracle.authoring.object_copy
    bpy.modifier_set(s,modified,other,null,true)^
    let copied = bpy.data_copy(s,'object',modified)^
    let entry = bpy.object_modifiers(s,copied)^[0]
    let wrong_target = bpy.modifier_remove(s,copied,other)
    bpy.modifier_set(s,copied,entry.id,null,false)^
    let linked = content(bpy.to_scene(s)^)^
    let copy_data = bpy.data_get(s,copied,'object')^
    let source_modifier = bpy.object_modifiers(s,modified)^[0]
    let copy_matches = (copy_data.mesh == mesh) == reference.shared_mesh and
        (if (any([for (node in linked) node.id == copy_data.key])) 1 else 0) == reference.memberships and
        (entry.id != source_modifier.id) == reference.independent_modifier and
        (entry.settings == source_modifier.settings) == reference.preserved_settings and
        source_modifier.enabled == reference.source_enabled and wrong_target is error
    return [wrong is error, original == orig, original.faces == [[0,1,2,3]],
        evaluated.faces == [[0,1,2],[0,2,3]], len(evaluated.edges)^ == 5,
        evaluated.uvs == [[0,0],[1,0],[1,1],[0,0],[1,1],[0,1]], held == evaluated,
        freed is error, alternate.faces == [[0,1,3],[1,2,3]],
        expired is error, restored == evaluated, len(document.meshes)^ == 2, back_to_quad == original,
        matches_authored_scene, unchanged.scene == first_snapshot.scene and
        unchanged.reused_geometry == 1, copy_matches, temporary_matches]
}

pn main() {
    return checks() ^ {^.message}
}
