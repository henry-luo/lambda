// Midtown: an open-city driving sandbox on native Scene3D. Drive Lumen Bay's grid of towers,
// parks and harbour streets among lane-keeping traffic and pedestrians, jump the stunt ramps, scatter
// the cones, and run courier jobs against the clock; or leave town by the gateway roundabout for a
// loop road over a river truss bridge, through farmland and a ridge tunnel, along the cliffs and the
// beach, and back over the estuary bridge. The genre follows open-world driving games such
// as the OpenLiberty project's Godot vehicle prototype; the city, rules and art are original.
// Open with ./lambda.exe demo midtown
import dom
import runtime: lambda.scene.runtime
import scene_dom: lambda.scene.dom
import v: .vehicle
import ms: .mission
import cam: .camera
import sc: .scene
import hud: .hud
import minimap: .minimap
import present: .present
import sound: .sound
import metropolis: .metropolis
import reference_car: .reference_car
import world: .world

let PROFILE = sys.proc.self.env.MIDTOWN_PROFILE == "1"
// MIDTOWN_SPAWN=x,z,heading starts the car elsewhere, for replays of a particular corner of the city
fn spawn_at(text, fallback) => (let parts = [for (p in split(text or "", ",") ^ { [] }) float(p) ^ { null }],
    if (len(parts) == 3 and all([for (p in parts) p is number])) {x: parts[0], z: parts[1], heading: parts[2]} else fallback)
let TERRAIN = if (sys.proc.self.env.MIDTOWN_MAP == "metropolis") metropolis.load_terrain()^ else null
let DEFAULT_SPAWN = if (TERRAIN == null) present.START else TERRAIN.spawn
let REQUESTED_SPAWN = spawn_at(sys.proc.self.env.MIDTOWN_SPAWN, DEFAULT_SPAWN)
let SPAWN_Y = if (TERRAIN == null) null else metropolis.ground(TERRAIN, REQUESTED_SPAWN.x, REQUESTED_SPAWN.z)^
let SPAWN = if (TERRAIN == null) REQUESTED_SPAWN else if (SPAWN_Y == null) DEFAULT_SPAWN else {*: REQUESTED_SPAWN, y: SPAWN_Y}
let START = {*: present.initial(SPAWN, TERRAIN), sound: sound.initial(),
    garage: false, garage_was_paused: false, switching: false, vehicle: "coupe",
    lumen_geometry: if (TERRAIN == null) sc.lumen_geometry() else null}
fn owner_of(evt) => dom.get_element_by_id(dom.root_node(evt.target), "midtown")

// The selected detailed asset moves between scenes without duplicating its textures.
pn move_reference_car(owner, vehicle, garage) {
    let model = dom.get_element_by_id(owner, vehicle)
    let slot = dom.get_element_by_id(owner, if (garage) "garage-reference-slot" else "player-reference-slot")
    dom.append_child(slot, model)
}
pn paint_reference_car(owner, car, color) {
    if (car == null) { return }
    let model = dom.get_element_by_id(owner, car.id)
    for (material in dom.query_selector_all(model, "material")) {
        if (dom.get_attribute(material, "name") == car.paint) dom.set_attribute(material, "color", color)
    }
}

// one frame: step the city, hand the result to the host, and ask for the next frame
pn frame(owner, st, now) {
    let dt = present.frame_delta(now, st.last)
    let started = if (PROFILE) clock() else 0
    let scene = present.scene_clock(st, dt)
    let stepped = present.advance(st, dt, scene.t, scene.lag)
    let simulated = if (PROFILE) clock() else 0
    let synced = present.sync(stepped)
    let engine = if (synced.started and not synced.paused) sound.tick(synced.handles.scene, synced.sound, synced.car,
        if (synced.keys.up or synced.touch.up or synced.auto != null) 1.0 else 0.0) else synced.sound
    let next = {*: synced, sound: engine}
    if (PROFILE) {
        print("MIDTOWN_PROFILE frame_ms=" ++ string(if (st.last == null) 0.0 else now - st.last) ++ " step_ms=" ++ string((simulated - started) * 1000) ++
            " sync_ms=" ++ string((clock() - simulated) * 1000) ++ " debt_ms=" ++ string(scene.lag * 1000) ++
            " cap=" ++ string(stepped.speed_cap) ++ " speed_kmh=" ++ string(v.speed(stepped.car) * 3.6) ++
            " distance=" ++ string(stepped.car.odometer) ++ " damage=" ++ string(stepped.car.damage) ++ "\n")
    }
    let token = if (next.paused) 0 else dom.request_frame(owner, "drive_frame")
    return {*: next, last: if (next.paused) null else now, token: token}
}
pn begin(owner, st, auto) {
    let scene = dom.get_element_by_id(dom.root_node(owner), "city")
    dom.set_attribute(owner, "data-started", "true")
    dom.focus_set(scene, false)
    present.apply_edits(st, [{id: "cam", key: "fov", value: cam.FOV.chase}])
    let started = {*: st, started: true, camera: cam.cut_to(st.camera, st.car, "chase"), sound: sound.start(scene, st.sound)}
    dom.set_attribute(owner, "data-engine", if (started.sound.active) "playing" else "unavailable")
    return if (auto) toggle_auto(started) else started
}
fn toggle_auto(st) any^ => if (st.auto != null) {*: st, auto: null} else present.engage_auto(st)

pn vehicle_visibility(st, kind) {
    let selected = reference_car.find(kind)
    present.apply_edits(st, [{id: "player-body", key: "visible", value: kind == "coupe"},
        {id: "player-sedan", key: "visible", value: kind == "sedan"},
        *[for (name in ["coupe", "sedan"]) {id: "garage-" ++ name, key: "visible", value: kind == name}],
        *[for (id in sc.WHEEL_IDS, part in ["tyre", "hub"]) {id: id ++ "-" ++ part, key: "visible", value: selected == null}],
        *[for (side in ["l", "r"]) {id: "indicator-" ++ side ++ "-lamp", key: "visible", value: kind == "coupe"}]])^
}

pn prepare_map_switch(owner, st) {
    runtime.pause(st.handles.scene)^
    if (st.token > 0) dom.cancel_frame(owner, st.token)
    let audio = sound.stop(st.handles.scene, st.sound)^
    let button = dom.get_element_by_id(owner, "switch-map")
    dom.set_text_content(button, if (st.terrain == null) "Loading Metropolis…" else "Loading Lumen Bay…")
    dom.set_attribute(button, "disabled", "")
    return {*: st, sound: audio, switching: true, token: dom.request_frame(owner, "map_loading_frame")}
}

pn switch_map(owner, st) {
    let terrain = if (st.terrain == null) metropolis.load_terrain()^ else null
    let start = if (terrain == null) present.START else terrain.spawn
    let base = present.initial(start, terrain)
    let lumen = if (terrain == null) st.lumen_geometry or sc.lumen_geometry() else st.lumen_geometry
    let next = {*: base, started: true, paused: st.paused, look: st.look, lights: st.lights,
        camera: cam.cut_to(base.camera, base.car, st.camera.mode), sound: {*: sound.initial(), muted: st.sound.muted},
        garage: false, garage_was_paused: false, switching: true, vehicle: st.vehicle, lumen_geometry: lumen}
    let tree = sc.scene(next, {}, lumen)^
    let stage = dom.get_element_by_id(owner, "stage")
    let model = if ((reference_car.find(st.vehicle)^) == null) null else dom.get_element_by_id(owner, st.vehicle)
    // construct the replacement off-tree so a failed load leaves the current viewport intact.
    let scene = scene_dom.create_markup(stage, tree)^
    // keep the selected model alive while its old scene and GPU resources are retired.
    if (model != null) dom.remove_child(dom.parent_node(model), model)
    dom.remove_child(stage, st.handles.scene)
    dom.append_child(stage, scene)
    if (model != null) dom.append_child(dom.get_element_by_id(owner, "player-reference-slot"), model)
    // the HUD and its decoded minimap still belong to the same document.
    let bound = {*: next, handles: {*: st.handles, scene: scene}}
    vehicle_visibility(bound, st.vehicle)^
    let color = [for (p in hud.PAINTS where p.id == dom.get_attribute(owner, "data-paint")) p.color][0]
    scene_dom.attr(dom.get_element_by_id(owner, "m-paint-c0262d"), "color", color)^
    dom.set_attribute(owner, "data-map", if (terrain == null) "lumen-bay" else "metropolis")
    dom.set_text_content(dom.get_element_by_id(owner, "district"), if (terrain == null) world.district(base.car.x, base.car.z)^ else "Metropolis")
    dom.set_text_content(dom.get_element_by_id(owner, "street"), if (terrain == null) world.street(base.car.x, base.car.z)^ else "Free roam")
    // the first render can take longer than the physics debt limit, so start the new clock after it paints.
    runtime.pause(scene)^
    return {*: bound, token: dom.request_frame(owner, "map_ready_frame")}
}

// commands from buttons and keys
pn command(owner, st, act) {
    let h = st.handles
    if (act == "start") { return begin(owner, st, false) }
    if (act == "auto-start") { return begin(owner, st, st.terrain == null) }
    if (not st.started) { return st }
    if (act == "switch-map") { return prepare_map_switch(owner, st)^ }
    if (st.terrain != null and (act == "auto" or act == "courier" or act == "jump")) { return st }
    if (act == "garage") {
        if (not st.garage) {
            if (not st.paused) {
                runtime.pause(h.scene)^
                if (st.token > 0) dom.cancel_frame(owner, st.token)
            }
            dom.set_attribute(owner, "data-garage", "true")
            if ((reference_car.find(st.vehicle)^) != null) move_reference_car(owner, st.vehicle, true)^
            dom.set_attribute(owner, "data-engine", "paused")
            return {*: st, garage: true, garage_was_paused: st.paused, paused: true, token: 0,
                keys: present.NO_KEYS, touch: present.NO_KEYS, sound: sound.stop(h.scene, st.sound)}
        }
        if ((reference_car.find(st.vehicle)^) != null) move_reference_car(owner, st.vehicle, false)^
        dom.set_attribute(owner, "data-garage", "false")
        if (st.garage_was_paused) { return {*: st, garage: false} }
        runtime.play(h.scene)^
        let audio = sound.start(h.scene, st.sound) ^ { st.sound }
        dom.set_attribute(owner, "data-engine", if (audio.muted) "muted" else if (audio.active) "playing" else "unavailable")
        return {*: st, garage: false, paused: false, sound: audio, last: null, token: dom.request_frame(owner, "drive_frame")}
    }
    if (st.garage and (starts_with(act, "car-") ^ { false })) {
        let kind = slice(act, 4)
        let selected = reference_car.find(kind)
        if (selected == null and kind != "coupe" and kind != "sedan") { return st }
        if (kind != st.vehicle) {
            let slot = dom.get_element_by_id(owner, "garage-reference-slot")
            // build the replacement before removing the current car from the garage.
            let model = if (selected == null) null else scene_dom.create_markup(slot, reference_car.load(selected)^, 1024)^
            scene_dom.clear(slot)^
            if (model != null) {
                dom.append_child(slot, model)
                let colors = [for (p in hud.PAINTS where p.id == dom.get_attribute(owner, "data-paint")) p.color]
                paint_reference_car(owner, selected, colors[0])^
            }
        }
        vehicle_visibility(st, kind)^
        dom.set_attribute(owner, "data-vehicle", kind)
        for (name in ["coupe", "sedan", *[for (car in reference_car.CARS) car.id]]) dom.set_attribute(dom.get_element_by_id(dom.root_node(owner), "car-" ++ name),
            "aria-pressed", if (name == kind) "true" else "false")
        return {*: st, vehicle: kind}
    }
    if (st.garage and (starts_with(act, "paint-") ^ { false })) {
        let choices = [for (p in hud.PAINTS where act == "paint-" ++ p.id) p]
        if (len(choices) == 0) { return st }
        let selected = choices[0]
        present.apply_edits(st, [{id: "m-paint-c0262d", key: "color", value: selected.color},
            {id: "garage-m-paint", key: "color", value: selected.color}])^
        paint_reference_car(owner, reference_car.find(st.vehicle), selected.color)^
        dom.set_attribute(owner, "data-paint", selected.id)
        for (p in hud.PAINTS) dom.set_attribute(dom.get_element_by_id(dom.root_node(owner), "paint-" ++ p.id),
            "aria-pressed", if (p.id == selected.id) "true" else "false")
        return st
    }
    if (st.garage) { return st }
    if (act == "sound") {
        let muted = not st.sound.muted
        let next = (if (muted) sound.stop(h.scene, st.sound) else if (st.paused) st.sound else sound.start(h.scene, {*: st.sound, muted: false})) ^ { st.sound }
        dom.set_attribute(owner, "data-engine", if (muted) "muted" else if (st.paused) "paused" else if (next.active) "playing" else "unavailable")
        return {*: st, sound: {*: next, muted: muted}}
    }
    if (act == "map-recenter") { return present.recenter_minimap(st) }
    if (act == "look") {
        let look = sc.next_look(st.look)
        let lights = look != "day"
        present.apply_edits(st, sc.look_edits(look, lights))^
        return {*: st, look: look, lights: lights, toast: sc.LOOKS[look].label, toast_until: st.t + 1.5}
    }
    if (act == "lights") {
        present.apply_edits(st, sc.lights_edits(not st.lights))^
        return {*: st, lights: not st.lights, toast: if (st.lights) "Headlights off" else "Headlights on", toast_until: st.t + 1.5}
    }
    if (act == "camera") {
        let mode = cam.next_mode(st.camera.mode)
        present.apply_edits(st, [{id: "cam", key: "fov", value: cam.FOV[mode]}])
        return {*: st, camera: cam.cut_to(st.camera, st.car, mode), toast: cam.LABELS[mode] ++ " camera", toast_until: st.t + 1.2}
    }
    if (act == "courier") {
        let m = if (st.mission.phase == "idle") ms.begin(st.mission, st.car) else ms.stop(st.mission)
        return {*: st, mission: m, toast: m.message, toast_until: st.t + 3.0}
    }
    if (act == "auto") {
        let next = toggle_auto(st)
        return {*: next, toast: if (next.auto != null) "Auto drive: hands off" else "You have the wheel", toast_until: st.t + 2.0}
    }
    if (act == "reset") { return {*: present.reset_car(st), toast: "Back on the road", toast_until: st.t + 1.5} }
    if (act == "jump") { return present.jump(st) }
    if (act == "pause") {
        if (st.paused) {
            runtime.play(h.scene)^
            dom.set_attribute(owner, "data-paused", "false")
            let audio = sound.start(h.scene, st.sound) ^ { st.sound }
            dom.set_attribute(owner, "data-engine", if (audio.muted) "muted" else if (audio.active) "playing" else "unavailable")
            return {*: st, paused: false, last: null, token: dom.request_frame(owner, "drive_frame"), sound: audio}
        }
        runtime.pause(h.scene)^
        dom.set_attribute(owner, "data-paused", "true")
        if (st.token > 0) dom.cancel_frame(owner, st.token)
        dom.set_attribute(owner, "data-engine", "paused")
        return {*: st, paused: true, token: 0, keys: present.NO_KEYS, touch: present.NO_KEYS, sound: sound.stop(h.scene, st.sound)}
    }
    if (act == "help") {
        dom.set_attribute(owner, "data-help", if (st.help) "false" else "true")
        return {*: st, help: not st.help}
    }
    return st
}
pn pressed_states(owner, st) {
    for (b in hud.BUTTONS) {
        let node = dom.get_element_by_id(dom.root_node(owner), "btn-" ++ b.act)
        let on = if (b.act == "lights") st.lights else if (b.act == "auto") st.auto != null
            else if (b.act == "courier") st.mission.phase != "idle" else if (b.act == "pause") st.paused
            else if (b.act == "sound") not st.sound.muted
            else if (b.act == "garage") st.garage
            else if (b.act == "help") st.help else false
        if (node != null) dom.set_attribute(node, "aria-pressed", if (on) "true" else "false")
    }
}

view <drive_session> state st: START { ~.rendered }
on drive_activate(evt) {
    if ((evt.event_phase != 2 or st.handles != null)^) { return 'pass' }
    let owner = evt.target
    let handles = present.bind(owner)^
    let bound = {*: st, handles: handles}
    st = frame(owner, bound, evt.time_stamp)
    return 'handled'
}
on drive_frame(evt) {
    if ((evt.event_phase != 2 or evt.detail != st.token)^) { return 'pass' }
    st = frame(evt.target, {*: st, token: 0}, evt.time_stamp)
    return 'handled'
}
// allow the loading label to paint before the new city is built.
on map_loading_frame(evt) {
    if ((evt.event_phase != 2 or evt.detail != st.token)^) { return 'pass' }
    st = {*: st, token: dom.request_frame(evt.target, "map_switch_frame")}
    return 'handled'
}
on map_switch_frame(evt) {
    if ((evt.event_phase != 2 or evt.detail != st.token)^) { return 'pass' }
    st = switch_map(evt.target, {*: st, token: 0})^
    return 'handled'
}
on map_ready_frame(evt) {
    if ((evt.event_phase != 2 or evt.detail != st.token)^) { return 'pass' }
    let owner = evt.target
    let button = dom.get_element_by_id(owner, "switch-map")
    dom.set_text_content(button, if ((st.terrain == null)^) "Switch to Metropolis" else "Switch to Lumen Bay")
    dom.remove_attribute(button, "disabled")
    if ((st.paused)^) {
        st = {*: st, switching: false, token: 0}
    } else {
        runtime.play(st.handles.scene)^
        let audio = sound.start(st.handles.scene, st.sound) ^ { st.sound }
        dom.set_attribute(owner, "data-engine", if ((audio.muted)^) "muted" else if ((audio.active)^) "playing" else "unavailable")
        st = {*: st, switching: false, sound: audio, last: null, token: dom.request_frame(owner, "drive_frame")}
    }
    pressed_states(owner, st)^
    dom.focus_set((st.handles.scene)^, false)
    return 'handled'
}
on click(evt) {
    let button = dom.closest(evt.target, "[data-act]")
    if ((button == null or st.handles == null)^) { return 'pass' }
    if ((st.switching)^) { return 'handled' }
    let owner = owner_of(evt)
    st = command(owner, st, dom.get_attribute(button, "data-act"))
    pressed_states(owner, st)
    // keys keep driving the car after a button click
    if ((st.started)^) dom.focus_set((st.handles.scene)^, false)
    return 'handled'
}
on keydown(evt) {
    if ((st.handles == null or evt.metaKey or evt.ctrlKey or evt.altKey)^) { return 'pass' }
    if ((st.switching)^) { return 'prevent-default' }
    let owner = owner_of(evt)
    let key = evt.key
    if ((st.garage)^) {
        if ((key == "Escape" or lower(key) == "g")^) {
            st = command(owner, st, "garage")
            pressed_states(owner, st)^
        }
        return 'prevent-default'
    }
    let held = present.key_of(key)
    if ((held != null)^) {
        // a driving key takes the wheel back from Auto drive
        let manual = if (st.auto != null and held != "back" and held != "brake") {*: st, auto: null, toast: "You have the wheel", toast_until: st.t + 1.5} else st
        st = {*: manual, keys: present.set_key(manual.keys, held, true)}
        if ((manual.auto == null and st.started)^) pressed_states(owner, st)^
        return 'prevent-default'
    }
    let lower_key = lower(key)
    let act = if (key == "Enter" and not st.started) "start" else if (key == "Escape" or lower_key == "p") "pause"
        else if (lower_key == "n") "look" else if (lower_key == "l" or lower_key == "z") "lights" else if (lower_key == "v") "camera"
        else if (lower_key == "m") "courier" else if (lower_key == "o") "auto" else if (lower_key == "r") "reset"
        else if (lower_key == "h") "help" else if (lower_key == "j") "jump" else if (lower_key == "u") "sound"
        else if (lower_key == "g") "garage" else null
    if ((act == null or evt.repeat)^) { return if (act == null) 'pass' else 'prevent-default' }
    st = command(owner, st, act)
    pressed_states(owner, st)
    return 'prevent-default'
}
on keyup(evt) {
    let held = present.key_of(evt.key)
    if ((held == null)^) { return 'pass' }
    st = {*: st, keys: present.set_key(st.keys, held, false)}
    return 'prevent-default'
}
on wheel(evt) {
    let delta = evt.deltaY or 0
    if ((st.handles == null or not st.started or delta == 0 or dom.closest(evt.target, "#map-disc") == null)^) { return 'pass' }
    st = present.zoom_minimap(st, if (delta < 0) 1 else -1)^
    return 'prevent-default'
}
on pointerdown(evt) {
    if ((st.handles == null or evt.button != 0)^) { return 'pass' }
    let surface = dom.closest(evt.target, "#map-disc")
    if (surface != null) {
        if ((st.drag != null or dom.closest(evt.target, "#map-recenter") != null)^) { return 'pass' }
        let box = dom.bounding_box(surface)
        if ((box.width <= 0.0)^) { return 'pass' }
        dom.set_pointer_capture(surface, evt.pointerId)
        // the smaller HUD still drags by the pointer's on-screen distance.
        st = {*: st, drag: {map: true, pointer: evt.pointerId, x: evt.clientX, y: evt.clientY, scale: minimap.SIZE / box.width}}
        return 'prevent-default'
    }
    if ((st.drag != null and st.drag.map == true)^) { return 'pass' }
    let pedal = dom.closest(evt.target, "[data-hold]")
    if (pedal != null) {
        dom.set_pointer_capture(pedal, evt.pointerId)
        let held = dom.get_attribute(pedal, "data-hold")
        let manual = if (st.auto != null and held != "brake") {*: st, auto: null} else st
        st = {*: manual, touch: present.set_key(manual.touch, held, true), drag: {pedal: held}}
        return 'prevent-default'
    }
    if (dom.closest(evt.target, "scene") == null) { return 'pass' }
    dom.focus_set((st.handles.scene)^, false)
    dom.set_pointer_capture(st.handles.scene, evt.pointerId)
    st = {*: st, drag: {pedal: null, x: evt.clientX, y: evt.clientY}}
    return 'prevent-default'
}
on pointermove(evt) {
    if ((st.drag == null or st.drag.pedal != null)^) { return 'pass' }
    if ((st.drag.map == true)^) {
        if ((evt.pointerId != st.drag.pointer)^) { return 'pass' }
        let drag = st.drag
        let next = present.pan_minimap(st, (evt.clientX - drag.x) * drag.scale, (evt.clientY - drag.y) * drag.scale)^
        st = {*: next, drag: {*: drag, x: evt.clientX, y: evt.clientY}}
        return 'prevent-default'
    }
    st = {*: st, camera: cam.drag(st.camera, (evt.clientX - st.drag.x) * 0.006, (evt.clientY - st.drag.y) * 0.003),
        drag: {*: st.drag, x: evt.clientX, y: evt.clientY}}
    return 'prevent-default'
}
on pointerup(evt) {
    if ((st.drag == null)^) { return 'pass' }
    if ((st.drag.map == true)^) {
        if ((evt.pointerId != st.drag.pointer)^) { return 'pass' }
        st = {*: st, drag: null}
        dom.release_pointer_capture((st.handles.map_disc)^, evt.pointerId)
        dom.focus_set((st.handles.scene)^, false)
        return 'prevent-default'
    }
    dom.release_pointer_capture(evt.target, evt.pointerId)
    st = {*: st, touch: if (st.drag.pedal != null) present.set_key(st.touch, st.drag.pedal, false) else st.touch, drag: null}
    return 'prevent-default'
}
on lostpointercapture(evt) {
    if ((st.drag != null and st.drag.map == true and evt.pointerId == st.drag.pointer)^) {
        st = {*: st, drag: null}
    }
    return 'pass'
}
on pointercancel(evt) {
    if ((st.drag != null and st.drag.map == true and evt.pointerId != st.drag.pointer)^) { return 'pass' }
    st = {*: st, touch: present.NO_KEYS, drag: null}
    return 'pass'
}
// props the car scatters
on physicscontactstart(evt) {
    let d = evt.detail
    if ((d == null or st.handles == null)^) { return 'pass' }
    let other = if (d.body_a == "player") d.body_b else if (d.body_b == "player") d.body_a else null
    if (other == null or not starts_with(other, "prop-")^ or contains(st.smashed, other)^) { return 'pass' }
    let smashed = [*st.smashed, other]
    st = {*: st, smashed: smashed, toast: string(len(smashed)) ++ " props scattered", toast_until: st.t + 1.4}
    return 'handled'
}
on blur(evt) {
    // the scene can lose keyboard focus after a map press. Capture owns the pan until release or cancellation.
    let captured_map = (st.drag != null and st.drag.map == true)^
    st = {*: st, keys: present.NO_KEYS, touch: present.NO_KEYS, drag: if (captured_map) st.drag else null}
    return 'pass'
}
on closerequest(evt) {
    if ((st.token > 0 and st.handles != null)^) dom.cancel_frame((st.handles.owner)^, (st.token)^)
    if ((st.handles != null)^) sound.stop(st.handles.scene, st.sound) ^ { null }
    st = {*: st, token: 0, paused: true}
    return 'pass'
}

view <drive_document> { ~.rendered }
on load(evt) {
    let owner = dom.get_element_by_id(evt.target, "midtown")
    if (owner != null) dom.request_frame(owner, "drive_activate")
    return 'handled'
}

<html lang: "en",
    <head <meta charset: "utf-8"> <meta name: "viewport", content: "width=device-width,initial-scale=1">
        <title "Midtown"> <link rel: "stylesheet", href: "midtown.css">>
    apply(<drive_document rendered: <body class: "midtown", apply(<drive_session rendered: hud.page(START)^>)>>)
>
