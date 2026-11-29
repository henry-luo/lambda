// HUD markup: location, minimap, courier panel, speedometer, controls, touch pedals, help and the
// title card. Everything that changes every frame is a stack shown by opacity or an element moved by
// transform, so a frame repaints without relayout; words change only when the situation does.
import u: .mod_util
import city: .mod_city
import cam: .mod_camera
import sc: .mod_scene
import map_view: .mod_minimap
import s: lambda.scene3d
import m: .mod_mesh
import cm: .mod_car_mesh
import reference_car: .mod_reference_car

// a readout cell stacks 0-9 and a blank, showing one at a time
pub let GLYPHS = "0123456789 "
fn cell(id) element => <span class: "cell", *[for (k in 0 to 10)
    <span id: id ++ "-" ++ string(k), class: "glyph", style: if (k == 10) "opacity:1" else "opacity:0", *[slice(GLYPHS, k, k + 1)]>]>
pub fn readout(id, width) element => <span class: "readout", id: id, *[for (i in 0 to (width - 1)) cell(id ++ "-" ++ string(i))]>
pub let GEARS = ["R", "N", "1", "2", "3", "4", "5"]
pub let PAINTS = [{id: "red", color: "#c0262d"}, {id: "blue", color: "#245fb3"},
    {id: "white", color: "#e6ebed"}, {id: "black", color: "#252b34"}]
pub fn map_description(choice) => if (choice == "metropolis") "Explore Metropolis, a second city of broad avenues, towers and elevated roads."
    else "Lumen Bay is yours: thirty-six blocks of towers, parks and harbour streets, and beyond the gateway roundabout an open road over two bridges, through a ridge tunnel and along the coast."

// ---- the minimap: a clipped viewport with the courier marker and compass above it
fn minimap() element => <div id: "map-disc", class: "map-disc", 'data-off-center': "false", *[
    <canvas id: "map-plan", width: map_view.SIZE, height: map_view.SIZE>,
    <div id: "map-target", class: "map-target", style: "opacity:0", *[<div class: "map-target-ring">]>,
    <div id: "map-pointer", class: "map-pointer", style: "opacity:0", *[<div class: "map-pointer-tip">]>,
    <div id: "map-north", class: "map-north", *[<span "N">]>,
    <svg id: "map-car", class: "map-car", viewBox: "-10 -10 20 20", width: 20, height: 20, <path d: "M 0 -8 L 6 7 L 0 3.5 L -6 7 Z", fill: "#ff5a4f", stroke: "#fff", 'stroke-width': 1.2>>,
    <button id: "map-recenter", class: "map-recenter", type: "button", 'data-act': "map-recenter", "Recenter">]>

// ---- the speedometer: 0-220 km/h over 240°, a needle, rev bar, gear and damage
fn polar(r, deg) => (let a = (deg - 90.0) * u.PI / 180.0, [r * cos(a), r * sin(a)])
fn speedometer() element => <div class: "dial-wrap", *[<svg class: "dial", viewBox: "-100 -100 200 200", width: 196, height: 196, 'aria-hidden': "true", *[
    <circle cx: 0, cy: 0, r: 92, fill: "rgba(12,16,24,0.82)", stroke: "rgba(255,255,255,0.18)", 'stroke-width': 2>,
    *[for (k in 0 to 22, let deg = -120.0 + 240.0 * k / 22.0, let a = polar(if (k % 2 == 0) 70.0 else 76.0, deg), let b = polar(82.0, deg))
        <line x1: a[0], y1: a[1], x2: b[0], y2: b[1], stroke: if (k >= 18) "#ff6b5b" else "rgba(255,255,255,0.8)", 'stroke-width': if (k % 2 == 0) 2.4 else 1.2>],
    *[for (k in 0 to 11, let p = polar(56.0, -120.0 + 240.0 * k / 11.0) where k % 2 == 0)
        <text x: p[0], y: p[1] + 4.0, 'text-anchor': "middle", class: "dial-num", *[string(k * 20)]>]]>,
    <div id: "needle", class: "needle", style: "transform:rotate(-120deg)">,
    <div class: "hub">]>

pub let BUTTONS = [{act: "look", key: "N", label: "Day / Night"}, {act: "lights", key: "L", label: "Headlights"},
    {act: "camera", key: "V", label: "Camera"}, {act: "courier", key: "M", label: "Courier"},
    {act: "auto", key: "O", label: "Auto drive"}, {act: "reset", key: "R", label: "Reset car"},
    {act: "pause", key: "P", label: "Pause"}, {act: "help", key: "H", label: "Keys"}, {act: "sound", key: "U", label: "Engine sound"},
    {act: "garage", key: "G", label: "Garage"}]
fn button(b) element => <button id: "btn-" ++ b.act, class: "hud-button", type: "button", 'data-act': b.act, 'aria-pressed': "false",
    title: b.label ++ " (" ++ b.key ++ ")", *[<span class: "key", *[b.key]>, <span class: "label", *[b.label]>]>
fn pedal(hold, label, glyph) element => <button class: "pedal pedal-" ++ hold, type: "button", 'data-hold': hold, 'aria-label': label, *[glyph]>
let KEYS = [["W / ↑", "Accelerate"], ["S / ↓", "Brake, then reverse"], ["A D / ← →", "Steer"], ["Space", "Handbrake (drift)"],
    ["C", "Look back (hold)"], ["V", "Change camera"], ["L or Z", "Headlights"], ["N", "Day, dusk or night"],
    ["M", "Start or stop a courier run"], ["O", "Auto drive"], ["R", "Put the car back on the road"], ["J", "Jump to the next place on the open road"],
    ["P / Esc", "Pause"], ["U", "Engine sound on/off"], ["G", "Choose a car"], ["Drag", "Look around"]]

// The chooser uses the same geometry as the street cars, lit independently of the current time of day.
fn garage_car(id, parts, visible) => s.group([for (part in cm.ATLAS_PARTS)
    s.mesh(m.geometry("garage-" ++ id ++ "-" ++ part, parts[part]), "garage-m-" ++ part)],
    {id: "garage-" ++ id, visible: visible})
fn garage_scene() element^ {
    let coupe = cm.car("coupe", true) ^ { null };
    s.scene([s.camera({id: "garage-camera", position: [4.7, 2.5, -4.7], target: [0.0, 0.7, 0.0], fov: 34.0}),
        s.light('hemisphere', {color: "#e7f5ff", 'ground-color': "#344653", intensity: 1.3}),
        s.light('directional', {position: [2.0, 6.0, -4.0], intensity: 2.3, color: "#ffffff"}),
        s.resources([s.material('standard', {id: "garage-m-paint", color: "#c0262d", metalness: 0.7, roughness: 0.25}),
            s.material('standard', {id: "garage-m-glass", color: "#344d5a", metalness: 0.4, roughness: 0.2}),
            s.material('standard', {id: "garage-m-trim", color: "#1a2228", roughness: 0.7}),
            s.material('standard', {id: "garage-m-head", color: "#e2e9ec", roughness: 0.2}),
            s.material('standard', {id: "garage-m-tail", color: "#c53631", roughness: 0.3})]),
        garage_car("coupe", coupe, true), garage_car("sedan", cm.CARS.sedan, false),
        s.group([], {id: "garage-reference-slot"})],
        {id: "garage-preview", camera: "garage-camera", width: 600, height: 300, background: "#102331", 'max-pixel-ratio': 1.0})
}

fn stage_scene(st) element^ {
    let look = sc.LOOKS[st.look];
    // the live controls edit these DOM attributes as numeric text.
    sc.scene(st, {exposure: string(look.exposure), 'environment-intensity': string(look.env_i)})
}

pub fn page(st) element^ => <div id: "midtown", class: "drive", 'data-started': "false", 'data-help': "false", 'data-paused': "false",
    'data-garage': "false", 'data-vehicle': "coupe", 'data-paint': "red", 'data-map': if (st.terrain == null) "lumen-bay" else "metropolis", *[
    <div id: "stage", class: "stage", *[stage_scene(st)^]>,
    <header class: "panel location", *[
        <div class: "brand", "MIDTOWN">, <div id: "district", class: "district", *[if (st.terrain == null) city.district(st.car.x, st.car.z) else "Metropolis"]>,
        <div id: "street", class: "street", *[if (st.terrain == null) city.street(st.car.x, st.car.z) else "Free roam"]>,
        <div id: "look-name", class: "look", *[sc.LOOKS[st.look].label ++ " · " ++ cam.LABELS[st.camera.mode]]>,
        <button id: "switch-map", class: "map-switch", type: "button", 'data-act': "switch-map",
            *[if (st.terrain == null) "Switch to Metropolis" else "Switch to Lumen Bay"]>]>,
    <section class: "panel map-card", *[minimap()]>,
    <section id: "mission", class: "panel mission", 'data-phase': "idle", *[
        <div class: "mission-head", *[<span class: "mission-tag", "COURIER">, <span id: "cash", class: "cash", "$0">]>,
        <div id: "mission-text", class: "mission-text", "Press M to pick up a parcel">,
        <div id: "timer-box", class: "timer", style: "opacity:0", *[readout("timer", 3), <span class: "unit", "s left">]>]>,
    <div id: "toast", class: "toast", style: "opacity:0", <span id: "toast-text", " ">>,
    <section class: "gauges", *[
        speedometer(),
        <div class: "speed-read", *[readout("speed", 3), <span class: "unit", "km/h">]>,
        <div class: "gear", *[for (k, g in GEARS) <span id: "gear-" ++ string(k), class: "gear-glyph", style: if (g == "N") "opacity:1" else "opacity:0", *[g]>]>,
        <div class: "bars", *[
            <div class: "bar-row", *[<span class: "bar-name", "RPM">, <div class: "bar", <div id: "rpm-fill", class: "fill rpm", style: "transform:scaleX(0.1)">>]>,
            <div class: "bar-row", *[<span class: "bar-name", "DMG">, <div class: "bar", <div id: "damage-fill", class: "fill damage", style: "transform:scaleX(0)">>]>]>]>,
    <nav class: "controls", 'aria-label': "Driving controls", *[for (b in BUTTONS) button(b)]>,
    <div class: "pedals", 'aria-label': "Touch controls", *[
        <div class: "steer", *[pedal("left", "Steer left", "◀"), pedal("right", "Steer right", "▶")]>,
        <div class: "feet", *[pedal("brake", "Handbrake", "⤿"), pedal("down", "Brake", "▼"), pedal("up", "Accelerate", "▲")]>]>,
    <section id: "help", class: "panel help", *[<h2 "Keys">,
        <dl *[for (k in KEYS where (st.terrain == null or not contains(["M", "O", "J"], k[0]))^)
            <div class: "key-row", *[<dt *[k[0]]>, <dd *[k[1]]>]>]>]>,
    <div id: "paused", class: "paused", <div class: "paused-card", *[<strong "Paused">, <span "Press P or Pause to drive on">]>>,
    <section id: "garage", class: "garage", 'aria-label': "Garage", <div class: "garage-card", *[
        <div class: "garage-heading", *[<div *[<p class: "eyebrow", "MIDTOWN · GARAGE">, <h2 "Choose your car">,
            <p "Select a car, then return to the road.">]>,
            <button id: "garage-close", type: "button", 'data-act': "garage", "Close">]>,
        <div class: "garage-main", *[<div class: "garage-preview", *[garage_scene()^]>, <div class: "garage-choices", *[
        <div class: "garage-options", *[
            <button id: "car-coupe", class: "garage-option", type: "button", 'data-act': "car-coupe", 'aria-pressed': "true",
                *[<strong "Sport coupe">, <span "Low roof · two doors">]>,
            <button id: "car-sedan", class: "garage-option", type: "button", 'data-act': "car-sedan", 'aria-pressed': "false",
                *[<strong "City sedan">, <span "Four doors · street touring">]>,
            *[for (car in reference_car.CARS) <button id: "car-" ++ car.id, class: "garage-option", type: "button", 'data-act': "car-" ++ car.id, 'aria-pressed': "false",
                *[<strong *[car.label]>, <span "Detailed model">]>]]>,
        <p class: "garage-paint-label", "PAINT COLOUR">,
        <div class: "garage-paints", 'aria-label': "Paint colour", *[for (p in PAINTS)
            <button id: "paint-" ++ p.id, class: "paint-swatch", type: "button", 'data-act': "paint-" ++ p.id,
                'aria-label': p.id, 'aria-pressed': if (p.id == "red") "true" else "false", style: "background:" ++ p.color>]>]>]>]>>,
    <section id: "intro", class: "intro", <div class: "intro-card", *[
        <p class: "eyebrow", "LAMBDA · SCENE3D · OPEN CITY">,
        <h1 "Midtown">,
        <p id: "intro-lede", class: "lede", *[map_description(if (st.terrain == null) "lumen-bay" else "metropolis")]>,
        <ul class: "intro-list", *[<li "Drive anywhere, jump the ramps in the stunt lot, and knock the cones flying.">,
            <li "Take Union Street east for farms, wind turbines, cliffs, a beach and a lighthouse; J jumps ahead.">,
            <li "Run courier jobs across town against the clock.">, <li "Switch between day, dusk and night, and four cameras.">]>,
        <div class: "intro-actions", *[<button id: "start", class: "start", type: "button", 'data-act': "start", "Start driving">,
            <button class: "ghost", type: "button", 'data-act': "auto-start", "Watch it drive">]>,
        <p class: "intro-keys", "W A S D or arrows to drive · Space for the handbrake · H for every key">]>>]>
