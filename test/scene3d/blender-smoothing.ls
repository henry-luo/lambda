import dom
import bpy: lambda.scene.blender
import scene: lambda.scene
import retained: lambda.scene.blender.preview

fn scene_of(graph) element^ {
    let eye = scene.camera({id:"eye",position:[2,3,-4],target:[0,0.45,-0.25],
        type:'orthographic',view_height:3.5})
    let composed = bpy.evaluated_scene(graph,eye)^;
    <scene id:"preview", camera:"eye", width:160, height:160, background:"#eeeeee",
        'tone-mapping':'none',
        <light id:"fill", type:'ambient', intensity:0.12>;
        <light id:"key", type:'point', position:[0,4,-1], intensity:16>;
        *content(composed)^>
}

pn build() map^ {
    var session = bpy.new_session()^
    let id = bpy.mesh_new(session,"Fold")^
    bpy.mesh_from_pydata(session,id,[[-1,0,0],[1,0,0],[-1,1,0],[-1,0,1.7]],[],[[0,1,2],[1,0,3]])^
    bpy.mesh_set_uvs(session,id,[[0,0],[1,0],[0,1],[1,0],[0,0],[0,1]])^
    let obj = bpy.object_new(session,"Fold",id)^
    bpy.collection_link(session,bpy.active_collection(session),obj)^
    return {graph:bpy.depsgraph(session)^,mesh:id}
}

view <lab> state graph:null, mesh:null, mounted:null, description:null, smooth:false {
    <div
       <button id:"start", "Build fold">
       <button id:"shade", "Toggle smoothing">
       mounted
    >
}
on click(evt) {
    let action = dom.get_attribute(evt.target,"id")
    if (action == "start") {
        let seed = build()^
        graph = seed.graph
        mesh = seed.mesh
        smooth = false
        description = scene_of(graph)^
        mounted = description
    } else if (action == "shade" and graph != null) {
        var work = graph.authored
        let value = not smooth
        bpy.mesh_set_face_smooth(work,mesh,[value,value])^
        let next = bpy.depsgraph(work,graph)^
        let updated = scene_of(next)^
        let parent = dom.closest(evt.target,"div")
        retained.update(dom.query_selector(parent,"#preview"),description,updated)^
        smooth = value
        graph = next
        description = updated
    }
}
<html <head <style "html,body{margin:0}">> <body apply(<lab>)>>
