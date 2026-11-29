// One frame of Midtown. advance() is the pure simulation step (car, traffic, people, courier,
// camera); sync() hands its result to the host: pose targets for every moving body in one physics
// command, camera attributes, and HUD changes through the presentation channel. Bodies apply their
// targets on the next physics tick, so the camera follows the pose sent last frame, the one on screen.
import dom
import runtime: lambda.scene3d.runtime
import ps: lambda.physics.scene
import scene_dom: lambda.scene3d.dom
import t: lambda.scene3d.transform
import numbers: ~~.mod_number_text
import u: .mod_util
import city: .mod_city
import world: .mod_world
import roads: .mod_roads
import region: .mod_region
import v: .mod_vehicle
import tr: .mod_traffic
import rt: .mod_route
import pd: .mod_peds
import ms: .mod_mission
import cam: .mod_camera
import sc: .mod_scene
import hud: .mod_hud
import minimap: .mod_minimap

pub let NO_KEYS = {up: false, down: false, left: false, right: false, brake: false, back: false}
// Match the native physics catch-up budget instead of losing time below 20 fps.
pub fn frame_delta(now, previous) => if (previous == null) 0.0 else u.clamp((now - previous) / 1000.0, 0.0, sc.PHYSICS_TIMESTEP * sc.PHYSICS_MAX_SUBSTEPS)
// vehicles and people further than this from the camera are lost in the haze: their bodies keep their
// last pose rather than take a command every frame
pub let AWAY = 900.0
// town traffic and people move only while the car is within this of the perimeter barrier
pub let TOWN = 400.0
// a camera this close to the centre has every car and person in town within AWAY, so their commands need no distance test
let TOWN_VIEW = AWAY - city.LIMIT
fn seen(a, eye) any^ => abs(a.x - eye[0]) < AWAY and abs(a.z - eye[2]) < AWAY
pub let START = {x: city.road(3) - city.LANE, z: city.road(1) + 26.0, heading: 0.0}
pub fn initial(start = START, terrain = null) {
    let car = {*: v.spawn(start.x, start.z, start.heading), *: if (terrain == null) {} else {y: start.y}};
    {token: 0, last: null, t: 0.0, started: false, paused: false, help: false, handles: null, keys: NO_KEYS, touch: NO_KEYS,
     terrain: terrain, car: car, traffic: if (terrain == null) tr.spawn(16) else [], route: if (terrain == null) rt.spawn(7) else [],
     peds: if (terrain == null) pd.spawn(24) else [], mission: ms.initial(), camera: cam.initial(car),
     look: "day", lights: false, auto: null, map_zoom: minimap.DEFAULT_ZOOM, map_pan: null,
     shown: {speed: "   ", timer: "   ", gear: "N", place: "", street: "", look: "", mission: "", cash: "", map_pose: null},
     toast: "", toast_until: 0.0, smashed: [], best_air: 0.0, top_speed: 0.0, drag: null, tour: 0.0, frames: 0, speed_cap: null, spot: 0}
}

// ---- controls
fn pressed(st, key) => st.keys[key] or st.touch[key]
pub fn controls(st) => {throttle: if (pressed(st, "up")) 1.0 else 0.0, brake: if (pressed(st, "down")) 1.0 else 0.0,
    steer: (if (pressed(st, "left")) 1.0 else 0.0) - (if (pressed(st, "right")) 1.0 else 0.0), handbrake: pressed(st, "brake")}
pub fn set_key(keys, key, down) => {*: keys, up: if (key == "up") down else keys.up, down: if (key == "down") down else keys.down,
    left: if (key == "left") down else keys.left, right: if (key == "right") down else keys.right,
    brake: if (key == "brake") down else keys.brake, back: if (key == "back") down else keys.back}
pub fn key_of(key) => if (key == "ArrowUp" or key == "w" or key == "W") "up" else if (key == "ArrowDown" or key == "s" or key == "S") "down"
    else if (key == "ArrowLeft" or key == "a" or key == "A") "left" else if (key == "ArrowRight" or key == "d" or key == "D") "right"
    else if (key == " ") "brake" else if (key == "c" or key == "C") "back" else null

// ---- the car on a lane: Reset parks it there; Auto drive moves it along the lanes like traffic
fn on_lane(car, a) => {*: car, x: a.x, z: a.z, y: world.ground(a.x, a.z), heading: a.heading, vx: sin(a.heading) * a.speed,
    vz: cos(a.heading) * a.speed, vy: 0.0, grounded: true, pitch: 0.0, roll: 0.0}
// outside town the nearest lane of the open road; in town the nearest grid lane
fn reset_lane(car) any^ => if (world.outside(car.x, car.z)) {*: roads.nearest_lane(car.x, car.z, car.heading), speed: 0.0}
    else tr.nearest_run(car.x, car.z, car.heading)
pub fn reset_car(st) any^ => if (st.terrain != null) (let a = st.terrain.spawn,
    {*: st, car: {*: v.spawn(a.x, a.z, a.heading), y: a.y}, auto: null})
    else (let a = reset_lane(st.car), {*: st, car: {*: on_lane(st.car, a), steer: 0.0, damage: 0.0, gear: 1, rpm: v.SPEC.idle_rpm}, auto: null})
// Auto drive keeps the car's speed and hands it to the nearest lane: a grid lane in town, the loop
// road's path (either way round) outside it
pub fn engage_auto(st) any^ => (let c = st.car, let a = if (world.outside(c.x, c.z)) rt.nearest(c.x, c.z, c.heading, v.forward_speed(c))^
        else tr.nearest_run(c.x, c.z, c.heading, v.forward_speed(c)),
    {*: st, car: on_lane(st.car, a), auto: a})
fn auto_drive(car, before, after, dt) {
    let moved = on_lane(car, after)
    let yaw = u.wrap(after.heading - before.heading) / max(dt, 0.001)
    let steer = if (after.speed > 1.0) math.atan(yaw * v.SPEC.wheelbase / after.speed) else 0.0;
    {*: moved, steer: u.lerp(car.steer, u.clamp(steer, -0.6, 0.6), u.ease(10.0, dt)), spin: u.wrap(car.spin + after.speed / v.SPEC.wheel_r * dt),
     odometer: car.odometer + after.speed * dt, rpm: u.lerp(car.rpm, v.SPEC.idle_rpm + after.speed * 210.0, u.ease(6.0, dt)),
     gear: if (after.speed < 12.0) 1 else 2, impact: 0.0, landed: 0.0, airtime: 0.0, hits: [], accel: 0.0}
}
fn player_record(car) => {id: "player", player: true, x: car.x, z: car.z, y: car.y, heading: car.heading, hl: v.HALF_LENGTH, hw: v.HALF_WIDTH}

// ---- Jump: the car hops to the next place worth driving from, round the loop road and back into town
pub let SPOTS = [{name: "Union Street", s: null}, {name: "Gateway Roundabout", s: 4.0}, {name: "Fernbrook Bridge", s: 165.0},
    {name: "Hollow Farms", s: 360.0}, {name: "Ridge Tunnel", s: 840.0}, {name: "Cliff Road", s: 1700.0},
    {name: "Pelican Beach", s: 2120.0}, {name: "Estuary Bridge", s: 2480.0}]
fn spot_lane(s) any^ => (let pts = roads.LOOP.samples^, let p = pts[min(len(pts) - 1, len([for (q in pts where q.s < s) q]))], let r = u.right(p.heading),
    {x: p.x + r[0] * roads.LANE, z: p.z + r[1] * roads.LANE, heading: p.heading, speed: 0.0})
pub fn jump(st) any^ {
    let k = (st.spot + 1) % len(SPOTS)
    let a = if (SPOTS[k].s == null) {*: START, speed: 0.0} else spot_lane(SPOTS[k].s)^
    let car = {*: on_lane(st.car, a), steer: 0.0, damage: 0.0, gear: 1, rpm: v.SPEC.idle_rpm};
    {*: st, car: car, auto: null, spot: k, camera: cam.cut_to(st.camera, car, st.camera.mode), toast: SPOTS[k].name, toast_until: st.t + 2.0}
}

// ---- speed governor. The native scene pauses itself once its unsimulated time (lag) passes two
// seconds, and a faster car costs more per frame. Past `hold` seconds of lag the car may not speed up;
// past `slow` the cap eases down toward `floor` m/s; under `clear` it lifts at `release` m/s².
pub let GOVERNOR = {hold: 0.25, slow: 0.6, clear: 0.08, floor: 8.0, ease: 6.0, release: 4.0}
pub fn govern(cap, lag, speed, dt) {
    let held = max(GOVERNOR.floor, min(cap or speed, speed));
    if (lag > GOVERNOR.slow) max(GOVERNOR.floor, held - GOVERNOR.ease * dt)
    else if (lag > GOVERNOR.hold) held
    else if (cap == null or lag > GOVERNOR.clear) cap
    else (let raised = cap + GOVERNOR.release * dt, if (raised >= v.SPEC.gears[4]) null else raised)
}
// pedals under a cap: no throttle at or over it, and brake in proportion to any excess
pub fn capped(pedals, cap, car) => if (cap == null) pedals
    else (let over = v.forward_speed(car) - cap,
        if (over < 0.0) pedals else {*: pedals, throttle: 0.0, brake: max(pedals.brake, u.clamp(over * 0.3, 0.0, 0.6))})

// ---- the pure step
// outside town the camera stays above the land, and in the tunnel under its roof
fn grounded(c) any^ {
    let p = c.position
    let bore = if (world.outside(p[0], p[2])) region.bore_at(p[0], p[2]) else null;
    if (not world.outside(p[0], p[2])) c
    else {*: c, position: [p[0], if (bore != null) min(p[1], bore.y + 6.0) else max(p[1], world.ground(p[0], p[2]) + 1.2), p[2]]}
}
fn say(st, text, t, seconds = 2.6) => {*: st, toast: text, toast_until: t + seconds}
pub fn advance(st, dt, t, lag = 0.0) any^ {
    if (st.paused or dt <= 0.0) {*: st, t: t}
    else {
        let drive = st.started and st.auto == null
        let cap = govern(st.speed_cap, lag, v.forward_speed(st.car), dt)
        let auto = if (st.auto == null) null else if (st.auto.path != null) rt.step_car(st.auto, st.route, dt, false)^
            else tr.step_car(st.auto, st.traffic, t, dt, false)^
        let car = if (auto != null) auto_drive(st.car, st.auto, auto, dt)
            else v.step(st.car, if (drive) capped(controls(st), cap, st.car) else v.IDLE, dt, [*st.traffic, *st.route], st.terrain)
        // town traffic and people rest while the car is far out of town (no one is there to see them)
        let in_town = abs(car.x) < city.LIMIT + TOWN and abs(car.z) < city.LIMIT + TOWN
        let traffic = if (st.terrain == null and in_town) tr.step(st.traffic, player_record(car), t, dt, car.hits, st.frames)^ else st.traffic
        let route = if (st.terrain == null) rt.step(st.route, player_record(car), dt, car.hits, st.frames)^ else st.route
        let peds = if (st.terrain == null and in_town) pd.step(st.peds, car, dt) else st.peds
        let mission = if (st.terrain == null and st.started) ms.step(st.mission, car, t) else st.mission
        let jolt = max(car.impact, car.landed * 0.8)
        let rig = if (jolt > 5.0) cam.jolt(st.camera, jolt) else st.camera
        // the intro tours the skyline until the driver takes over
        let tour = st.tour + dt * 0.05
        // the camera body and the car body both apply their poses on the next tick, so the rig follows the new car
        let follow = cam.follow({*: rig, look_back: st.keys.back}, car, dt)
        let camera = if (st.started) (if (st.terrain == null) grounded(follow) else follow)
            else if (st.terrain != null) cam.initial(car)
            else {*: rig, position: [sin(tour) * 230.0, 105.0, 0.0 - cos(tour) * 230.0], target: [0.0, 20.0, 0.0], fov: 52.0}
        let speed = v.speed(car)
        let next = {*: st, t: t, car: car, auto: auto, traffic: traffic, route: route, peds: peds, mission: mission, camera: camera, tour: tour,
            top_speed: max(st.top_speed, speed), frames: st.frames + 1, speed_cap: cap}
        let governed = drive and st.speed_cap == null and cap != null
        let air = car.airtime > 0.6
        let crash = car.impact > 9.0
        // a car that drives into the sea or the river is fished out onto the nearest lane
        if (st.terrain == null and car.y < world.SUNK) say(reset_car(next)^, "Splash! Back on the road", t, 2.4)
        else if (mission.message != null) say(next, mission.message, t, 3.5)
        else if (air) say({*: next, best_air: max(st.best_air, car.airtime)}, "Airtime " ++ numbers.fixed(car.airtime, 1) ++ " s" ++
            (if (car.airtime > st.best_air) "  · new best" else ""), t)
        else if (crash) say(next, "Crunch! Damage " ++ string(int(car.damage) ^ { 0 }) ++ "%", t, 1.8)
        else if (governed) say(next, "Speed held: the 3D scene is falling behind", t)
        else next
    }
}

// ---- host side: pose targets, camera, HUD
fn target(body, position, q) => {type: "target", body: body, position: position, quaternion: q}
fn spin_q(a) => [sin(a / 2.0), 0.0, 0.0, cos(a / 2.0)]
fn wheel_targets(car) {
    let q = u.quat(car.heading, car.pitch, car.roll);
    [for (k, w in v.WHEELS, let off = t.quaternion_rotate(q, [w.x, v.SPEC.wheel_r, w.z]))
        target(sc.WHEEL_IDS[k], [car.x + off[0], car.y + off[1], car.z + off[2]],
            t.quaternion_multiply(t.quaternion_multiply(q, u.quat(if (w.front) car.steer else 0.0)), spin_q(car.spin)))]
}
fn beacon_target(kind, m, t) any^ {
    let active = m.target != null and ((kind == "pickup" and m.phase == "pickup") or (kind == "drop" and m.phase == "deliver"));
    target("beacon-" ++ kind, if (active) [m.target.x, city.CURB, m.target.z] else [0.0, sc.PARKED_Y, 0.0], u.quat(t * 1.6))
}
// the rear indicator on the side the front wheels point toward (positive steer turns left) blinks at
// 1.5 Hz once the wheels pass 30% of the speed's steering lock
pub fn signal(car, t) any^ => (let blink = t * 1.5 - floor(t * 1.5) < 0.55, let turn = car.steer / v.steer_lock(v.forward_speed(car)),
    if (not blink) null else if (turn > 0.3) "l" else if (turn < -0.3) "r" else null)
fn indicator_targets(car, t) {
    let lit = signal(car, t)
    let q = u.quat(car.heading, car.pitch, car.roll);
    [for (k, side in ["l", "r"]) target(sc.INDICATOR_IDS[k], if (lit == side) [car.x, car.y, car.z] else [0.0, sc.PARKED_Y, 0.0], q)]
}
// town traffic and people: all of them from a camera in town, only those within AWAY from one outside it
fn town_targets(st, eye) => (let near_town = abs(eye[0]) < TOWN_VIEW and abs(eye[2]) < TOWN_VIEW,
    [*[for (a in st.traffic where near_town or (seen(a, eye) ^ { true })) target(a.id, [a.x, 0.0, a.z], u.quat(a.heading))],
     *[for (p in st.peds where near_town or (seen(p, eye) ^ { true })) target(p.id, [p.x, p.y, p.z], u.quat(p.heading))]])
pub fn commands(st, eye) => [target("camera-rig", eye, cam.look(eye, st.camera.target)), target("player", [st.car.x, st.car.y, st.car.z], u.quat(st.car.heading, st.car.pitch, st.car.roll)),
    *wheel_targets(st.car), *indicator_targets(st.car, st.t), *town_targets(st, eye),
    *[for (a in st.route where (seen(a, eye) ^ { true })) target(a.id, [a.x, a.y, a.z], u.quat(a.heading, a.pitch))],
    beacon_target("pickup", st.mission, st.t), beacon_target("drop", st.mission, st.t)]

// the chase camera pulls in front of any building between it and the car's roof
pn unblocked(scene, camera) {
    if (camera.mode == "hood" or camera.mode == "top") { return camera.position }
    let tg = camera.anchor, p = camera.position
    let d = [p[0] - tg[0], p[1] - tg[1], p[2] - tg[2]]
    let length = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2])
    if (length < 0.5) { return p }
    let hits = ps.query(scene, [{type: "ray", origin: tg, direction: d, distance: length, groups: {membership: sc.PROPS, filter: sc.STATIC}}])
    let hit = if (hits is array and len(hits) > 0) hits[0] else null
    if ((hit == null or not (hit.distance is number))^) { return p }
    let keep = max(1.2, float(hit.distance) - 0.6) / length
    return [tg[0] + d[0] * keep, tg[1] + d[1] * keep, tg[2] + d[2] * keep]
}

// handles to every node a frame touches, looked up once
pub pn bind(owner) {
    let root = dom.root_node(owner)
    let node = (id) => dom.get_element_by_id(root, id)
    let cells = (id, width) => [for (i in 0 to (width - 1)) [for (k in 0 to 10) node(id ++ "-" ++ string(i) ++ "-" ++ string(k))]]
    let plan = minimap.load_plan()^
    return {owner: owner, scene: node("city"), needle: node("needle"), rpm: node("rpm-fill"), damage: node("damage-fill"),
        speed: cells("speed", 3), timer: cells("timer", 3), timer_box: node("timer-box"), gears: [for (k in 0 to 6) node("gear-" ++ string(k))],
        district: node("district"), street: node("street"), look: node("look-name"), mission: node("mission"), mission_text: node("mission-text"),
        cash: node("cash"), toast: node("toast"), toast_text: node("toast-text"), map_canvas: node("map-plan"),
        map_plan: plan, map_disc: node("map-disc"), map_car: node("map-car"), map_target: node("map-target"),
        pointer: node("map-pointer"), north: node("map-north")}
}
pn paint(target, property, value) { dom.presentation_style_set_property(target, property, value) }
pn words(target, text) { if (dom.text_content(target) != text) dom.set_text_content(target, text) }
// switch only the cells whose character changed
pn digits(cells, before, after) {
    for (i, row in cells) {
        let a = slice(before, i, i + 1), b = slice(after, i, i + 1)
        if (a != b) {
            paint(row[index_of(hud.GLYPHS, a)], "opacity", "0")^
            paint(row[index_of(hud.GLYPHS, b)], "opacity", "1")
        }
    }
}
fn padded(text, width) any^ => join(fill(max(0, width - len(text)), " ")^, "") ++ text
fn deg(a) any^ => numbers.fixed(a * 180.0 / u.PI, 2) ++ "deg"
fn px(x) any^ => numbers.fixed(x, 2) ++ "px"

// keep the courier marker the same screen size as the map zooms.
let MAP_MARKER_SCALE = numbers.fixed(minimap.SCALES[minimap.DEFAULT_ZOOM], 3) ^ { "0.62" }
pn map_frame(h, st) {
    if ((not st.started or st.terrain != null)^) { return null }
    let car = st.car
    let pose = minimap.view_pose(car, st.map_zoom, st.map_pan)^
    let previous = st.shown.map_pose
    // a detached map can keep its canvas while only the car marker moves.
    if ((previous == null or pose.x != previous.x or pose.z != previous.z or pose.turn != previous.turn or pose.zoom != previous.zoom)^) {
        dom.set_canvas_pixels(h.map_canvas, minimap.frame(h.map_plan, pose)^)^
    }
    if ((previous == null or pose.turn != previous.turn)^) {
        paint(h.north, "transform", "rotate(" ++ deg(pose.turn) ++ ")")^
    }
    let detached = st.map_pan != null
    let offset = if (detached) minimap.projected(pose, car.x, car.z)^ else [0.0, 0.0]
    let off_center = abs(offset[0]) > 0.5 or abs(offset[1]) > 0.5
    if ((detached or (previous != null and previous.detached))^) {
        paint(h.map_car, "transform", "translate(" ++ px(offset[0]) ++ ", " ++ px(offset[1]) ++ ") rotate(" ++
            deg(u.PI - car.heading + pose.turn) ++ ")")^
    }
    if ((off_center != (previous != null and previous.off_center))^) {
        dom.set_attribute(h.map_disc, "data-off-center", if (off_center) "true" else "false")^
    }
    let tgt = st.mission.target
    if (tgt != null) {
        let point = minimap.projected(pose, tgt.x, tgt.z)^
        let x = point[0], y = point[1]
        paint(h.map_target, "transform", "translate(" ++ px(x) ++ ", " ++ px(y) ++ ") scale(" ++ MAP_MARKER_SCALE ++ ")")^
        let far = sqrt(x * x + y * y) > minimap.CENTER - 12.0
        paint(h.pointer, "transform", "rotate(" ++ deg(math.atan2(y, x) + u.PI / 2.0) ++ ")")^
        paint(h.pointer, "opacity", if (far) "1" else "0")^
    } else if ((previous != null and previous.has_target)^) {
        paint(h.pointer, "opacity", "0")^
    }
    return {*: pose, detached: detached, off_center: off_center, has_target: tgt != null}
}
pn update_minimap(st) {
    let pose = map_frame(st.handles, st)^
    return {*: st, shown: {*: st.shown, map_pose: pose}}
}
pub pn zoom_minimap(st, direction) {
    let zoom = u.clamp(st.map_zoom + direction, 0, len(minimap.SCALES) - 1)
    let center = if (zoom == 0) minimap.OVERVIEW else st.map_pan
    if ((zoom == st.map_zoom and center == st.map_pan)^) { return st }
    return update_minimap({*: st, map_zoom: zoom, map_pan: center})
}
pub pn pan_minimap(st, dx, dy) {
    let pose = minimap.view_pose(st.car, st.map_zoom, st.map_pan)^
    let center = minimap.pan(pose, dx, dy)^
    if ((center.x == pose.x and center.z == pose.z)^) { return st }
    return update_minimap({*: st, map_pan: center})
}
pub pn recenter_minimap(st) {
    return update_minimap({*: st, map_pan: null})
}
pn hud_frame(h, st) {
    let car = st.car
    let kmh = v.speed(car) * 3.6
    let speed = padded(string(int(round(kmh)) ^ { 0 }), 3)
    digits(h.speed, st.shown.speed, speed)^
    paint(h.needle, "transform", "rotate(" ++ numbers.fixed(-120.0 + 240.0 * u.clamp(kmh / 220.0, 0.0, 1.05), 2) ++ "deg)")^
    paint(h.rpm, "transform", "scaleX(" ++ numbers.fixed(u.clamp(car.rpm / v.SPEC.red_rpm, 0.05, 1.0), 3) ++ ")")^
    paint(h.damage, "transform", "scaleX(" ++ numbers.fixed(car.damage / 100.0, 3) ++ ")")^
    let gear = v.gear_label(car)
    if ((gear != st.shown.gear)^) {
        for (k, g in hud.GEARS) { if (g == st.shown.gear or g == gear) paint(h.gears[k], "opacity", if (g == gear) "1" else "0") }
    }
    let map_pose = map_frame(h, st)^
    let m = st.mission
    let timer = if (m.phase == "deliver") padded(string(int(ceil(ms.time_left(m, st.t))) ^ { 0 }), 3) else "   "
    digits(h.timer, st.shown.timer, timer)^
    paint(h.toast, "opacity", numbers.fixed(u.clamp((st.toast_until - st.t) * 2.0, 0.0, 1.0), 2))^
    return {*: st.shown, speed: speed, timer: timer, gear: gear, map_pose: map_pose}
}
// words change only when the situation does
pn hud_words(h, st) {
    let car = st.car
    if (st.frames % 15 == 0) {
        words(h.district, if (st.terrain == null) world.district(car.x, car.z) else "Metropolis")^
        words(h.street, if (st.terrain == null) world.street(car.x, car.z) else "Free roam")^
    }
    words(h.look, sc.LOOKS[st.look].label ++ " · " ++ cam.LABELS[st.camera.mode] ++ (if (st.auto != null) " · AUTO" else ""))^
    let m = st.mission
    let text = if (m.phase == "pickup") "Pick up the parcel on " ++ m.target.name
        else if (m.phase == "deliver") "Deliver to " ++ m.target.name else "Press M to pick up a parcel"
    words(h.mission_text, text)^
    words(h.cash, "$" ++ string(m.cash) ++ (if (m.delivered > 0) "  ·  " ++ string(m.delivered) ++ " delivered" else ""))^
    scene_dom.attr(h.mission, "data-phase", m.phase)^
    paint(h.timer_box, "opacity", if (m.phase == "deliver") "1" else "0")^
    paint(h.map_target, "opacity", if (m.target != null) "1" else "0")^
    if (st.toast != "") words(h.toast_text, st.toast)
}
pub pn sync(st) {
    let h = st.handles
    ps.command(h.scene, commands(st, unblocked(h.scene, st.camera)))^
    let shown = hud_frame(h, st)^
    hud_words(h, st)
    return {*: st, shown: shown}
}

// the native scene clock drives the signals; reading it keeps traffic in step with the lamps. Its
// debt, scene time not yet simulated, is the lag the speed governor watches.
pub pn scene_clock(st, dt) {
    let snap = runtime.snapshot(st.handles.scene)
    let live = snap is map and snap.time is number
    return {t: if (live) float(snap.time) else st.t + dt, lag: if (live and snap.debt is number) float(snap.debt) else 0.0}
}
// lighting and headlight edits, made once per change
pub pn apply_edits(st, edits) {
    let root = dom.root_node(st.handles.owner)
    for (e in edits) {
        let target = dom.get_element_by_id(root, e.id)
        if (target != null) scene_dom.attr(target, e.key, e.value)
    }
}
