import dom
import bpy: lambda.scene.blender
import scene: lambda.scene
import retained: lambda.scene.blender.preview

fn preview_snapshot(graph, prior = null) map^ {
    let camera = scene.camera({id:"preview-camera",position:[0,6,0],target:[0,0,0],up:[0,0,-1],
        type:'orthographic',view_height:5})
    let frame = bpy.scene_snapshot(graph,camera,prior)^
    let scene_value = <scene id:"preview", camera:camera.id, width:160, height:160, background:"#ffffff",
        'tone-mapping':'none', <light id:"preview-ambient", type:'ambient', intensity:0.8>; *content(frame.scene)^>;
    {*:frame,scene:scene_value}
}

pn setup() map^ {
    var authoring = bpy.new_session()^
    let bracket = bpy.primitive_cube_add(authoring)^
    bpy.data_rename(authoring,'object',bracket,"Bracket")^
    bpy.object_set_transform(authoring,bracket,[0,0,0],[0,0,0],[1.8,1,0.45])^
    let cutter = bpy.primitive_cube_add(authoring,1)^
    bpy.object_set_transform(authoring,cutter,[0,0,0],[0,0,0],[0.75,0.75,4])^
    bpy.object_set_visibility(authoring,cutter,true,true)^
    bpy.modifier_new(authoring,bracket,'boolean',{operand:cutter})^
    bpy.modifier_new(authoring,bracket,'bevel',{width:0.08,segments:2,loop_slide:false})^

    let left = bpy.primitive_cube_add(authoring,0.5,[-1.2,1.6,0])^
    let first = bpy.data_get(authoring,left,'object')^
    let geometry = bpy.data_get(authoring,first.mesh,'mesh')^.geometry
    let right = bpy.object_new(authoring,"Second mesh user",first.mesh)^
    bpy.collection_link(authoring,bpy.active_collection(authoring),right)^
    bpy.object_set_transform(authoring,right,[1.2,1.6,0])^
    let independent = bpy.primitive_cube_add(authoring,0.6,[0,-1.65,0])^
    return {authoring:authoring,bracket:bracket,cutter:cutter,mesh:first.mesh,geometry:geometry,
        users:[left,right],
        shared:[first.key,bpy.data_get(authoring,right,'object')^.key],independent:independent}
}

fn vertical_pick(graph,x,y) any^ => bpy.ray_cast(graph,[x,y,5],[0,0,-1])^.object

fn picks_match(graph,sample,action,cutter_moved,mesh_wide,deleted) bool^ {
    if (action == "move") vertical_pick(graph,0,0)^ == (if (cutter_moved) sample.bracket else null)
    else if (action == "widen") {
        let points = [-0.88,1.52]
        all([for (i,id in sample.users) vertical_pick(graph,points[i],1.6)^ == (if (mesh_wide) id else null)])
    }
    else if (action == "delete") vertical_pick(graph,0,-1.65)^ == (if (deleted == null) sample.independent else null)
    else true
}

fn live(root,id) => dom.get_element_by_id(root,id)

view <lab> state sample:null, graph:null, preview:null, frame:null, deleted:null,
    cutter_moved:false, prop_moved:false, mesh_wide:false {
    <div
       <button id:"start", "Build model">
       <button id:"move", "Move cutter">
       <button id:"prop", "Move prop">
       <button id:"widen", "Edit shared mesh">
       <button id:"delete", "Delete or restore prop">
       <button id:"noop", "Refresh">
       <button id:"bad", "Try invalid edit">
       preview
    >
}
on click(evt) {
    let action = dom.get_attribute(evt.target,"id")
    if (action == "start") {
        let incoming = setup()^
        graph = bpy.depsgraph(incoming.authoring)^
        sample = incoming
        cutter_moved = false
        prop_moved = false
        mesh_wide = false
        deleted = null
        frame = preview_snapshot(graph)^
        preview = frame.scene
    } else if (sample != null) {
        let parent = dom.closest(evt.target,"div")
        let root = dom.query_selector(parent,"#preview")
        if (action == "bad") {
            let children = content(frame.scene)^
            let duplicated = [*children,children[1]]
            let malformed = scene.scene(duplicated,{id:frame.scene.id,background:"#000000"})
            let result = retained.update(root,frame.scene,malformed)
            let intact = result is error and dom.get_attribute(root,"background") == "#ffffff" and
                all([for (id in sample.shared) live(root,id) != null])
            dom.set_attribute(evt.target,"data-check",if (intact) "true" else "false")
        }
        if (action != "bad") {
            var working = graph.authored
            let previous_shared = [for (id in sample.shared) live(root,id)]
            let old_prop = if (deleted == null) bpy.data_get(working,sample.independent,'object')^ else null
            let old_node = if (old_prop == null) null else live(root,old_prop.key)
            if (action == "move") {
                cutter_moved = not cutter_moved
                bpy.object_set_transform(working,sample.cutter,[if (cutter_moved) 1.2 else 0,0,0])^
            } else if (action == "prop") {
                prop_moved = not prop_moved
                bpy.object_set_transform(working,sample.independent,[if (prop_moved) 1.0 else 0,-1.65,0])^
            } else if (action == "widen") {
                mesh_wide = not mesh_wide
                let original = sample.geometry
                let vertices = if (not mesh_wide) original.vertices else [for (p in original.vertices) [p[0]*2,p[1],p[2]]]
                bpy.mesh_from_pydata(working,sample.mesh,vertices,[],original.faces)^
            } else if (action == "delete") {
                if (deleted == null) {
                    deleted = working
                    bpy.object_remove(working,sample.independent)^
                } else {
                    working = deleted
                    deleted = null
                }
            }
            let next = bpy.depsgraph(working,graph)^
            let updated = preview_snapshot(next,frame)^
            retained.update(root,frame.scene,updated.scene)^
            let shared_retained = all([for (i,id in sample.shared) dom.same_node(live(root,id),previous_shared[i])])
            let prop_retained = if (old_prop == null or action == "delete") true else dom.same_node(live(root,old_prop.key),old_node)
            let expected = if (action == "move" or action == "widen" or action == "delete") 2 else 3
            let picking = picks_match(next,sample,action,cutter_moved,mesh_wide,deleted)^
            dom.set_attribute(evt.target,"data-check",
                if (shared_retained and prop_retained and picking and updated.reused_geometry == expected) "true" else "false")
            graph = next
            frame = updated
        }
    }
}
<html <head <style "html,body{margin:0}">> <body apply(<lab>)>>
