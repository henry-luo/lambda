import dom
import bpy: lambda.scene.blender
import retained: lambda.scene.blender.preview

fn compose(graph) element^ {
    let elements = bpy.evaluated_scene(graph)^;
    <scene id:"preview", camera:elements.camera, width:160, height:160, background:"#ffffff",
        'tone-mapping':'none',
        <light id:"fill", type:'ambient', intensity:1.5>;
        *content(elements)^>
}

pn seed() map^ {
    var s = bpy.new_session()^
    let root = bpy.active_collection(s)
    let mesh = bpy.mesh_new(s,"Panel")^
    bpy.mesh_from_pydata(s,mesh,[[0,-0.75,0],[1,-0.75,0],[1,0.75,0],[0,0.75,0]],[],[[0,1,2,3]])^
    let material = bpy.material_new(s,"Ink",[0.05,0.2,0.7,0.5])^
    bpy.material_set_surface(s,material,{alpha_mode:'opaque',use_backface_culling:true})^
    bpy.mesh_set_material(s,mesh,material)^
    let obj = bpy.object_new(s,"Panel",mesh)^
    bpy.collection_link(s,root,obj)^
    let mirror = bpy.modifier_new(s,obj,'mirror')^
    bpy.modifier_set(s,obj,mirror,null,false)^
    let eye = bpy.camera_new(s,"Lens",0.47108996,0.1,1000,{type:'orthographic',ortho_scale:4,aspect:1})^
    let camera = bpy.object_new(s,"Camera",eye)^
    bpy.collection_link(s,root,camera)^
    bpy.object_set_transform(s,camera,[0,0,5])^
    bpy.set_scene_camera(s,camera)^
    return {graph:bpy.depsgraph(s)^,eye:eye,material:material,obj:obj,mirror:mirror}
}

view <lab> state graph:null, handles:null, description:null, mounted:null, zoomed:false, masked:false, mirrored:false {
    <div
        <button id:"start", "Build panel">
        <button id:"zoom", "Change camera scale">
        <button id:"mask", "Change material coverage">
        <button id:"mirror", "Mirror panel">
        mounted
    >
}
on click(evt) {
    let action = dom.get_attribute(evt.target,"id")
    if (action == "start") {
        handles = seed()^
        graph = handles.graph
        zoomed = false
        masked = false
        mirrored = false
        description = compose(graph)^
        mounted = description
    } else if (graph != null and contains(["zoom","mask","mirror"],action)^) {
        var s = graph.authored
        if (action == "zoom") {
            bpy.camera_set(s,handles.eye,{ortho_scale:if (zoomed) 4 else 2.5})^
            zoomed = not zoomed
        } else if (action == "mask") {
            bpy.material_set_surface(s,handles.material,{alpha_mode:if (masked) 'opaque' else 'mask',alpha_cutoff:0.75})^
            masked = not masked
        } else {
            bpy.modifier_set(s,handles.obj,handles.mirror,null,not mirrored)^
            mirrored = not mirrored
        }
        let next = bpy.depsgraph(s,graph)^
        let updated = compose(next)^
        retained.update(dom.query_selector(dom.closest(evt.target,"div"),"#preview"),description,updated)^
        graph = next
        description = updated
    }
}
<html <head <style "html,body{margin:0}">> <body apply(<lab>)>>
