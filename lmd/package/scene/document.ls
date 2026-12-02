// D9.3.4/D9.5.6v2: a shipped document supplies the viewer controls and retains a native Scene3D viewport.
import dom
import paths: lambda.io.path
import asset_io: .glb
import vrm_io: .vrm
import vrm0_io: .vrm.v0
import vrm0_motion: .vrm.v0_animation
import vrma_io: .vrm.animation
import t: .transform
import camera: .camera
import scene_dom: .dom
import environment: .environment
import runtime: .runtime
import viewer: .viewer

let DRAWABLES = ['mesh', 'points', 'line', 'line-segments']
let BACKGROUNDS = [["#f0f3f7", "Mist"], ["#ffffff", "White"], ["#d5dce6", "Slate"], ["#293545", "Charcoal"]]
let LIGHT_COLORS = [["#ffffff", "White"], ["#ffe1be", "Warm"], ["#d4e6ff", "Cool"]]
let HOME_BACKGROUND = BACKGROUNDS[0][0]

pub fn node_matrix(n) array^ => if (n.matrix is array) n.matrix
    else if (n.quaternion is array) t.compose(n.position or [0.0, 0.0, 0.0], n.quaternion, n.scale or [1.0, 1.0, 1.0])
    else t.matrix(n.position or [0.0, 0.0, 0.0], n.rotation or [0.0, 0.0, 0.0], n.scale or [1.0, 1.0, 1.0])

fn children(n) array => content(n) ^ { [] }
fn position_bounds(geometry) any^ {
    let positions = geometry.positions
    let vertex_count = if (positions is array) (len(positions)^ div 3) else 0;
    if (vertex_count == 0) null else {
        let axes = [for (axis in 0 to 2) [for (i in 0 to (vertex_count - 1)) positions[3*i + axis]]];
        {lo: [for (values in axes) min(values)^], hi: [for (values in axes) max(values)^]}
    }
}

// Cache local bounds once per shared geometry. Inline drawables retain their parent transform.
fn geometry_index(n) any^ => if (name(n) == 'geometry' and n.id != null)
    [(n.id, position_bounds(n)^)]
    else [for (child in children(n)) *geometry_index(child)^]

fn walk(n, parent, defs) any^ {
    let kind = name(n);
    if (contains(['resources', 'skeleton', 'animation-clip'], kind) or n.visible == false) []
    else if (kind == 'geometry') {
        let box = position_bounds(n)^;
        if (box == null) [] else [t.bounds(parent, box.lo, box.hi)^]
    } else {
        let matrix = if (n.matrix != null or n.position != null or n.rotation != null or n.quaternion != null or n.scale != null)
            t.multiply(parent, node_matrix(n)^)^ else parent
        let box = if (contains(DRAWABLES, kind) and n.geometry != null) defs[n.geometry] else null;
        if (box != null) [t.bounds(matrix, box.lo, box.hi)^]
        else [for (child in children(n)) *walk(child, matrix, defs)^]
    }
}

pub fn bounds(asset) any^ {
    let identity = node_matrix({})^
    let boxes = walk(asset, identity, map(geometry_index(asset)^))^;
    if (len(boxes) == 0) {min: [-1.0, -1.0, -1.0], max: [1.0, 1.0, 1.0]}
    else {min: [for (a in 0 to 2) min([for (b in boxes) b.lo[a]])^],
          max: [for (a in 0 to 2) max([for (b in boxes) b.hi[a]])^]}
}

fn has_kind(n, kind) bool^ => name(n) == kind or any([for (child in children(n)) has_kind(child, kind)^])

fn ground_grid(box, center, radius) element {
    let span = radius * 1.5
    let floor_y = box.min[1] - radius * 0.003
    let positions = [for (i in -10 to 10, let p = span*i/10.0)
        *[-span, 0.0, p, span, 0.0, p, p, 0.0, -span, p, 0.0, span]];
    <group id:"model-grid",visible:false,position:[center[0], floor_y, center[2]],
        <'line-segments' width:1.0, 'size-mode':'screen',
            <geometry type:'buffer',positions:positions>
            <material type:'basic',color:"#aab7c9">>>
}

fn toggle(id, caption, pressed = false) element =>
    <button type:"button",id:id,'data-model-action':id,'aria-pressed':string(pressed),caption>
fn select_row(id, caption, choices, initial) element =>
    <div class:"model-field",<label 'for':id,caption>
        <select id:id,'data-model-select':id,
            for (choice in choices) <option value:choice[0],*:(if (choice[0] == initial) {selected:""} else {}),choice[1]>>>
fn slider(id, caption, value, low, high, step) element =>
    <div class:"model-slider",
        <div class:"model-field",<label 'for':id,caption> <output id:(id ++ "-value"),'for':id,string(value)>>
        <input id:id,type:"range",'data-model-range':id,min:low,max:high,step:step,value:value>>
fn section(caption, rows) element =>
    <details open:"open",<summary caption> <div class:"model-fields",*rows>>

fn expression_controls(names, supported) element => section("Expressions",
    if (not supported) [<p id:"model-expression-status",role:"status","Expressions use unsupported bindings.">]
    else [<p id:"model-expression-status",role:"status">,
        *[for (i, label in names) <div class:"model-slider",
            <div class:"model-field",<label 'for':("model-expression-" ++ string(i)),label>
                <output id:("model-expression-value-" ++ string(i)),"0">>
            <input id:("model-expression-" ++ string(i)),type:"range",'data-vrm-expression':label,
                'data-expression-value':("model-expression-value-" ++ string(i)),min:0,max:1,step:0.01,value:0>>]])

fn vrm_edit_controls(value) array => [
    <label 'for':"model-vrm-edit-name", "Avatar name">,
    <input id:"model-vrm-edit-name",type:"text",value:value>,
    <button type:"button",id:"model-vrm-apply",'data-model-action':"model-vrm-apply","Apply name">,
    <button type:"button",id:"model-vrm-undo",'data-model-action':"model-vrm-undo","Undo">,
    <button type:"button",id:"model-vrm-redo",'data-model-action':"model-vrm-redo","Redo">,
    <label 'for':"model-vrm-save-path", "Save path">,
    <input id:"model-vrm-save-path",type:"text",placeholder:"path/to/avatar.vrm">,
    <label <input id:"model-vrm-embed",type:"checkbox"> "Embed local core resources">,
    <button type:"button",id:"model-vrm-save",'data-model-action':"model-vrm-save","Save VRM">,
    <p id:"model-vrm-save-status",role:"status">]

fn first_person_controls() array => [
    <button type:"button",id:"model-vrm-first-view",'data-model-action':"model-vrm-first-view","First-person visibility">,
    <button type:"button",id:"model-vrm-third-view",'data-model-action':"model-vrm-third-view","Third-person visibility">,
    <p id:"model-vrm-view-status",role:"status">]

fn vrm_information(metadata) element => section("Avatar", [
    <div class:"model-field", <span "Name"> <span id:"model-avatar-name",metadata.name>>,
    <div class:"model-field", <span "Authors"> <span id:"model-avatar-authors",join(metadata.authors, ", ")>>,
    <a href:metadata.licenseUrl, "View avatar license">,
    *vrm_edit_controls(metadata.name),
    <label 'for':"model-vrm-first-node", "First-person mesh node index">,
    <input id:"model-vrm-first-node",type:"number",min:0>,
    <label 'for':"model-vrm-first-type", "Visibility (auto, both, firstPersonOnly, thirdPersonOnly)">,
    <input id:"model-vrm-first-type",type:"text",value:"auto">,
    <button type:"button",id:"model-vrm-first-apply",'data-model-action':"model-vrm-first-apply","Apply visibility">,
    *first_person_controls(),
    <p id:"model-vrm-warning", "Preview: MToon shading is partial. VRMA playback applies supported constraints and springs.">
])

fn vrma_controls() element => section("VRM Animation", [
    <label 'for':"model-vrma-path", "VRMA file path">,
    <input id:"model-vrma-path",type:"text",placeholder:"path/to/motion.vrma">,
    <div class:"model-toggles",
        <button type:"button",id:"model-vrma-load",'data-model-action':"model-vrma-load","Load">
        <button type:"button",id:"model-vrma-play",'data-model-action':"model-vrma-play","Play">
        <button type:"button",id:"model-vrma-reset",'data-model-action':"model-vrma-reset","Reset">>,
    <div class:"model-slider",<div class:"model-field",<label 'for':"model-vrma-seek","Time">
        <output id:"model-vrma-time","0">>
        <input id:"model-vrma-seek",type:"range",'data-vrma-seek':"true",min:0,max:1,step:0.01,value:0>>,
    <p id:"model-vrma-status",role:"status">])

fn vrm0_information(metadata) element => section("Avatar", [
    <div class:"model-field",<span "Title"> <span id:"model-vrm0-title",<span id:"model-avatar-name",metadata.title or "">>>,
    <div class:"model-field",<span "Author"> <span id:"model-vrm0-author",metadata.author or "">>,
    <div class:"model-field",<span "License"> <span id:"model-vrm0-license",metadata.licenseName or "">>,
    *vrm_edit_controls(metadata.title or ""),
    <label 'for':"model-vrm-first-node", "First-person mesh index">,
    <input id:"model-vrm-first-node",type:"number",min:0>,
    <label 'for':"model-vrm-first-type", "Visibility (Auto, Both, FirstPersonOnly, ThirdPersonOnly)">,
    <input id:"model-vrm-first-type",type:"text",value:"Auto">,
    <button type:"button",id:"model-vrm-first-apply",'data-model-action':"model-vrm-first-apply","Apply visibility">,
    *first_person_controls(),
    <p "VRM 0.x preview: forward direction, supported expressions, some MToon shading and VRMA spring playback are adapted; other legacy features remain incomplete.">])

fn inspector(clips, points, lights, skeleton, expression_names, expression_supported, metadata, legacy) element =>
    <aside id:"model-inspector",'aria-label':"Model settings",
        *(if (metadata == null) [] else [vrm_information(metadata),vrma_controls()]);
        *(if (legacy == null) [] else [vrm0_information(legacy),vrma_controls()]);
        section("Display", [
            <div class:"model-toggles",
                toggle("model-turn", "Auto-rotate"); toggle("model-wireframe", "Wireframe");
                toggle("model-show-grid", "Grid"); (if (skeleton) toggle("model-skeleton", "Skeleton"));
                toggle("model-screen-pan", "Screen-space pan", true)>,
            select_row("model-background", "Background", BACKGROUNDS, HOME_BACKGROUND),
            *(if (points) [slider("model-point-size", "Point size", 1, 1, 16, 1)] else [])
        ]);
        section("Lighting", [
            select_row("model-environment", "Environment", [["model-studio","Studio"],["model-daylight","Daylight"],["off","Off"]], "model-studio"),
            select_row("model-tone", "Tone mapping", [["none","Linear"],["neutral","Neutral"],["aces","ACES"]], "neutral"),
            slider("model-exposure", "Exposure (EV)", 0, -4, 4, 0.1),
            *(if (lights) [toggle("model-punctual", "Model lights", true)] else []),
            slider("model-ambient-level", "Ambient intensity", 0.3, 0, 3, 0.1),
            select_row("model-ambient-color", "Ambient color", LIGHT_COLORS, "#ffffff"),
            slider("model-key-level", "Direct intensity", 1.5, 0, 5, 0.1),
            select_row("model-key-color", "Direct color", LIGHT_COLORS, "#ffffff")
        ]);
        *(if (expression_names == null) [] else [expression_controls(expression_names, expression_supported)]);
        *(if (len(clips) == 0) [] else [section("Animation", [
            slider("model-speed", "Playback speed", 1, 0.25, 2, 0.25),
            <div class:"model-toggles",
                <button type:"button",id:"model-play",'data-model-action':"model-play","Play">
                if (len(clips) > 1) <button type:"button",id:"model-play-all",'data-model-action':"model-play-all","Play all">>,
            <p id:"model-animation-status",role:"status">,
            <div class:"model-clips",role:"group",'aria-label':"Animation clips",
                for (i,clip in clips) <label class:"model-clip",
                    <input type:"checkbox",'data-model-clip':clip.id,*:(if (i == 0) {checked:""} else {})>
                    <span clip.label or ("Animation " ++ string(i + 1))>>>])])>

pn clip_selection(owner) {
    return [for (box in dom.query_selector_all(owner, "[data-model-clip]") where dom.get_state(box, "checked"))
        dom.get_attribute(box, "data-model-clip")]
}

pn set_playback(owner, selected, start, restart) {
    let scene = scene_dom.node(owner, "model-scene")
    if (start) {
        let animation = runtime.animation_snapshot(scene)^
        // submit the selection as one batch so changes share a tick and playing clips retain their phase.
        let commands = [for (clip in animation.clips, let enabled = restart or contains(selected, clip.clip))
            {op: if (enabled) "play" else "stop", clip:clip.clip, identity:clip.identity, reset:restart}]
        runtime.animation_commands(scene, {session:animation.session,generation:animation.generation,
            service_generation:animation.service_generation,world_identity:animation.world_identity,revision:animation.revision,
            sequence:(int(animation.command_sequence)^ + 1),tick:animation.next_command_tick,commands:commands})^
        runtime.play(scene)^
    } else { runtime.pause(scene)^ }
    scene_dom.text(owner, "model-play", if (start) "Pause" else "Play")
    scene_dom.text(owner, "model-animation-status", "")
}

pn playback(owner, selected, start, restart = false) bool^ {
    let result = set_playback(owner, selected, start, restart)
    if (result is error) {
        scene_dom.text(owner, "model-animation-status", "Playback unavailable")^
        return false
    }
    return true
}

// Apply a complete fixed sample or display its diagnostic without partially updating the scene.
pn motion_apply(owner, animation, avatar, seconds, states, rotations, steps) map^ {
    let legacy = avatar.document.json.extensions.VRM != null
    let options = {springs:true,'spring-states':states,'spring-rotations':rotations,'spring-steps':steps}
    let result = if (legacy) vrm0_motion.apply_frame(owner,animation,avatar,0,seconds,options)
        else vrma_io.apply_frame(owner,animation,avatar,0,seconds,options)
    if (result is error) {
        scene_dom.text(owner,"model-vrma-status",result.message)^
        return {ok:false}
    }
    scene_dom.text(owner,"model-vrma-status","")^
    scene_dom.text(owner,"model-vrma-time",string(round(seconds*100.0)/100.0))^
    dom.set_state(scene_dom.node(owner,"model-vrma-seek"),"value",string(seconds)^)
    return {ok:true,states:result^.states,rotations:result^.rotations}
}

view <model_viewer> state turning:false, frame:null, last_frame:null, playing:false,
    motion:null, motion_running:false, motion_frame:null, motion_last:null, motion_elapsed:0.0,
    motion_spring_states:null, motion_spring_rotations:null, motion_spring_accum:0.0,
    avatar_document:if (~.avatar == null) null else ~.avatar.document, avatar_dirty:false,
    avatar_history:if (~.avatar == null) [] else [~.avatar.document],
    avatar_history_index:0, avatar_saved_document:if (~.avatar == null) null else ~.avatar.document { ~.tree }
on click(evt) {
    let button = dom.closest(evt.target, "[data-model-action]")
    if (button == null) { return 'pass' }
    let owner = dom.closest(button, ".model-document")
    let action = dom.get_attribute(button, "data-model-action")
    let pressed = dom.get_attribute(button, "aria-pressed") != "true"
    let scene = scene_dom.node(owner, "model-scene")
    if (action == "model-vrm-first-view" or action == "model-vrm-third-view") {
        let mode = if (action == "model-vrm-first-view") "first" else "third"
        let current = {*:~.avatar,document:avatar_document}
        let result = if (~.version == "0.0") vrm0_io.apply_first_person_visibility(owner,current,mode)
            else vrm_io.apply_first_person_visibility(owner,current,mode)
        if (result is error) { scene_dom.text(owner,"model-vrm-view-status",result.message)^; return 'handled' }
        scene_dom.text(owner,"model-vrm-view-status",if (mode == "first") "First-person visibility" else "Third-person visibility")^
        return 'handled'
    }
    if (action == "model-vrm-apply" or action == "model-vrm-first-apply") {
        let value = dom.get_state(scene_dom.node(owner,"model-vrm-edit-name"),"value")
        let node_text = if (action == "model-vrm-first-apply") dom.get_state(scene_dom.node(owner,"model-vrm-first-node"),"value") else null
        let node_index = if (action == "model-vrm-first-apply") int(node_text) else null
        if (node_index is error) { scene_dom.text(owner,"model-vrm-save-status","Enter a valid mesh index.")^; return 'handled' }
        let visibility = if (action == "model-vrm-first-apply") dom.get_state(scene_dom.node(owner,"model-vrm-first-type"),"value") else null
        let edited = if (action == "model-vrm-first-apply" and ~.version == "0.0")
                vrm0_io.edit_first_person_annotations(avatar_document,[{mesh:node_index^,firstPersonFlag:visibility}])
            else if (action == "model-vrm-first-apply") vrm_io.edit_first_person_annotations(avatar_document,[{node:node_index^,type:visibility}])
            else if (~.version == "0.0") vrm0_io.edit_metadata(avatar_document,{title:value})
            else vrm_io.edit_metadata(avatar_document,{name:value})
        if (edited is error) { scene_dom.text(owner,"model-vrm-save-status",edited.message)^; return 'handled' }
        if (edited^ == avatar_document) { return 'handled' }
        // Store retained documents so undo includes every edited field and save has an exact boundary.
        avatar_history = [*slice(avatar_history,0,avatar_history_index+1)^,edited^]
        avatar_history_index = avatar_history_index+1
        avatar_document = edited^; avatar_dirty = avatar_document != avatar_saved_document
        if (action == "model-vrm-apply") scene_dom.text(owner,"model-avatar-name",value)^
        scene_dom.text(owner,"model-vrm-save-status",if (avatar_dirty) "Unsaved changes" else "No unsaved changes")^
        return 'handled'
    }
    if (action == "model-vrm-undo" or action == "model-vrm-redo") {
        let next = avatar_history_index + (if (action == "model-vrm-undo") -1 else 1)
        if (next < 0 or next >= len(avatar_history)^) { return 'handled' }
        avatar_document = avatar_history[next]
        let value = if (~.version == "0.0") (avatar_document.json.extensions.VRM.meta.title or "")
            else avatar_document.json.extensions.VRMC_vrm.meta.name
        avatar_history_index = next; avatar_dirty = avatar_document != avatar_saved_document
        dom.set_state(scene_dom.node(owner,"model-vrm-edit-name")^,"value",value)
        scene_dom.text(owner,"model-avatar-name",value)^
        scene_dom.text(owner,"model-vrm-save-status",if (avatar_dirty) "Unsaved changes" else "No unsaved changes")^
        return 'handled'
    }
    if (action == "model-vrm-save") {
        let path = dom.get_state(scene_dom.node(owner,"model-vrm-save-path"),"value")
        if (path == null or path == "") { scene_dom.text(owner,"model-vrm-save-status","Enter a save path.")^; return 'handled' }
        let embed = dom.get_state(scene_dom.node(owner,"model-vrm-embed"),"checked") == true
        let json = avatar_document.json
        let buffers = if (json.buffers is array) json.buffers else []
        let images = if (json.images is array) json.images else []
        let external = [for (resource in [*buffers,*images] where resource.uri != null and
            (not (resource.uri is string) or not starts_with(resource.uri,"data:")^)) resource]
        if (not embed and len(external) > 0) {
            scene_dom.text(owner,"model-vrm-save-status","Enable core resource embedding before saving this avatar.")^
            return 'handled'
        }
        let bytes = if (~.version == "0.0") vrm0_io.write_document(avatar_document,{'embed-core':embed,'source-uri':~.source})
            else vrm_io.write_document(avatar_document,{'embed-core':embed,'source-uri':~.source})
        if (bytes is error) { scene_dom.text(owner,"model-vrm-save-status",bytes.message)^; return 'handled' }
        let written = output(bytes^,path,{atomic:true})
        if (written is error) { scene_dom.text(owner,"model-vrm-save-status",written.message)^; return 'handled' }
        avatar_dirty = false; avatar_saved_document = avatar_document
        scene_dom.text(owner,"model-vrm-save-status","Saved")^
        return 'handled'
    }
    if (action == "model-vrma-load") {
        let path = dom.get_state(scene_dom.node(owner,"model-vrma-path"),"value")
        let outcome = vrma_io.load(path,{id:"motion"})
        if (outcome is error) { scene_dom.text(owner,"model-vrma-status",outcome.message)^; return 'handled' }
        let candidate: map = outcome^
        if (len(candidate.clips)^ == 0 or (candidate.clips[0].clip == null)^) {
            scene_dom.text(owner,"model-vrma-status","The file has no playable animation.")^
            return 'handled'
        }
        if (playing) { playback(owner,[],false)^; playing = false }
        let applied = motion_apply(owner,candidate,~.avatar,0,null,null,0)^
        if (not applied.ok) { return 'handled' }
        if (motion_frame != null) dom.cancel_frame(owner,motion_frame)
        motion = candidate; motion_running = false; motion_frame = null; motion_last = null; motion_elapsed = 0.0
        motion_spring_states = applied.states; motion_spring_rotations = applied.rotations; motion_spring_accum = 0.0
        scene_dom.attr(scene_dom.node(owner,"model-vrma-seek"),"max",candidate.clips[0].clip.duration)^
        scene_dom.text(owner,"model-vrma-play","Play")^
        return 'handled'
    }
    if (action == "model-vrma-play" or action == "model-vrma-reset") {
        if (motion == null) { scene_dom.text(owner,"model-vrma-status","Load a VRMA file first.")^; return 'handled' }
        if (playing) { playback(owner,[],false)^; playing = false }
        if (action == "model-vrma-reset" or motion_running) {
            if (motion_frame != null) dom.cancel_frame(owner,motion_frame)
            motion_running = false; motion_frame = null; motion_last = null
            if (action == "model-vrma-reset") {
                let applied = motion_apply(owner,motion,~.avatar,0,null,null,0)^
                if (applied.ok) {
                    motion_elapsed = 0.0; motion_spring_states = applied.states
                    motion_spring_rotations = applied.rotations; motion_spring_accum = 0.0
                }
            }
            scene_dom.text(owner,"model-vrma-play","Play")^
        } else {
            motion_running = true; motion_last = null
            motion_frame = dom.request_frame(owner,"model_vrma_frame")
            scene_dom.text(owner,"model-vrma-play","Pause")^
        }
        return 'handled'
    }
    if (action == "model-play" or action == "model-play-all") {
        if (motion_running) {
            dom.cancel_frame(owner,motion_frame); motion_running = false; motion_frame = null; motion_last = null
            scene_dom.text(owner,"model-vrma-play","Play")^
        }
        let restart = action == "model-play-all"
        let selected = if (playing or restart) [] else clip_selection(owner)
        if (not playing and not restart and len(selected)^ == 0) {
            scene_dom.text(owner, "model-animation-status", "Select an animation to play.")^
            return 'handled'
        }
        let start = restart or not playing
        if (playback(owner, selected, start, restart)^) {
            playing = start
            if (restart) {
                for (box in dom.query_selector_all(owner, "[data-model-clip]")) dom.set_state(box, "checked", true)
            }
        }
        return 'handled'
    }
    if (action == "model-turn") {
        turning = pressed
        if (turning) { frame = dom.request_frame(owner, "model_orbit") }
        else { dom.cancel_frame(owner, frame); frame = null; last_frame = null }
    } else if (action == "model-wireframe") { scene_dom.attr(scene, "wireframe", pressed)^ }
    else if (action == "model-skeleton") { scene_dom.attr(scene, "show-skeleton", pressed)^ }
    else if (action == "model-screen-pan") { viewer.set_screen_pan(owner, "model-camera", pressed)^ }
    else if (action == "model-show-grid") { scene_dom.attr(scene_dom.node(scene, "model-grid"), "visible", pressed)^ }
    else if (action == "model-punctual") {
        for (light in dom.query_selector_all(scene, "#model light")) scene_dom.attr(light, "visible", pressed)^
    }
    scene_dom.attr(button, "aria-pressed", string(pressed))^
    'handled'
}

on model_orbit(evt) {
    if (evt.event_phase != 2 or not turning) { return 'pass' }
    let now = evt.time_stamp
    if (last_frame != null) {
        viewer.rotate_camera(evt.target, "model-camera", max(0.0, min(50.0, now-last_frame))*0.00045)^
    }
    last_frame = now
    frame = dom.request_frame(evt.target, "model_orbit")
    'handled'
}

// The sample clock belongs to the viewer; seeking resets the frame anchor.
on model_vrma_frame(evt) {
    if (evt.event_phase != 2 or not motion_running or motion == null) { return 'pass' }
    let owner = evt.target
    let now = evt.time_stamp
    if (motion_last != null) {
        let duration = motion.clips[0].clip.duration
        let delta = max(0.0,now-motion_last)/1000.0
        let next = motion_elapsed + delta
        let seconds = if (duration > 0) next - floor(next/duration)*duration else 0
        // Bound catch-up after a stall and reset spring history when the clip loops.
        let looped = duration > 0 and next >= duration
        let accumulated = if (looped) 0.0 else motion_spring_accum + min(delta,0.05)
        let steps = min(3,int(floor(accumulated*60.0)))
        let applied = motion_apply(owner,motion,~.avatar,seconds,
            if (looped) null else motion_spring_states,if (looped) null else motion_spring_rotations,steps)^
        if (not applied.ok) {
            motion_running = false; motion_frame = null; motion_last = null
            scene_dom.text(owner,"model-vrma-play","Play")^
            return 'handled'
        }
        motion_elapsed = seconds; motion_spring_states = applied.states; motion_spring_rotations = applied.rotations
        motion_spring_accum = accumulated - steps/60.0
    }
    motion_last = now
    motion_frame = dom.request_frame(owner,"model_vrma_frame")
    'handled'
}

on change(evt) {
    let owner = dom.closest(evt.target, ".model-document")
    if (dom.get_attribute(evt.target, "data-model-clip") != null) {
        if (playing) {
            playback(owner, clip_selection(owner), true)^
            return 'handled'
        }
        scene_dom.text(owner, "model-animation-status", "")^
        return 'handled'
    }
    let field = dom.get_attribute(evt.target, "data-model-select")
    if (field == null) { return 'pass' }
    let scene = scene_dom.node(owner, "model-scene")
    let value = dom.get_state(evt.target, "value")
    if (field == "model-environment" and value == "off") {
        dom.remove_attribute(scene, "environment")
        return 'handled'
    }
    let setting = {
        'model-background': ["model-scene", "background"], 'model-tone': ["model-scene", "tone-mapping"],
        'model-environment': ["model-scene", "environment"],
        'model-ambient-color': ["model-ambient", "color"], 'model-key-color': ["model-key", "color"]
    }[field]
    scene_dom.attr(scene_dom.node(owner, setting[0]), setting[1], value)^
    'handled'
}

on input(evt) {
    if (dom.get_attribute(evt.target,"data-vrma-seek") != null) {
        let owner = dom.closest(evt.target,".model-document")
        if (motion == null) { return 'handled' }
        if (playing) { playback(owner,[],false)^; playing = false }
        let seconds = dom.range_value(evt.target)
        let applied = motion_apply(owner,motion,~.avatar,seconds,null,null,0)^
        if (applied.ok) {
            motion_elapsed = seconds; motion_last = null; motion_spring_states = applied.states
            motion_spring_rotations = applied.rotations; motion_spring_accum = 0.0
        }
        return 'handled'
    }
    let expression = dom.get_attribute(evt.target, "data-vrm-expression")
    if (expression != null) {
        let owner = dom.closest(evt.target, ".model-document")
        let values = map([for (control in dom.query_selector_all(owner, "[data-vrm-expression]"))
            (dom.get_attribute(control, "data-vrm-expression"), dom.range_value(control))])
        let applied = if (~.version == "0.0") vrm0_io.apply_expressions(owner,~.avatar,values)
            else vrm_io.apply_expressions(owner,~.avatar,values)
        if (applied is error) { scene_dom.text(owner, "model-expression-status", "Expression update unavailable")^ }
        else { scene_dom.text(owner, "model-expression-status", "")^ }
        scene_dom.text(owner, dom.get_attribute(evt.target, "data-expression-value"), string(dom.range_value(evt.target)))^
        return 'handled'
    }
    let field = dom.get_attribute(evt.target, "data-model-range")
    if (field == null) { return 'pass' }
    let owner = dom.closest(evt.target, ".model-document")
    let scene = scene_dom.node(owner, "model-scene")
    let value = dom.range_value(evt.target)
    if (field == "model-speed") {
        let result = runtime.time_scale(scene, value)
        if (result is error) { scene_dom.text(owner, "model-animation-status", "Playback speed unavailable")^ }
    } else if (field == "model-exposure") { scene_dom.attr(scene, "exposure", 2.0 ** value)^ }
    else if (field == "model-point-size") {
        for (point in dom.query_selector_all(scene, "#model points")) scene_dom.attr(point, "size", value)^
    } else {
        let id = if (field == "model-ambient-level") "model-ambient" else "model-key"
        scene_dom.attr(scene_dom.node(scene, id), "intensity", value)^
    }
    scene_dom.text(owner, field ++ "-value", string(round(value*100.0)/100.0))^
    'handled'
}

let CSS = "
  html,body { margin:0; height:100%; background:#fbfcfe; color:#212936; font:13px system-ui,sans-serif; }
  .model-document { display:flex; flex-direction:column; height:100vh; }
  .model-header { display:flex; align-items:center; flex:0 0 50px; padding:0 20px; gap:14px;
                  background:#fbfcfe; border-bottom:1px solid #e2e6ec; }
  .model-header h1 { font-size:16px; font-weight:650; min-width:0; margin:0;
                     overflow:hidden; text-overflow:ellipsis; white-space:nowrap; }
  .model-format { flex:none; color:#52657e; font:12px 'SF Mono',Menlo,monospace; }
  .model-workspace { flex:1; min-height:0; display:flex; }
  .model-stage { display:flex; flex-direction:column; flex:1; min-width:0; background:#f0f3f7; }
  .model-stage .three-dimensional { display:flex; flex-direction:column; flex:1; min-height:0; }
  #model-scene { display:block; flex:1; min-height:0; width:100%; touch-action:none; cursor:grab; }
  #model-scene:active { cursor:grabbing; }
  .camera-toolbar { display:flex; flex-wrap:wrap; justify-content:center; gap:4px; padding:8px 10px;
                    border-top:1px solid #dce2eb; background:#fbfcfe; }
  .model-document button { min-height:28px; padding:4px 9px; border:1px solid transparent; border-radius:5px;
                           background:transparent; color:#425570; font:600 12px system-ui,sans-serif; cursor:pointer; }
  .model-document button:hover { background:#e8edf5; color:#31425a; }
  .model-document button[aria-pressed='true'] { background:#dce9fd; color:#1c5da6; }
  .model-document :focus-visible { outline:2px solid #4082ca; outline-offset:-2px; }
  .orbit-help { margin:0; padding:1px 8px 9px; background:#fbfcfe; color:#52657e; font-size:11px; text-align:center; }
  #model-inspector { flex:0 0 276px; min-height:0; overflow:auto; border-left:1px solid #e2e6ec; background:#fff; }
  #model-inspector summary { padding:11px 14px; border-bottom:1px solid #e8edf3; background:#f7f9fc;
                             color:#263448; font-weight:650; cursor:pointer; }
  .model-fields { display:flex; flex-direction:column; gap:9px; padding:10px 14px 13px; }
  .model-field { display:flex; align-items:center; justify-content:space-between; gap:10px; min-height:26px; }
  .model-field label { color:#425570; }
  .model-field select { box-sizing:border-box; width:112px; min-height:27px; padding:3px 6px; border:1px solid #dce2eb;
                        border-radius:5px; background:#fbfcfe; color:#263448; font:12px system-ui,sans-serif; }
  .model-toggles { display:flex; flex-wrap:wrap; gap:4px; }
  .model-toggles button, .model-fields > button { border-color:#dce2eb; }
  .model-fields > button { align-self:flex-start; }
  .model-slider input { display:block; width:100%; margin:0; accent-color:#3878bf; }
  .model-slider output { color:#1c5da6; font:12px 'SF Mono',Menlo,monospace; }
  .model-clip { display:flex; align-items:center; gap:8px; min-height:28px; padding:2px 4px;
                border-bottom:1px solid #e8edf3; color:#263448; cursor:pointer; }
  .model-clip:hover { background:#edf4ff; }
  .model-clip input { flex:none; margin:0; accent-color:#3878bf; }
  .model-clip span { min-width:0; overflow-wrap:anywhere; }
  #model-animation-status { margin:0; color:#8c332c; }
  #model-animation-status:empty { display:none; }
  @media (max-width:620px) {
    .model-workspace { display:block; overflow:auto; }
    .model-stage { height:62vh; min-height:280px; }
    #model-inspector { border-left:0; border-top:1px solid #e2e6ec; overflow:visible; }
  }
"

fn render_asset(source, asset, format_label, avatar = null, legacy = null) element^ {
    let box = bounds(asset)^
    let center = [for (axis in 0 to 2) box.min[axis] + (box.max[axis]-box.min[axis])*0.5]
    let extent = camera.subtract(box.max, box.min)
    let radius = max(0.000001, 0.5 * sqrt(camera.dot(extent, extent)))
    let position = camera.add(center, camera.times(camera.unit([0.68, 0.42, 1.0]), radius*3.5))
    let lens = camera.prepare({position:position,target:center,near:radius*0.001,far:radius*160.0},800,600)^
    let clips = [for (root in children(asset)) for (child in children(root)^ where name(child)^ == 'animation-clip') child]
    let points = has_kind(asset, 'points')^
    let lights = has_kind(asset, 'light')^
    let skeleton = has_kind(asset, 'skeleton')^
    let filename = paths.basename(source)^
    let metadata = if (avatar == null or legacy != null) null else avatar.document.json.extensions.VRMC_vrm.meta
    let expressions = if (avatar == null) null else if (legacy != null)
        avatar.document.json.extensions.VRM.blendShapeMaster else avatar.document.json.extensions.VRMC_vrm.expressions
    let expression_check = if (expressions == null) null else if (legacy != null)
        vrm0_io.expression_updates(avatar,{}) else vrm_io.expression_updates(avatar, {})
    let expression_supported = not (expression_check is error)
    let expression_names = if (expressions == null) null else if (not expression_supported) [] else if (legacy != null)
        vrm0_io.expression_names(avatar.document)^ else [
        *[for (key, value in (expressions.preset or {})) string(key)],
        *[for (key, value in (expressions.custom or {})) string(key)]]
    let scene = <scene id:"model-scene",camera:"model-camera",width:800,height:600,tabindex:"0",'aria-label':"3D model",
        background:HOME_BACKGROUND,'tone-mapping':"neutral",environment:"model-studio",
        <camera id:"model-camera",type:'perspective',position:position,target:center,fov:lens.fov,near:lens.near,far:lens.far>
        <light id:"model-ambient",type:'ambient',color:"#ffffff",intensity:0.3>
        <light id:"model-key",type:'directional',color:"#ffffff",intensity:1.5,position:[4.0,8.0,6.0]>
        environment.room({id:"model-studio"})^
        environment.sky({id:"model-daylight"})^
        ground_grid(box,center,radius)
        asset>
    let stage = viewer.interactive(scene,lens,null,{modes:true,frame_radius:radius,min_distance:radius*0.08,max_distance:radius*40.0,
        reset:"Fit model",help:"Drag to orbit · Shift-drag to pan · Scroll to zoom · R to fit"})^
    let shell = <div class:"model-document",
        <header class:"model-header",<h1 title:filename,filename> <span class:"model-format",format_label>>
        <main class:"model-workspace",<div class:"model-stage",stage>; inspector(clips,points,lights,skeleton,expression_names,expression_supported,metadata,legacy)>>;
    <html <head <meta charset:"UTF-8"><title filename><style CSS>>
        <body apply(<model_viewer tree:shell, avatar:avatar, source:source,version:if (avatar == null) null else if (legacy == null) "1.0" else "0.0">)>>
}

pub fn render_document_file(source, options = null) element^ =>
    render_asset(source, asset_io.load(source, {id:"model"})^, "GLB")^

pub fn render_vrm_document_file(source, options = null) element^ {
    let bytes = input(source,'binary')^
    let document = asset_io.parse_document(bytes)^
    let extensions = document.json.extensions;
    if (extensions is map and extensions.VRM != null) {
        // VRM 0.x faces -Z; rotate the whole scene to the viewer's +Z convention.
        let avatar = vrm0_io.load(bytes,{id:"model",'source-uri':source,transform:{quaternion:[0,1,0,0]}})^
        let details = vrm0_io.describe(avatar.document)^;
        render_asset(source,avatar.scene,"VRM 0.x · glTF core preview",avatar,if (details.metadata == null) {} else details.metadata)^
    } else {
        let avatar = vrm_io.load(bytes,{id:"model",'source-uri':source})^;
        render_asset(source, avatar.scene, "VRM · glTF core preview", avatar)^
    }
}
