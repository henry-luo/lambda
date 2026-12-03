// The native Lumen Bay scene: merged city geometry per material, instanced street furniture, a
// physics world (fixed city, kinematic cars and people, dynamic props), native clips for the
// signals, crane, harbour and beacons, and three lighting looks. Every moving thing is a physics
// body so per-frame motion travels as pose commands instead of scene edits.
import s: lambda.scene
import o: lambda.scene.outdoor
import post: lambda.scene.postprocessing
import physics: lambda.physics
import t: lambda.scene.transform
import u: .util
import city: .city
import m: .mesh
import cm: .car_mesh
import tx: .textures
import tr: .traffic
import rt: .route
import cam: .camera
import land: .land
import roads: .roads
import shapes: lambda.scene.shape
import noise: lambda.procart.noise
import rng: lambda.procart.rng
import ls: .land_scene
import scenery: .scenery
import metropolis: .metropolis

// collision groups
pub let STATIC = 1
pub let PLAYER = 2
pub let TRAFFIC = 4
pub let PROPS = 8
pub let NOBODY = {membership: 0, filter: 0}
pub let PARKED_Y = -60.0              // hidden bodies wait below the city

// ---- lighting looks; `sun` points from the city toward the light. The sky dome's zenith and horizon are
// vertex colours, shaded in linear light (the day sky is written so: 0.6 blue displays as about 0.8)
pub let LOOKS = {
    day: {label: "DAY", background: "#9dbbd8", fog: "#b4c6d6", density: 0.0016, sun: [0.42, 0.78, 0.33], sun_color: "#fff2df",
        sun_i: 2.5, sky: "#d8e7ff", ground: "#5f5c50", hemi_i: 0.8, env_i: 0.9, exposure: 1.0, windows: 0.0, shops: 0.15,
        bulbs: 0.3, pools: false, bloom: 0.15, zenith: [0.05, 0.17, 0.6], horizon: [0.42, 0.57, 0.75], clouds: [0.9, 0.92, 0.95]},
    dusk: {label: "DUSK", background: "#c98f7c", fog: "#c08f84", density: 0.0032, sun: [-0.78, 0.17, 0.42], sun_color: "#ffad74",
        sun_i: 2.3, sky: "#f0b08c", ground: "#3a3240", hemi_i: 0.6, env_i: 0.55, exposure: 1.05, windows: 0.8, shops: 1.4,
        bulbs: 5.0, pools: true, bloom: 0.4, zenith: [0.25, 0.3, 0.55], horizon: [0.95, 0.62, 0.45], clouds: [1.0, 0.68, 0.5]},
    night: {label: "NIGHT", background: "#0c1324", fog: "#121a2d", density: 0.0038, sun: [0.32, 0.72, -0.48], sun_color: "#9fb5ff",
        sun_i: 0.32, sky: "#273a62", ground: "#0b0d13", hemi_i: 0.42, env_i: 0.16, exposure: 1.15, windows: 1.7, shops: 2.4,
        bulbs: 10.0, pools: true, bloom: 0.75, zenith: [0.02, 0.03, 0.08], horizon: [0.07, 0.1, 0.18], clouds: [0.07, 0.08, 0.12]}}
pub let LOOK_ORDER = ["day", "dusk", "night"]
// the display-domain grade after tone mapping: saturation, contrast, a split-tone lift and gain, a
// vignette. One grade serves every look (a uniforms edit cannot cross the attribute boundary as text)
let GRADE = "uniform float saturation;uniform float contrast;uniform vec3 lift;uniform vec3 gain;uniform float vignette;" ++
    "void main(){vec2 uv=gl_FragCoord.xy/resolution;vec4 c=texture(color_input,uv);vec3 k=c.rgb;" ++
    "k=mix(vec3(dot(k,vec3(0.2126,0.7152,0.0722))),k,saturation);k=(k-0.5)*contrast+0.5;k=k*gain+lift*(1.0-k);" ++
    "vec2 d=uv-0.5;k*=1.0-vignette*dot(d,d)*1.6;fragment_color=vec4(clamp(k,0.0,1.0),c.a);}"
let GRADE_UNIFORMS = {saturation: 1.06, contrast: 1.05, lift: [0.004, 0.002, 0.0], gain: [1.02, 1.0, 0.98], vignette: 0.34}

pub fn next_look(look) => (let i = [for (k, n in LOOK_ORDER where n == look) k][0], LOOK_ORDER[(i + 1) % len(LOOK_ORDER)])
pub let HEADLIGHT = 420.0

// ---- materials
fn paint_id(color) any^ => "m-paint-" ++ slice(color, 1, 7)
let TRAFFIC_PAINTS = unique([*tr.PAINTS, *rt.PAINTS, "#f2c230"])
let CAR_PAINTS = [*TRAFFIC_PAINTS, "#c0262d"]
fn std(id, color, options = {}) element => s.material('standard', {id: id, color: color, roughness: 0.8, *: options})
// a car body in one draw: the atlas maps give the paint its metallic clear coat, the glass its gloss, the
// trim its matt black and the lamps their glow (the paint colour tints the atlas's white paint cell)
fn paint(id, color, glow) element => s.material('physical', {id: id, color: color, texture: "t-car-base", 'metal-rough-texture': "t-car-mr",
    roughness: 1.0, metalness: 1.0, 'emissive-texture': "t-car-glow", emissive: "#ffffff", 'emissive-intensity': glow,
    clearcoat: 1.0, 'clearcoat-texture': "t-car-coat", 'clearcoat-roughness': 0.05})
fn lamps(lights) => if (lights) 4.0 else 0.7
fn ground_light(style, look) => if (style == "shop-a" or style == "shop-b") look.shops
    else if (style == "home-brick" or style == "home-light") look.windows * 0.65 else look.windows * 0.4
fn lumen_materials(look, lights) => [
    std("m-asphalt", "#ffffff", {texture: "t-asphalt", roughness: 0.93}),
    std("m-sidewalk", "#ffffff", {texture: "t-sidewalk", roughness: 0.9}),
    std("m-grass", "#ffffff", {texture: "t-grass", roughness: 0.97}),
    std("m-paving", "#ffffff", {texture: "t-paving", roughness: 0.9}),
    std("m-gravel", "#ffffff", {texture: "t-gravel", roughness: 1.0}),
    std("m-line-white", "#e8e6df", {roughness: 0.7}),
    std("m-line-yellow", "#e2b33c", {roughness: 0.7}),
    // facades: the metal-rough map makes the windows smooth enough to mirror the sky
    *[for (k in 0 to (city.STYLES - 1)) std("m-facade-" ++ string(k), "#ffffff", {texture: "t-facade-" ++ string(k),
        'emissive-texture': "t-facade-" ++ string(k) ++ "-lit", emissive: "#ffffff", 'emissive-intensity': look.windows,
        'metal-rough-texture': "t-facade-" ++ string(k) ++ "-mr", roughness: 1.0, metalness: 1.0})],
    *[for (style in city.GROUND_STYLES) std("m-ground-" ++ style, "#ffffff", {texture: "t-ground-" ++ style,
        'emissive-texture': "t-ground-" ++ style ++ "-lit", emissive: "#ffffff", 'emissive-intensity': ground_light(style, look), roughness: 0.65})],
    std("m-roof", "#ffffff", {texture: "t-roof", roughness: 0.95}),
    std("m-concrete", "#a9a7a1", {roughness: 0.9}),
    std("m-metal", "#3b4047", {roughness: 0.45, metalness: 0.6}),
    std("m-steel", "#6d7177", {roughness: 0.5, metalness: 0.7}),
    std("m-crane", "#e3b23c", {roughness: 0.55, metalness: 0.2}),
    s.material('basic', {id: "m-bulb", color: "#fff4d6", emissive: "#ffe2a8", 'emissive-intensity': look.bulbs}),
    s.material('basic', {id: "m-pool", color: "#ffd9a0", texture: "t-pool", 'alpha-mode': 'blend', opacity: 0.55}),
    std("m-signal", "#1d2024", {roughness: 0.6}),
    *[for (g in 0 to 1, c in ["red", "amber", "green"]) s.material('basic', {id: "sig-" ++ string(g) ++ "-" ++ c, color: "#151515",
        emissive: "#000000", 'emissive-intensity': 4.0})],
    std("m-water-basin", "#7e9bb0", {roughness: 0.15, metalness: 0.1}),
    // glossy, not transmissive: refraction would cost a second opaque pass and its capture targets
    std("m-water", "#1f4d60", {roughness: 0.06, metalness: 0.35, 'water-amplitude': 0.05, 'water-frequency': 0.3}),
    s.material('basic', {id: "m-sky", color: "#ffffff", side: 'back'}),
    *[for (c in TRAFFIC_PAINTS) paint(paint_id(c), c, lamps(lights))],
    // parked cars carry their paint as vertex colours, and their lamps are off
    paint("m-parked", "#ffffff", 0.0),
    std("m-person", "#ffffff", {roughness: 0.85}),
    // props
    std("m-cone", "#f05a1a", {roughness: 0.6}),
    std("m-crate", "#ffffff", {texture: "t-crate", roughness: 0.85}),
    std("m-barrel", "#2f5f9a", {roughness: 0.4, metalness: 0.5}),
    std("m-bin", "#2d5a3b", {roughness: 0.7}),
    *ls.materials(look)]

fn shared_materials(lights) => [
    paint("m-paint-c0262d", "#c0262d", lamps(lights)),
    std("m-tyre", "#191919", {roughness: 0.9}),
    std("m-hub", "#c9ccd1", {roughness: 0.25, metalness: 0.9}),
    s.material('basic', {id: "m-indicator", color: "#6e3a05", emissive: "#ff7a10", 'emissive-intensity': 1.2}),
    s.material('basic', {id: "m-beacon-pickup", color: "#000000", emissive: "#3cff9a", 'emissive-intensity': 1.6, 'alpha-mode': 'blend', opacity: 0.35, side: 'double'}),
    s.material('basic', {id: "m-beacon-drop", color: "#000000", emissive: "#ffb12e", 'emissive-intensity': 1.6, 'alpha-mode': 'blend', opacity: 0.35, side: 'double'}),
    s.material('basic', {id: "m-parcel", color: "#c58a3c", emissive: "#ffcf7a", 'emissive-intensity': 1.2})]

fn lumen_textures() => [
    *[for (k in 0 to (city.STYLES - 1)) *[tx.texture("t-facade-" ++ string(k), tx.facade_svg(k, false), 512, 512),
        tx.texture("t-facade-" ++ string(k) ++ "-lit", tx.facade_svg(k, true), 512, 512),
        tx.texture("t-facade-" ++ string(k) ++ "-mr", tx.facade_mr_svg(k), 128, 128, {'color-space': 'linear'})]],
    *[for (style in city.GROUND_STYLES) *[tx.texture("t-ground-" ++ style, tx.ground_floor_svg(style, false), 512, 144, {'wrap-t': 33071}),
        tx.texture("t-ground-" ++ style ++ "-lit", tx.ground_floor_svg(style, true), 512, 144, {'wrap-t': 33071})]],
    tx.texture("t-asphalt", tx.asphalt_svg(), 256, 256), tx.texture("t-sidewalk", tx.sidewalk_svg(), 256, 256),
    tx.texture("t-grass", tx.grass_svg(), 256, 256), tx.texture("t-paving", tx.paving_svg(), 256, 256),
    tx.texture("t-gravel", tx.gravel_svg(), 256, 256), tx.texture("t-roof", tx.roof_svg(), 128, 128),
    tx.texture("t-crate", tx.crate_svg(), 128, 128), tx.texture("t-pool", tx.pool_svg(), 128, 128, {'wrap-s': 33071, 'wrap-t': 33071}),
    *ls.textures()]
fn car_textures() => [
    // the car atlas: sampled at cell centres without mipmaps, so a distant car never mixes cells
    *[for (a in [["t-car-base", ["#ffffff", "#0e1319", "#1b1c1f", "#f4f1e6", "#5c0d0c"], 'srgb'], ["t-car-mr", ["#006b8c", "#000ad9", "#00b400", "#003c00", "#005000"], 'linear'],
            ["t-car-glow", ["#000000", "#000000", "#000000", "#fff2d0", "#ff2a1a"], 'srgb'], ["t-car-coat", ["#ffffff", "#000000", "#000000", "#000000", "#000000"], 'linear']])
        tx.texture(a[0], tx.car_atlas_svg(a[1]), 80, 16, {'color-space': a[2], 'min-filter': 9728, 'mag-filter': 9728, 'wrap-s': 33071, 'wrap-t': 33071})]]

// ---- shared geometry: one buffer per vehicle kind, people, props, furniture and trees
// the people on the sidewalks: skin and hair tones, then twelve outfits (looks for mod_mesh.person)
let SKIN = [[0.95, 0.8, 0.66], [0.78, 0.57, 0.42], [0.55, 0.38, 0.27], [0.9, 0.72, 0.58], [0.4, 0.27, 0.19]]
let HAIR = {black: [0.07, 0.06, 0.06], brown: [0.35, 0.22, 0.12], blond: [0.85, 0.7, 0.42], grey: [0.68, 0.68, 0.66], auburn: [0.55, 0.25, 0.12]}
let DENIM = [0.2, 0.3, 0.5], WHITE = [0.92, 0.92, 0.9], BLACK = [0.1, 0.1, 0.12], KHAKI = [0.6, 0.52, 0.38], BROWN = [0.35, 0.22, 0.14]
let LOOK = {glasses: null, hat: null, bag: null, under: WHITE, bottom_color: DENIM, shoes: WHITE}
let PEOPLE = [
    {*: LOOK, skin: SKIN[0], hair: HAIR.black, style: "short", top: "tee", top_color: [0.78, 0.18, 0.18], bottom: "pants"},
    {*: LOOK, skin: SKIN[1], hair: HAIR.brown, style: "short", top: "jacket", top_color: [0.16, 0.2, 0.34], bottom: "pants",
     bottom_color: [0.3, 0.3, 0.32], shoes: BLACK, glasses: "clear"},
    {*: LOOK, skin: SKIN[0], hair: HAIR.blond, style: "long", top: "dress", top_color: [0.95, 0.78, 0.3], bottom: "skirt",
     bottom_color: [0.95, 0.78, 0.3], shoes: BROWN},
    {*: LOOK, skin: SKIN[2], hair: HAIR.brown, style: "cap", top: "long", top_color: [0.3, 0.55, 0.36], bottom: "pants",
     bottom_color: KHAKI, shoes: BROWN, hat: [0.92, 0.45, 0.15], bag: [0.16, 0.24, 0.42]},
    {*: LOOK, skin: SKIN[2], hair: HAIR.black, style: "buzz", top: "tee", top_color: WHITE, bottom: "shorts", bottom_color: BLACK, glasses: "sun"},
    {*: LOOK, skin: SKIN[3], hair: HAIR.black, style: "bun", top: "jacket", top_color: [0.5, 0.12, 0.2], under: [0.62, 0.62, 0.64],
     bottom: "pants", bottom_color: BLACK, shoes: BLACK},
    {*: LOOK, skin: SKIN[0], hair: HAIR.auburn, style: "long", top: "long", top_color: [0.45, 0.3, 0.62], bottom: "skirt",
     bottom_color: [0.25, 0.25, 0.28], shoes: BLACK, glasses: "clear"},
    {*: LOOK, skin: SKIN[4], hair: HAIR.black, style: "short", top: "tee", top_color: [0.95, 0.52, 0.22], bottom: "pants", bag: [0.4, 0.42, 0.45]},
    {*: LOOK, skin: SKIN[0], hair: HAIR.grey, style: "short", top: "jacket", top_color: [0.72, 0.6, 0.42], under: BLACK, bottom: "pants",
     bottom_color: [0.22, 0.22, 0.26], shoes: BROWN, glasses: "clear"},
    {*: LOOK, skin: SKIN[1], hair: HAIR.black, style: "cap", top: "tee", top_color: [0.18, 0.6, 0.62], bottom: "shorts",
     bottom_color: KHAKI, hat: [0.75, 0.15, 0.15], glasses: "sun"},
    {*: LOOK, skin: SKIN[2], hair: HAIR.black, style: "long", top: "dress", top_color: [0.22, 0.42, 0.78], bottom: "skirt",
     bottom_color: [0.22, 0.42, 0.78], shoes: BLACK},
    {*: LOOK, skin: SKIN[3], hair: HAIR.brown, style: "short", top: "long", top_color: WHITE, bottom: "pants", bottom_color: [0.14, 0.17, 0.3], shoes: BLACK}]
pub let PERSON_VARIANTS = len(PEOPLE)
pub fn person_mesh(k) any^ => m.person(PEOPLE[k])
// every look's body and limb buffers, named g-person-<look>-<part>
pub fn person_geometry() any^ => [for (k in 0 to (PERSON_VARIANTS - 1)) *(let parts = person_mesh(k),
    [for (part in ["body", *m.LIMBS]) m.geometry("g-person-" ++ string(k) ++ "-" ++ part, parts[part])])]
// one walk cycle (two steps) in seconds: legs swing ±0.42 rad, so at the people's mean pace of 1.35 m/s
// the feet keep pace with the ground
pub let STRIDE = 1.15
// limb swing at a gait phase: legs alternate, each arm swings against its own side's leg
fn limb_angle(part, phase) => (let s = sin(phase),
    if (part == "leg-l") 0.42 * s else if (part == "leg-r") -0.42 * s else if (part == "arm-l") -0.35 * s else 0.35 * s)
fn swing_q(a) => [sin(a / 2.0), 0.0, 0.0, cos(a / 2.0)]
// a person's figure: the body and each limb on its pivot, posed at a gait phase (the walk clip then owns
// the limbs and the figure's bob)
pub fn person_figure(id, k, phase = 0.0) element => s.group([s.mesh("g-person-" ++ string(k) ++ "-body", "m-person", {id: id ++ "-body"}),
    *[for (part in m.LIMBS) s.group([s.mesh("g-person-" ++ string(k) ++ "-" ++ part, "m-person", {id: id ++ "-" ++ part ++ "-mesh"})],
        {id: id ++ "-" ++ part, position: m.PIVOTS[part], quaternion: swing_q(limb_angle(part, phase))})]], {id: id ++ "-fig"})
// every pedestrian walks one shared looping clip from its own gait phase; the figure bobs twice a cycle
pub fn walk_clip(peds) any^ {
    let keys = [for (i in 0 to 12) i * u.TAU / 12.0];
    s.clip("walk", [*[for (p in peds, part in m.LIMBS) s.track(p.id ++ "-" ++ part ++ ".quaternion", [for (a in keys) a / u.TAU * STRIDE],
            [for (a in keys, q in swing_q(limb_angle(part, p.gait + a))^) q], 'quaternion')],
        *[for (p in peds) s.track(p.id ++ "-fig.position", [for (a in keys) a / u.TAU * STRIDE],
            [for (a in keys, c in [0.0, 0.03 * abs(cos(p.gait + a)), 0.0]) c], 'vector')]], {duration: STRIDE, autoplay: true})
}
fn player_geometry() any^ => [
    m.geometry("g-player", cm.merged(cm.CARS.player)^),
    m.geometry("g-player-sedan", cm.merged(cm.car("sedan", false))^),
    m.geometry("g-tyre", m.tyre()), m.geometry("g-hub", m.hub()),
    m.geometry("g-indicator-l", cm.indicator(1.0)^), m.geometry("g-indicator-r", cm.indicator(-1.0)^),
    m.geometry("g-beacon", m.post(0.0, 0.0, 0.0, 40.0, 2.4, 2.4, 20)),
    m.geometry("g-parcel", m.block(0.0, -0.35, 0.0, 0.7, 0.7, 0.7))]
fn lumen_shared_geometry() any^ => [
    *[for (kind in ["sedan", "hatch", "van", "taxi", "pickup", "suv"]) m.geometry("g-" ++ kind, cm.merged(cm.CARS[kind])^)],
    *person_geometry(),
    m.geometry("g-cone", m.cone()), m.geometry("g-crate", m.crate(1.0)), m.geometry("g-barrel", m.barrel()), m.geometry("g-bin", m.bin()),
    *ls.tree_geometry()]

// ---- static city geometry, merged per material
fn mesh(id, b, material, options = {}) element^ => s.mesh(m.geometry("g-" ++ id, b), material, {id: id, *: options})
fn kind_lots(kind, tile) any^ => m.merge([for (b in city.BLOCKS where b.kind == kind) m.ground_quad(b.lx0, b.lz0, b.lx1, b.lz1, city.CURB + 0.004, tile)])
// a stop bar across the approaching lane, from the centreline to the curb on the driver's right
fn stop_bar(cx, cz, f, r) any^ => if (abs(f[0]) > 0.5)
        m.ground_quad(cx - 0.25, min(cz + r[1] * 0.3, cz + r[1] * city.ROAD), cx + 0.25, max(cz + r[1] * 0.3, cz + r[1] * city.ROAD), 0.013, 1.0)
    else m.ground_quad(min(cx + r[0] * 0.3, cx + r[0] * city.ROAD), cz - 0.25, max(cx + r[0] * 0.3, cx + r[0] * city.ROAD), cz + 0.25, 0.013, 1.0)
// centre lines between junction zones, stop lines before each signalled approach, zebra crossings on every arm
fn markings() any^ {
    let n = city.N, e = city.EDGE
    let yellow = [for (i in 0 to n, k in 0 to (n - 1), axis in 0 to 1, off in [-0.17, 0.17],
            let a = city.road(k) + e, let b = city.road(k + 1) - e, let c = city.road(i) + off)
        if (axis == 0) m.ground_quad(c - 0.06, a, c + 0.06, b, 0.012, 1.0) else m.ground_quad(a, c - 0.06, b, c + 0.06, 0.012, 1.0)]
    let stops = [for (sg in city.SIGNALS, let f = city.DIRS[sg.d])
        stop_bar(city.road(sg.i) - f[0] * (e + 0.5), city.road(sg.j) - f[1] * (e + 0.5), f, [0.0 - f[1], f[0]])]
    let zebra = [for (i in 0 to n, j in 0 to n, d in 0 to 3, s in 0 to 9, let f = city.DIRS[d]
            where (i + int(f[0])^ >= 0 and i + int(f[0])^ <= n and j + int(f[1])^ >= 0 and j + int(f[1])^ <= n) or (i == n and j == city.GATE_J and d == 0))
        (let x = city.road(i), (let z = city.road(j), (let across = -5.4 + s * 1.2, (let near = e - 2.6,
            if (abs(f[0]) > 0.5) m.ground_quad(x + f[0] * near - (if (f[0] < 0.0) 2.2 else 0.0), z + across - 0.3, x + f[0] * near + (if (f[0] > 0.0) 2.2 else 0.0), z + across + 0.3, 0.013, 1.0)
            else m.ground_quad(x + across - 0.3, z + f[1] * near - (if (f[1] < 0.0) 2.2 else 0.0), x + across + 0.3, z + f[1] * near + (if (f[1] > 0.0) 2.2 else 0.0), 0.013, 1.0)))))];
    {white: m.merge([*stops, *zebra]), yellow: m.merge(yellow)}
}
fn buildings() {
    let g = city.CURB;
    [*[for (k in 0 to (city.STYLES - 1)) mesh("facade-" ++ string(k), m.merge([for (b in city.BUILDINGS where b.style == k) m.facade(b, g)]), "m-facade-" ++ string(k))],
     *[for (style in city.GROUND_STYLES) mesh("ground-" ++ style, m.merge([for (b in city.BUILDINGS where b.ground_style == style) m.ground_floor(b, g)]), "m-ground-" ++ style)],
     mesh("roofs", m.merge([for (b in city.BUILDINGS) m.roof(b)]), "m-roof"),
     mesh("rooftops", m.merge([for (b in city.BUILDINGS) m.rooftop(b)]), "m-concrete"),
     // The loading doors face the open yard, and are merged into one static mesh.
     mesh("warehouse-doors", m.merge([for (b in city.BUILDINGS where b.kind == "I")
        m.block((b.x0 + b.x1) / 2.0, g, b.z1 + 0.04, 5.0, 3.7, 0.08)]), "m-metal")]
}
// parked cars in one draw: each car's paint is a vertex tint over the atlas's white paint cell
let PARKED_SHAPES = {sedan: cm.tintable(cm.CARS.sedan) ^ { null }, hatch: cm.tintable(cm.CARS.hatch) ^ { null }}
fn parked_cars() any^ => [mesh("parked-cars", m.merge([for (c in city.PARKED)
    m.yawed(cm.tinted(PARKED_SHAPES[c.kind], u.lin(hex_rgb(c.paint)))^, c.x, 0.0, c.z, c.heading)^]), "m-parked")]
let HEX = "0123456789abcdef"
fn nibble(ch) any^ => [for (k in 0 to 15 where slice(HEX, k, k + 1)^ == lower(ch)) k][0]
fn hex_rgb(c) => [for (k in 0 to 2) (nibble(slice(c, 1 + 2 * k, 2 + 2 * k)) * 16 + nibble(slice(c, 2 + 2 * k, 3 + 2 * k))) / 255.0]
fn scatter(items, size_of) => [for (p in items) t.compose([p.x, p.y or 0.0, p.z], u.quat(p.face or p.heading or 0.0), [size_of(p), size_of(p), size_of(p)])]
fn instanced(id, geometry_id, material, matrices, options = {}) element^ => s.mesh(geometry_id, material, {id: id, instances: matrices, *: options})
// street trees are the countryside's broadleaf (about 8 m tall at scale 1), smaller and each turned its own way
let STREET_TREES = [for (p in city.TREES) {x: p.x, z: p.z, s: p.s * 0.6, face: scenery.hash(p.x, p.z) * u.TAU}]
fn street_furniture(look) {
    let tree_m = scatter(STREET_TREES, (p) => p.s)
    let lamp_m = scatter(city.LAMPS, (p) => 1.0)
    let signal_m = [for (sg in city.SIGNALS) t.compose([sg.x, city.CURB, sg.z], u.quat(city.heading_of_dir((sg.d + 2) % 4)), [1.0, 1.0, 1.0])];
    [s.resources([m.geometry("g-lamp", m.lamp_post()),
        m.geometry("g-bulb", m.lamp_bulb()), m.geometry("g-pool", m.light_pool()), m.geometry("g-mast", m.signal_mast()),
        *[for (k in 0 to 2) m.geometry("g-signal-" ++ string(k), m.signal_lamp(k))]]),
     instanced("street-trees", "g-broad", "m-tree", tree_m),
     instanced("lamps", "g-lamp", "m-metal", lamp_m), instanced("bulbs", "g-bulb", "m-bulb", lamp_m, {'cast-shadow': false}),
     instanced("pools", "g-pool", "m-pool", lamp_m, {visible: look.pools, 'cast-shadow': false, 'receive-shadow': false}),
     instanced("masts", "g-mast", "m-signal", signal_m),
     *[for (g in 0 to 1, k, c in ["red", "amber", "green"])
        instanced("signals-" ++ string(g) ++ "-" ++ c, "g-signal-" ++ string(k), "sig-" ++ string(g) ++ "-" ++ c,
            [for (n, sg in city.SIGNALS where sg.group == g) signal_m[n]], {'cast-shadow': false})]]
}
// the yard's frame and crane, the plaza fountain, the stunt ramps
fn landmarks() {
    let f = city.FRAME, c = city.CRANE, p = city.PLAZA
    let frame = m.merge([*[for (q in city.FRAME_COLUMNS) m.block(q[0], city.CURB, q[1], 0.5, f.floors * f.storey, 0.5)],
        *[for (k in 1 to (f.floors - 1)) m.cuboid(f.x0 - 0.4, city.CURB + k * f.storey - 0.3, f.z0 - 0.4, f.x1 + 0.4, city.CURB + k * f.storey, f.z1 + 0.4)]])
    let fwd = u.forward(c.heading);
    [mesh("frame", frame, "m-concrete"),
     mesh("crane-mast", m.merge([m.block(c.x, city.CURB, c.z, 1.6, c.height, 1.6), m.block(c.x, city.CURB, c.z, 4.0, 1.2, 4.0)]), "m-crane"),
     s.group([mesh("crane-jib", m.merge([m.cuboid(-0.7, 0.0, -10.0, 0.7, 1.4, c.jib), m.block(0.0, -2.4, -9.0, 2.6, 2.4, 3.0),
            m.block(0.0, -1.6, 2.0, 1.8, 1.6, 2.2), m.post(0.0, 0.0, 1.4, 8.0, 0.4, 0.15, 6)]), "m-crane"),
         mesh("crane-hook", m.merge([m.cuboid(-0.03, -18.0, c.jib * 0.7 - 0.03, 0.03, 0.0, c.jib * 0.7 + 0.03), m.block(0.0, -19.0, c.jib * 0.7, 0.8, 1.0, 0.8)]), "m-steel")],
        {id: "crane-top", position: [c.x, city.CURB + c.height, c.z], quaternion: u.quat(c.heading)}),
     mesh("fountain", m.merge([m.post(p.x, p.z, city.CURB, city.CURB + 0.7, p.r, p.r, 24), m.post(p.x, p.z, city.CURB + 0.7, city.CURB + 2.6, 0.5, 0.25, 10)]), "m-concrete"),
     mesh("fountain-water", m.post(p.x, p.z, city.CURB + 0.7, city.CURB + 0.72, p.r - 0.35, p.r - 0.35, 24), "m-water-basin"),
     mesh("ramps", m.merge([for (r in city.RAMPS) m.wedge(r, city.CURB)]), "m-steel")]
}
// ---- the sky: a dome per look whose vertex colours carry the gradient and the clouds (soft fBm patches
// over the sky's directions, flattened, densest a little above the horizon and thin toward the zenith).
// Painting clouds into the dome needs no transparency; the domes turn slowly together.
let BALL = shapes.sphere(36, 96)
let SKY_NOISE = noise.make(rng.derive(rng.key([city.SEED, "sky"]), "clouds"), {kind: 'simplex', octaves: 4, frequency: 2.4}) ^ { null }
let BALL_N = BALL.normals
let SKY_N = (len(BALL_N) div 3) ^ { 0 }
let SKY_Y = [for (i in 0 to (SKY_N - 1)) BALL_N[3 * i + 1]]
let SKY_GRADIENT = land.clamp01(SKY_Y * 1.6)
// The altitude fades make cloud coverage zero outside the horizon band.
// Avoid the four-octave noise lookup for vertices the sky cannot use.
let CLOUD = [for (i in 0 to (SKY_N - 1), let y = SKY_Y[i])
    if (SKY_NOISE == null or y <= 0.02 or y >= 0.85) 0.0 else {
        let n = noise.sample3(SKY_NOISE, BALL_N[3 * i] * 2.0, y * 5.0, BALL_N[3 * i + 2] * 2.0) ^ { 0.0 };
        land.smooth(0.08, 0.5, n) * land.smooth(0.02, 0.1, y) * (1.0 - land.smooth(0.45, 0.85, y)) * 0.92
    }]
fn sky_dome(name) any^ {
    let look = LOOKS[name]
    let sky = [for (c in 0 to 2) look.horizon[c] + (look.zenith[c] - look.horizon[c]) * SKY_GRADIENT]
    let tone = [for (c in 0 to 2) sky[c] + (look.clouds[c] - sky[c]) * CLOUD];
    s.mesh(s.geometry(BALL.positions, {id: "g-sky-" ++ name, normals: BALL.normals, indices: BALL.indices, colors: flatten(transpose(tone))}), "m-sky",
        {id: "sky-" ++ name, visible: false, 'cast-shadow': false, 'receive-shadow': false, 'frustum-culling': false})
}
// the barrier, the promenade and sea wall, the water, and the sky domes around everything
fn surroundings(look_name) any^ {
    let l = city.LIMIT, sh = city.SHORE;
    [mesh("barrier", m.cuboid(0.0 - l - 1.0, 0.0, l, l + 1.0, 1.1, l + 1.0), "m-concrete"),
     mesh("promenade", m.slab(0.0 - l - 1.0, l + 1.0, l + 1.0, sh, -0.03, city.CURB, 4.0), "m-paving"),
     mesh("sea-wall", m.merge([m.cuboid(0.0 - l - 1.0, -3.0, sh, l + 1.0, city.CURB, sh + 1.2), *[for (k in 0 to 40) m.block(0.0 - l + k * 10.1, city.CURB, sh + 0.5, 0.12, 1.0, 0.12)],
        m.cuboid(0.0 - l - 1.0, city.CURB + 0.95, sh + 0.45, l + 1.0, city.CURB + 1.05, sh + 0.55)]), "m-steel"),
     // one water level for the sea, the harbour and the river (OR4), drawn only where the land can dip
     // under it: the sea south of the shore and a corridor along the river
     mesh("harbour", m.merge([m.ground_quad(-6000.0, sh + 1.2, 6000.0, 6000.0, land.SEA, 40.0),
        m.ground_quad(370.0, land.FZ0, 600.0, sh + 1.2, land.SEA, 40.0)]), "m-water", {'cast-shadow': false}),
     s.group([for (name in LOOK_ORDER) (let d = sky_dome(name)^, <mesh *: d, visible: name == look_name, *content(d)>)],
        {id: "cloud-turn", scale: [9000.0, 9000.0, 9000.0]})]
}
// the sidewalk between the outermost roads and the perimeter barrier
fn outer_walks(o, l) => (let gate = city.road(city.GATE_J), [m.slab(0.0 - l, 0.0 - l, l, 0.0 - o, 0.0, city.CURB, 4.0), m.slab(0.0 - l, o, l, l, 0.0, city.CURB, 4.0),
    m.slab(0.0 - l, 0.0 - o, 0.0 - o, o, 0.0, city.CURB, 4.0), m.slab(o, 0.0 - o, l, gate - city.ROAD, 0.0, city.CURB, 4.0),
    m.slab(o, gate + city.ROAD, l, o, 0.0, city.CURB, 4.0)])
fn ground_cover() {
    let lines = markings();
    [mesh("asphalt", m.ground_quad(0.0 - city.LIMIT, 0.0 - city.LIMIT, city.LIMIT, city.LIMIT, 0.0, 8.0), "m-asphalt", {'cast-shadow': false}),
     mesh("sidewalks", m.merge([*[for (b in city.BLOCKS) m.slab(b.x0 + city.ROAD, b.z0 + city.ROAD, b.x1 - city.ROAD, b.z1 - city.ROAD, 0.0, city.CURB, 4.0)],
        *outer_walks(city.HALF + city.ROAD, city.LIMIT)]), "m-sidewalk"),
     mesh("lots-park", kind_lots("P", 6.0), "m-grass", {'cast-shadow': false}),
     mesh("lots-plaza", kind_lots("X", 4.0), "m-paving", {'cast-shadow': false}),
     mesh("lots-stunt", kind_lots("S", 8.0), "m-asphalt", {'cast-shadow': false}),
     mesh("lots-industrial", kind_lots("I", 8.0), "m-asphalt", {'cast-shadow': false}),
     mesh("lots-yard", kind_lots("C", 6.0), "m-gravel", {'cast-shadow': false}),
     mesh("lines-white", lines.white, "m-line-white", {'cast-shadow': false}),
     mesh("lines-yellow", lines.yellow, "m-line-yellow", {'cast-shadow': false}),
     mesh("gateway", m.ground_quad(city.LIMIT, city.road(city.GATE_J) - city.ROAD, roads.R1.x - roads.R1.apron + 2.0, city.road(city.GATE_J) + city.ROAD, 0.0, 8.0),
        "m-asphalt", {'cast-shadow': false}),
     mesh("gateway-lines", m.merge([for (off in [-0.17, 0.17]) m.ground_quad(city.HALF + city.EDGE, city.road(city.GATE_J) + off - 0.06,
        roads.R1.x - roads.R1.apron, city.road(city.GATE_J) + off + 0.06, 0.012, 1.0)]), "m-line-yellow", {'cast-shadow': false})]
}

// ---- physics: the fixed city, then everything that moves
fn box_collider(id, x0, y0, z0, x1, y1, z1) element => physics.collider(id, 'box',
    {size: [x1 - x0, y1 - y0, z1 - z0], position: [(x0 + x1) / 2.0, (y0 + y1) / 2.0, (z0 + z1) / 2.0], groups: {membership: STATIC, filter: PROPS}, friction: 0.7})
fn city_body() element {
    let walls = [for (k, o in city.OBSTACLES where o[2] - o[0] > 1.0 or o[3] - o[1] > 1.0) box_collider("wall-" ++ string(k), o[0], 0.0, o[1], o[2], o[4], o[3])]
    let slabs = [for (b in city.BLOCKS) box_collider("slab-" ++ string(b.bi) ++ "-" ++ string(b.bj), b.x0 + city.ROAD, -0.5, b.z0 + city.ROAD, b.x1 - city.ROAD, city.CURB, b.z1 - city.ROAD)]
    let ramps = [for (k, r in city.RAMPS, let f = u.forward(r.heading), let side = u.right(r.heading))
        physics.collider("ramp-" ++ string(k), 'convex', {groups: {membership: STATIC, filter: PROPS},
            vertices: [for (a in [-1.0, 1.0], c in [-1.0, 1.0], top in [false, true] where a > 0.0 or not top)
                [r.x + f[0] * a * r.length / 2.0 + side[0] * c * r.width / 2.0, city.CURB + (if (top) r.height else 0.0),
                 r.z + f[1] * a * r.length / 2.0 + side[1] * c * r.width / 2.0]]})];
    physics.body("city-solid", [box_collider("ground", -400.0, -1.0, -400.0, 400.0, 0.0, 400.0), *slabs, *walls, *ramps], {type: 'fixed'})
}
// the player's car: body panels, headlights and a box the props feel; the wheels ride separately
pub let WHEEL_IDS = ["wheel-fl", "wheel-fr", "wheel-rl", "wheel-rr"]
fn player_body(car, look, lights) element => physics.body("player", [
    physics.collider("player-shape", 'box', {size: [1.86, 1.1, 4.5], position: [0.0, 0.85, 0.0], groups: {membership: PLAYER, filter: PROPS}}),
    s.mesh("g-player", "m-paint-c0262d", {id: "player-body"}),
    s.mesh("g-player-sedan", "m-paint-c0262d", {id: "player-sedan", visible: false}),
    s.group([], {id: "player-reference-slot"}),
    *[for (side in [-1.0, 1.0]) s.light('spot', {id: if (side < 0.0) "head-l" else "head-r", position: [side * 0.62, 0.7, 2.2],
        target: [side * 0.9, 0.0, 16.0], color: "#fff1d6", intensity: if (lights) HEADLIGHT else 0.0, angle: 0.48, penumbra: 0.5, distance: 55.0})]],
    {type: 'kinematic-position', position: [car.x, car.y, car.z], quaternion: u.quat(car.heading)})
fn wheel_body(id) element => physics.body(id, [physics.collider(id ++ "-shape", 'sphere', {radius: 0.05, groups: NOBODY}),
    s.mesh("g-tyre", "m-tyre", {id: id ++ "-tyre"}), s.mesh("g-hub", "m-hub", {id: id ++ "-hub"})],
    {type: 'kinematic-position', position: [0.0, PARKED_Y, 0.0]})
// the rear indicators ride with the car while lit and wait below the city otherwise, so blinking is a
// pose command rather than a material edit
pub let INDICATOR_IDS = ["indicator-l", "indicator-r"]
fn indicator_body(id) element => physics.body(id, [physics.collider(id ++ "-shape", 'sphere', {radius: 0.05, groups: NOBODY}),
    s.mesh("g-" ++ id, "m-indicator", {id: id ++ "-lamp", 'cast-shadow': false, 'receive-shadow': false})],
    {type: 'kinematic-position', position: [0.0, PARKED_Y, 0.0]})
// traffic and people take their IDs from their records, so they are built as literal bodies
fn traffic_body(a) element => <'rigid-body' id: a.id, type: 'kinematic-position', position: [a.x, a.y or 0.0, a.z], quaternion: u.quat(a.heading, a.pitch or 0.0),
    *[physics.collider(a.id ++ "-shape", 'box', {size: [a.hw * 2.0, 1.3, a.hl * 2.0], position: [0.0, 0.95, 0.0], groups: {membership: TRAFFIC, filter: PROPS}}),
      s.mesh("g-" ++ a.kind, paint_id(a.paint), {id: a.id ++ "-body"})]>
fn ped_body(p) element => <'rigid-body' id: p.id, type: 'kinematic-position', position: [p.x, p.y, p.z], quaternion: u.quat(p.heading),
    *[physics.collider(p.id ++ "-shape", 'sphere', {radius: 0.2, groups: NOBODY}), person_figure(p.id, p.n % PERSON_VARIANTS, p.gait)]>
fn prop_body(k, p) element {
    let id = "prop-" ++ string(k)
    let groups = {membership: PROPS, filter: STATIC + PLAYER + TRAFFIC + PROPS}
    let shape = if (p.kind == "crate") physics.collider(id ++ "-shape", 'box', {size: [1.0, 1.0, 1.0], density: 55.0, friction: 0.6, groups: groups})
        else if (p.kind == "bin") physics.collider(id ++ "-shape", 'box', {size: [0.62, 0.92, 0.62], density: 30.0, friction: 0.5, groups: groups})
        else if (p.kind == "cone") physics.collider(id ++ "-shape", 'convex', {vertices: m.CONE_HULL, density: 90.0, friction: 0.7, groups: groups})
        else physics.collider(id ++ "-shape", 'convex', {vertices: m.BARREL_HULL, density: 140.0, friction: 0.5, restitution: 0.2, groups: groups});
    physics.body(id, [shape, s.mesh("g-" ++ p.kind, "m-" ++ p.kind, {id: id ++ "-mesh"})],
        {type: 'dynamic', position: [p.x, p.y, p.z], quaternion: u.quat(p.yaw), 'linear-damping': 0.15, 'angular-damping': 0.2})
}
fn beacon_body(kind) element => physics.body("beacon-" ++ kind, [physics.collider("beacon-" ++ kind ++ "-shape", 'sphere', {radius: 0.1, groups: NOBODY}),
    s.mesh("g-beacon", "m-beacon-" ++ kind, {id: "beacon-" ++ kind ++ "-light", 'cast-shadow': false, 'receive-shadow': false}),
    s.mesh("g-parcel", "m-parcel", {id: "beacon-" ++ kind ++ "-parcel", position: [0.0, 3.2, 0.0]})],
    {type: 'kinematic-position', position: [0.0, PARKED_Y, 0.0]})

// the camera rides its own kinematic body, so following the car is a pose command rather than a
// camera attribute edit (which would relayout the page every frame); it looks down its local -Z
fn camera_body(c) element => physics.body("camera-rig", [physics.collider("camera-rig-shape", 'sphere', {radius: 0.05, groups: NOBODY}),
    <camera id: "cam", type: 'perspective', fov: c.fov, near: 0.3, far: 8000.0, position: [0.0, 0.0, 0.0]>],
    {type: 'kinematic-position', position: c.position, quaternion: cam.look(c.position, c.target)})

// ---- clips on the scene clock: signal lamps, the crane's slow slew, harbour ripples, beacon pulse
let ON = {red: [1.0, 0.06, 0.03], amber: [1.0, 0.55, 0.02], green: [0.1, 1.0, 0.45]}
let OFF = [0.03, 0.025, 0.02]
fn lamp_track(g, c) element^ {
    // group 1 runs half a cycle behind group 0
    let shift = if (g == 1) tr.CYCLE / 2.0 else 0.0
    let spans = if (c == "green") [[0.0, tr.GREEN]] else if (c == "amber") [[tr.GREEN, tr.GREEN + tr.AMBER]] else [[tr.GREEN + tr.AMBER, tr.CYCLE]]
    let edges = [for (sp in spans, e in sp) (e + shift) - tr.CYCLE * floor((e + shift) / tr.CYCLE)]
    let marks = sort(unique([0.0, *edges, tr.CYCLE]))
    let lit_at = (at) => any([for (sp in spans, let local = (at - shift) - tr.CYCLE * floor((at - shift) / tr.CYCLE))
        local >= sp[0] - 0.0001 and local < sp[1] - 0.0001]);
    s.track("sig-" ++ string(g) ++ "-" ++ c ++ ".emissive", marks, [for (at in marks, x in (if (lit_at(at)^) ON[c] else OFF)) x], 'color', {interpolation: 'discrete'})
}
pub fn clips() any^ => [
    s.clip("signals", [for (g in 0 to 1, c in ["red", "amber", "green"]) lamp_track(g, c)], {duration: tr.CYCLE, autoplay: true}),
    s.clip("crane", [s.track("crane-top.quaternion", [0.0, 30.0, 60.0, 90.0, 120.0],
        [for (a in [0.0, 1.1, 0.4, -0.7, 0.0], q in u.quat(city.CRANE.heading + a)^) q], 'quaternion')], {duration: 120.0, autoplay: true}),
    s.clip("harbour-ripples", [s.track("m-water.water-phase", [0.0, 12.0], [0.0, u.TAU])], {duration: 12.0, autoplay: true}),
    // the clouds drift once round the sky in forty minutes
    s.clip("clouds", [s.track("cloud-turn.quaternion", [0.0, 800.0, 1600.0, 2400.0],
        [for (k in 0 to 3, q in u.quat(k * u.TAU / 3.0)^) q], 'quaternion')], {duration: 2400.0, autoplay: true}),
    s.clip("beacons", [for (k in ["pickup", "drop"]) s.track("m-beacon-" ++ k ++ ".emissive", [0.0, 0.6, 1.2],
        [*(if (k == "pickup") [0.24, 1.0, 0.6] else [1.0, 0.7, 0.18]), *(if (k == "pickup") [0.6, 1.0, 0.85] else [1.0, 0.9, 0.55]),
         *(if (k == "pickup") [0.24, 1.0, 0.6] else [1.0, 0.7, 0.18])], 'color')], {duration: 1.2, autoplay: true})]

let SKY = s.environment('sky', {id: "sky", 'sun-direction': LOOKS.day.sun, 'sun-intensity': 12.0}) ^ { null }
// ---- the whole scene
pub let PHYSICS_TIMESTEP = 1.0 / 120.0
pub let PHYSICS_MAX_SUBSTEPS = 24
// Map switches reuse the immutable city meshes and colliders. Each viewport mounts its own DOM copy.
pub fn lumen_geometry() => {town: [*ground_cover(), *buildings(), *parked_cars()],
    landmarks: landmarks(), region: [*(ls.elements() ^ { [] }), *(ls.scenery_elements() ^ { [] }), city_body()],
    shared: lumen_shared_geometry() ^ { [] }}
pub fn scene(st, attributes = {}, lumen = null) element^ {
    let look = LOOKS[st.look];
    let fixed = if (st.terrain == null) lumen or lumen_geometry() else null;
    s.scene([
        // 24 substeps of 1/120 s let a frame as slow as 200 ms (a debug build or a busy machine) catch up;
        // the default 8 covers only 67 ms, and the debt past that pauses the scene
        physics.world({state: 'playing', gravity: [0.0, -9.81, 0.0], timestep: PHYSICS_TIMESTEP, 'solver-iterations': 10, 'max-substeps': PHYSICS_MAX_SUBSTEPS}),
        s.light('directional', {id: "sun", position: [for (x in look.sun) x * 300.0], target: [0.0, 0.0, 0.0], color: look.sun_color,
            intensity: look.sun_i, 'cast-shadow': true, 'shadow-cascades': 3, 'shadow-distance': 220.0, 'shadow-map-size': 2048,
            'shadow-normal-bias': 0.05, 'shadow-softness': 1.5}),
        s.light('hemisphere', {id: "hemi", position: [0.0, 1.0, 0.0], color: look.sky, 'ground-color': look.ground, intensity: look.hemi_i}),
        o.fog('height', {id: "haze", color: look.fog, density: look.density, height: 0.0, falloff: 0.012}),
        // Metropolis supplies its own materials. Admitting Lumen-only SVG textures here rasterizes unused assets.
        s.resources([*(if (SKY == null) [] else [SKY]), *car_textures(), *shared_materials(st.lights),
            *(player_geometry() ^ { [] }),
            *(if (st.terrain == null) [*lumen_textures(), *lumen_materials(look, st.lights), *fixed.shared] else [])]),
        *(if (st.terrain == null) [*fixed.town, *street_furniture(look), *fixed.landmarks, *surroundings(st.look), *fixed.region]
            else [metropolis.model(st.terrain)^]),
        player_body(st.car, look, st.lights), *[for (id in WHEEL_IDS) wheel_body(id)],
        *[for (id in INDICATOR_IDS) indicator_body(id)],
        *[for (a in st.traffic) traffic_body(a)], *[for (a in st.route) traffic_body(a)], *[for (p in st.peds) ped_body(p)],
        *(if (st.terrain == null) [for (k, p in city.PROPS) prop_body(k, p)] else []),
        beacon_body("pickup"), beacon_body("drop"), camera_body(st.camera),
        *(if (st.terrain == null) [*clips(), walk_clip(st.peds), *(ls.clips() ^ { [] })] else []),
        post.chain([post.effect('bloom', {id: "glow", strength: look.bloom, threshold: 1.0, radius: 3.0}),
            post.shader(GRADE, GRADE_UNIFORMS, {id: "grade", domain: 'display'}), post.effect('fxaa')])
    ], {id: "city", camera: "cam", width: 1280, height: 720, viewBox: "0 0 1280 720", preserveAspectRatio: "xMidYMid slice",
        background: look.background, environment: "sky", 'environment-intensity': look.env_i, 'tone-mapping': 'aces',
        // a full-window scene renders at one pixel per CSS pixel and is upsampled on the GPU for dense displays
        'max-pixel-ratio': 1.0,
        exposure: look.exposure, tabindex: "0", role: "img", 'aria-label': if (st.terrain == null) "Lumen Bay, a city to drive around in 3D"
            else "Metropolis, a city to drive around in 3D", *: attributes})
}

// the attribute edits that switch the lighting look, applied once per change
pub fn look_edits(look_name, lights) {
    let look = LOOKS[look_name];
    [{id: "city", key: "background", value: look.background}, {id: "city", key: "environment-intensity", value: look.env_i},
     {id: "city", key: "exposure", value: look.exposure},
     {id: "sun", key: "position", value: [for (x in look.sun) x * 300.0]}, {id: "sun", key: "color", value: look.sun_color},
     {id: "sun", key: "intensity", value: look.sun_i},
     {id: "hemi", key: "color", value: look.sky}, {id: "hemi", key: "ground-color", value: look.ground}, {id: "hemi", key: "intensity", value: look.hemi_i},
     {id: "haze", key: "color", value: look.fog}, {id: "haze", key: "density", value: look.density},
     *[for (k in 0 to (city.STYLES - 1)) {id: "m-facade-" ++ string(k), key: "emissive-intensity", value: look.windows}],
     *[for (style in city.GROUND_STYLES) {id: "m-ground-" ++ style, key: "emissive-intensity", value: ground_light(style, look)}],
     {id: "m-bulb", key: "emissive-intensity", value: look.bulbs},
     {id: "pools", key: "visible", value: look.pools}, {id: "glow", key: "strength", value: look.bloom},
     *[for (name in LOOK_ORDER) {id: "sky-" ++ name, key: "visible", value: name == look_name}],
     {id: "m-lantern", key: "emissive-intensity", value: ls.lantern(look)},
     *lights_edits(lights)]
}
pub fn lights_edits(lights) => [{id: "head-l", key: "intensity", value: if (lights) HEADLIGHT else 0.0},
    {id: "head-r", key: "intensity", value: if (lights) HEADLIGHT else 0.0},
    *[for (c in CAR_PAINTS) {id: paint_id(c), key: "emissive-intensity", value: lamps(lights)}]]
