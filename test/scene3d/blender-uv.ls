import dom
import bpy: lambda.scene.blender
import scene: lambda.scene
import retained: lambda.scene.blender.preview

fn compose(graph) element^ {
    let camera = scene.camera({id:"eye",position:[0,4,0.8],target:[0,0,0],type:'orthographic',view_height:2.8})
    let composed = bpy.evaluated_scene(graph,camera)^;
    <scene id:"preview", camera:"eye", width:160, height:160, background:"#ffffff",
        'tone-mapping':'none',
        <light id:"fill", type:'ambient', intensity:1.5>;
        *content(composed)^>
}

let ORIGINAL = [[0,0],[1,0],[1,1],[0,1]]
let OFFSET = [[0.4,0],[1.4,0],[1.4,1],[0.4,1]]

pn seed() map^ {
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Panel")^
    bpy.mesh_from_pydata(s,mesh,[[-1,-1,0],[1,-1,0],[1,1,0],[-1,1,0]],[],[[0,1,2,3]])^
    bpy.mesh_set_uvs(s,mesh,ORIGINAL)^
    bpy.mesh_uv_layer_new(s,mesh,"Detail")^
    bpy.mesh_uv_layer_select(s,mesh,"Detail",true)^
    let mat = bpy.material_new(s,"Checker",[1,1,1,1])^
    let image = bpy.image_load(s,"Checker","test/scene3d/assets/pbr/checker.png")^
    bpy.material_set_image(s,mat,'base-color',image)^
    bpy.mesh_set_material(s,mesh,mat)^
    let obj = bpy.object_new(s,"Panel",mesh)^
    bpy.collection_link(s,bpy.active_collection(s),obj)^
    return {graph:bpy.depsgraph(s)^,mesh:mesh}
}

view <lab> state graph:null, mesh:null, mounted:null, description:null, moved:false, detail:true {
    <div
       <button id:"start", "Build panel">
       <button id:"shift", "Shift texture">
       <button id:"select-layer", "Switch rendering layer">
       mounted
    >
}
on click(evt) {
    let action = dom.get_attribute(evt.target,"id")
    if (action == "start") {
        let initial = seed()^
        graph = initial.graph
        mesh = initial.mesh
        moved = false
        detail = true
        description = compose(graph)^
        mounted = description
    } else if (graph != null and (action == "shift" or action == "select-layer")) {
        var work = graph.authored
        if (action == "shift") {
            bpy.mesh_uv_layer_set(work,mesh,"Detail",if (moved) ORIGINAL else OFFSET)^
        } else {
            bpy.mesh_uv_layer_select(work,mesh,if (detail) "UVMap" else "Detail",true)^
        }
        let next = bpy.depsgraph(work,graph)^
        let updated = compose(next)^
        let parent = dom.closest(evt.target,"div")
        retained.update(dom.query_selector(parent,"#preview"),description,updated)^
        if (action == "shift") { moved = not moved }
        else { detail = not detail }
        graph = next
        description = updated
    }
}
<html <head <style "html,body{margin:0}">> <body apply(<lab>)>>
