import t: .transform
import animation: .animation
import particles: .particles
import nurbs: .nurbs
import polygon: .polygon
import graph: .graph

// the native per-mesh admission bound; generators must partition larger instance sets.
pub let INSTANCE_LIMIT = 16384
// Matches the native per-stream deformation budget.
pub let MORPH_COMPONENT_LIMIT = 4194304

// the texture maps a standard material may name, beside its base color `texture`
let STANDARD_MAPS = ["metal-rough-texture", "normal-texture", "occlusion-texture", "emissive-texture"]
let PHYSICAL_MAPS = ["clearcoat-texture", "clearcoat-roughness-texture", "clearcoat-normal-texture", "sheen-color-texture", "sheen-roughness-texture", "transmission-texture", "thickness-texture"]
let MTOON_MAPS = ["mtoon-shade-texture", "mtoon-shift-texture", "mtoon-rim-texture", "mtoon-matcap-texture", "mtoon-outline-texture", "mtoon-uv-mask-texture"]
let MTOON_COLORS = ["mtoon-shade", "mtoon-rim", "mtoon-matcap", "mtoon-outline"]
let MTOON_NUMBERS = ["mtoon-shift", "mtoon-toony", "mtoon-shift-scale", "mtoon-rim-mix", "mtoon-rim-power", "mtoon-rim-lift", "mtoon-outline-width", "mtoon-outline-mix", "mtoon-uv-scroll-x", "mtoon-uv-scroll-y", "mtoon-uv-rotation", "mtoon-gi-equalization"]
fn mtoon_range(key,v) bool => if (key == "mtoon-toony" or key == "mtoon-rim-mix" or key == "mtoon-outline-mix" or key == "mtoon-gi-equalization") v >= 0 and v <= 1
    else if (key == "mtoon-rim-power" or key == "mtoon-outline-width") v >= 0 else true
fn mtoon_queue_valid(n) bool^ {
    let queue = if (n["mtoon-queue"] == null) 0 else n["mtoon-queue"]
    let blend = n["alpha-mode"] == 'blend' or (n["alpha-mode"] == null and n.transparent == true)
    let depth = n["mtoon-zwrite"] == true;
    numeric(queue)^ and queue == floor(queue) and
        (if (not blend) queue == 0 else if (depth) queue >= 0 and queue <= 9 else queue >= -9 and queue <= 0)
}
pub let MAPS = [*STANDARD_MAPS, *PHYSICAL_MAPS, *MTOON_MAPS]
let OUTDOOR_NUMBERS = ["wind-strength","wind-height","wind-frequency","wind-phase","wind-direction",
    "foliage","foliage-thickness","water-amplitude","water-frequency","water-phase","water-direction"]
fn outdoor_range(key,v) bool => if (key=="foliage") v>=0 and v<=1 else if (key=="wind-height") v>0
    else if (contains(["wind-strength","wind-frequency","foliage-thickness","water-amplitude","water-frequency"],key)) v>=0 else true
let PHYSICAL_NUMBERS = ["clearcoat", "clearcoat-roughness", "clearcoat-normal-scale", "sheen", "sheen-roughness", "transmission", "ior", "thickness", "attenuation-distance"]
let PHYSICAL_COLORS = ["sheen-color", "attenuation-color"]
fn physical_range(key, v) bool => if (key == "clearcoat-normal-scale") true else if (key == "ior") v >= 1
    else if (key == "thickness") v >= 0 else if (key == "attenuation-distance") v > 0 else v >= 0 and v <= 1
fn numeric(v) bool^ => t.numeric(v)
fn value(v, fallback) => if (v == null) fallback else v
fn fail(message) error => error("scene: " ++ message)
fn text(v) bool => (v is string or v is symbol) and len(string(v)) > 0
fn color(v) bool^ {
    if (not (v is string)) false
    else if (v == "transparent") true
    else {
        let hex = if (slice(v, 0, 1) == "#") slice(v, 1, len(v)) else v
        contains([3, 4, 6, 8], len(hex)) and all([for (i in ((0 to (len(hex) - 1)) ^ { [] })) contains("0123456789abcdefABCDEF", slice(hex, i, i + 1))])
    }
}
// shader materials (SH1) and simulations (SH5): uniforms, instance attributes and variables take GLSL
// names their host prefix leaves free
let RESERVED = ["position", "normal", "uv", "uv1", "color", "tangent", "instance_matrix", "model_matrix", "view_matrix",
    "projection_matrix", "camera_position", "fragment_color"]
let SIMULATION_RESERVED = ["resolution", "delta", "step_time", "fragment_color"]
let POST_RESERVED = ["color_input", "resolution", "fragment_color", "pass_color", "effect_main",
    "scene_depth", "scene_depth_size", "scene_projection", "scene_inv_projection", "scene_camera_world",
    "scene_camera_position", "scene_half_a", "scene_half_b", "scene_shadow_map", "scene_shadow_matrix",
    "scene_shadow_params", "scene_shadow_size", "scene_shadow_active", "scene_shadow_cascade0",
    "scene_shadow_cascade1", "scene_shadow_cascade2", "scene_shadow_cascade3", "scene_shadow_matrices",
    "scene_shadow_ranges", "scene_shadow_count", "scene_view", "scene_history",
    "scene_history_valid", "scene_sample_index", "scene_previous_depth", "scene_previous_projection", "scene_previous_inv_projection",
    "scene_previous_view", "scene_previous_camera_world"]
let DRAWABLES = ['mesh', 'points', 'sprite', 'line', 'line-segments']
let OBJECT_CHILDREN = ['group', 'lod', 'skeleton', 'camera', 'light', *DRAWABLES, 'particle-emitter', 'resources', 'geometry', 'material', 'texture',
    'animation-clip', 'rigid-body', 'collider', 'physics', 'joint', 'motion-controller', 'environment', 'simulation', 'picture']
let IDENT = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_"
fn glsl_name(k, reserved = RESERVED) bool^ {
    let s = string(k)
    len(s) > 0 and len(s) < 23 and slice(s, 0, 3) != "gl_" and not contains("0123456789", slice(s, 0, 1)) and
        all([for (i in 0 to (len(s) - 1)) contains(IDENT, slice(s, i, i + 1))]) and not contains(reserved, s)
}
// a uniform's playback type: a number, a vector, or a "#rrggbb" color; null for the texture a sampler reads
fn uniform_type(v) any^ => if (numeric(v)) 'number' else if (v is array) 'vector'
    else if (v is string and slice(v, 0, 1) == "#") 'color' else null
fn fields(node) map => map([for (k, v in node where k is string or k is symbol) (string(k), v)])
pub fn nodes(node, depth = 0) array^ {
    let checked_element = if (not (node is element)) raise fail("scene children must be elements")
    let checked = if (depth > 64) raise fail("hierarchy quota exceeded");
    [node, *[for (child in ((content(node)) ^ { [] })) *nodes(child, depth + 1)^]]
}
// Index the spelling bytes so ordinary map-key normalization cannot merge IDs.
fn id_key(id) string^ => string(binary(string(id))^)
fn definition(by_id, reference, kind) element^ {
    let found = by_id[id_key(reference)^];
    if (found == null or name(found) != kind) raise fail("missing " ++ string(kind) ++ " reference") else found
}
// the material a mesh names or holds
// a mesh or emitter's geometry or material: the resource it names, or its one inline child
fn mesh_part(mesh, kind, by_id) element^ {
    let held = [for (c in ((content(mesh)) ^ { [] }) where ((c is element and name(c) == kind) ^ { false })) c]
    if (mesh[string(kind)] != null) definition(by_id, mesh[string(kind)], kind)^
    else if (len(held) != 1) raise fail("mesh requires " ++ string(kind)) else held[0]
}
fn mesh_material(mesh, by_id) element^ => mesh_part(mesh, 'material', by_id)^
// a `uniforms` map of at most 32 entries
fn uniform_map(n) map^ {
    let u = value(n.uniforms, {})
    if (not (u is map) or len([for (k, v in u) k]) > 32) raise fail("shader uniforms must be a map of at most 32 values") else u
}
// a uniform: a GLSL name and numbers, up to 256-number arrays or a "#rrggbb" color; with `samplers`, other text
fn check_uniform(k, v, samplers, reserved = null) bool^ =>
    if (not glsl_name(k, value(reserved, if (samplers) RESERVED else SIMULATION_RESERVED))) raise fail("invalid shader uniform name")
    else if ((uniform_type(v) == 'vector' and (len(v) < 1 or len(v) > 256 or not all([for (x in v) numeric(x)]))) or
        (uniform_type(v) == 'color' and not color(v)) or (uniform_type(v) == null and (not samplers or not text(v))))
        raise fail("invalid shader uniform value") else true
// SH5/SH8: "<simulation>.<variable>" samples a simulation variable's records; other text names a picture or a texture.
// SH16: with `post`, also a postprocessing target, which only effects sample.
fn check_sampler(by_id, v, post = false) bool^ {
    let parts = split(string(v), ".")
    let found = by_id[id_key(v)^]
    if (len(parts) == 1 and found != null and name(found) == 'picture') true
    else if (len(parts) == 1 and found != null and name(found) == 'target')
        (if (post) true else raise fail("only postprocessing effects sample a postprocessing target"))
    else if (len(parts) == 1) { let texture = definition(by_id, v, 'texture')^; true }
    else if (len(parts) != 2 or not contains([for (c in ((content(definition(by_id, parts[0], 'simulation')^)) ^ { [] })) string(c.name)], parts[1]))
        raise fail("shader uniform names no simulation variable") else true
}
// SH10: the host names of a shadow input, single-map or cascaded
let SHADOW_NAMES = ["scene_shadow_map", "scene_shadow_matrix", "scene_shadow_params", "scene_shadow_size", "scene_shadow_active",
    "scene_shadow_cascade0", "scene_shadow_cascade1", "scene_shadow_cascade2", "scene_shadow_cascade3",
    "scene_shadow_matrices", "scene_shadow_ranges", "scene_shadow_count"]
// SH10: `shadow-input` is a boolean, or 'cascaded' for the first cascaded directional light
fn shadow_input(v) bool => v == null or v is bool or v == 'cascaded'
fn check_shader(n, by_id) bool^ {
    let checked_blend = if (n["blend-space"] != null) raise fail("blend-space is not supported by shader materials")
    let checked_outdoor = if (any([for (key in [*OUTDOOR_NUMBERS,"foliage-color","wind-profile","wind-lateral","wind-flutter"]) n[key]!=null]))
        raise fail("outdoor factors require a built-in material")
    let checked_sources = if (not text(n.vertex) or not text(n.fragment)) raise fail("shader material requires vertex and fragment sources")
    let checked_state = if ((n.side != null and not contains(['front', 'back', 'double'], n.side)) or
        any([for (key in ["transparent", "alpha-to-coverage", "clock-input", "shadow-caster", "skin-input", "environment-input", "depth-input", "depth-write", "double-sided-pass"] where n[key] != null) not (n[key] is bool)]) or
        not shadow_input(n["shadow-input"]) or len(content(n)) != 0)
        raise fail("invalid shader material side, transparency or children")
    let checked_double_pass = if (n["double-sided-pass"] == true and (n.transparent != true or n.side != 'double'))
        raise fail("double-sided pass requires transparent double-sided shader material")
    let blend = n["blend-mode"]
    let checked_mode = if (blend != null and not contains(['normal', 'additive'], blend)) raise fail("invalid shader blend mode")
        else if (blend == 'additive' and n.transparent != true) raise fail("shader additive blending requires transparency")
    let checked_shadow_fragment = if (n["shadow-fragment"] != null and not text(n["shadow-fragment"]))
        raise fail("invalid shader shadow fragment")
        else if (n["shadow-fragment"] != null and n["shadow-caster"] != true)
            raise fail("shader shadow fragment requires shadow caster")
    let checked_caster = if (n["shadow-caster"] == true and blend == 'additive')
        raise fail("additive shader shadow caster is unsupported")
    let u = uniform_map(n)^
    let checked_shadow = if (n["shadow-input"] != null and n["shadow-input"] != false and any([for (k, v in u) contains(SHADOW_NAMES, string(k))]))
        raise fail("shader shadow input uniforms are host-owned")
    let checked_environment = if (n["environment-input"] == true and any([for (k, v in u) starts_with(string(k), "scene_environment")]))
        raise fail("shader environment input uniforms are host-owned")
    let checked_clock = if (n["clock-input"] == true and any([for (k, v in u) string(k) == "scene_clock"]))
        raise fail("shader clock input is host-owned")
    // SH18: an after-view picture's content reads the view's depth under the effects' names
    let checked_depth = if (n["depth-input"] == true and any([for (k, v in u) contains(["scene_depth", "scene_depth_size"], string(k))]))
        raise fail("shader depth input uniforms are host-owned")
    let checked_shadow_pass = if (n["shadow-caster"] == true and any([for (k, v in u) string(k) == "scene_shadow_pass"]))
        raise fail("shader shadow caster uniforms are host-owned")
    let skin_names = ["scene_skin_palette", "scene_skin_active", "scene_skin_indices", "scene_skin_weights", "scene_skin_matrix", "scene_skin_bone"]
    let checked_skin = if (n["skin-input"] == true and any([for (k, v in u) contains(skin_names, string(k))]))
        raise fail("shader skin input names are host-owned")
    let checked_values = [for (k, v in u) if (check_uniform(k, v, true)^ and uniform_type(v) == null) check_sampler(by_id, v)^ else true]
    if (len([for (k, v in u where ((uniform_type(v) == null) ^ { false })) k]) > 8) raise fail("shader sampler quota exceeded") else true
}
// SH8: what a picture draws: groups and drawables all the way down (a drawable keeps its own parts)
fn picture_content(n) bool^ => all([for (c in ((content(n)) ^ { [] }))
    if (name(c) == 'group') picture_content(c)^ else (contains(DRAWABLES, name(c)) ^ { false })])
// SH8: an integer texel count from 1 to 4096
fn texels(v) bool^ => numeric(v)^ and v >= 1 and v <= 4096 and floor(v) == v
// SH18: a share of the view's raster in (0, 1]
fn raster_share(v) bool^ => numeric(v)^ and v > 0 and v <= 1
// SH8: a picture, drawn each frame into a texture that materials and effects sample by its ID
fn check_picture(n, all_nodes, by_id) bool^ {
    let inside = nodes(n)^
    let checked_count = if (len([for (c in all_nodes where ((name(c) == 'picture') ^ { false })) c]) > 8)
        raise fail("a scene holds at most eight pictures")
    // a fixed width and height, or (SH18) a `resolution-scale` of the view's raster
    let scaled = n["resolution-scale"] != null
    let checked_shape = if (not text(n.id) or contains(string(n.id), ".") or
        (if (scaled) (not raster_share(n["resolution-scale"])^ or n.width != null or n.height != null)
         else (not texels(n.width)^ or not texels(n.height)^)))
        raise fail("picture requires a unique ID without dots and integer width and height from 1 to 4096, or a resolution-scale in (0, 1]")
    // SH17: 'depth-buffer':false leaves the picture's target without depth; SH18: 'after-view' draws it after the view
    let checked_options = if ((n.mipmaps != null and not (n.mipmaps is bool)) or
        (n["depth-buffer"] != null and not (n["depth-buffer"] is bool)) or (n["after-view"] != null and not (n["after-view"] is bool)) or
        (n.background != null and not color(n.background)))
        raise fail("invalid picture mipmaps flag or background, or depth-buffer or after-view flag")
    let checked_nested = if (any([for (c in ((slice(inside, 1, len(inside))) ^ { [] })) name(c) == 'picture']))
        raise fail("pictures cannot sit inside environments, LODs or pictures")
    let checked_content = if (not picture_content(n)^) raise fail("pictures hold groups and drawables only")
    // the picture's own content draws into its texture, so it cannot also sample it
    let materials = [for (c in inside where ((contains(DRAWABLES, name(c))) ^ { false })) mesh_material(c, by_id)^]
    if (any([for (m in materials where m.type == 'shader') any([for (k, v in uniform_map(m)^) text(v) and string(v) == string(n.id)])]))
        raise fail("a picture's content cannot sample its own picture") else true
}
// SH18: the drawables a depth-input shader material draws, which only an after-view picture may hold
// (pictures never nest, so counting them is enough)
fn depth_material(c, by_id) bool^ {
    let m = mesh_material(c, by_id)^
    m.type == 'shader' and m["depth-input"] == true
}
fn depth_drawn(items, by_id) int^ =>
    sum([0, *[for (c in items where ((contains(DRAWABLES, name(c))) ^ { false })) if (depth_material(c, by_id)^) 1 else 0]])
fn check_depth_inputs(all_nodes, by_id) bool^ {
    let after = [for (c in all_nodes where ((name(c) == 'picture' and c["after-view"] == true) ^ { false })) c]
    if (depth_drawn(all_nodes, by_id)^ != sum([0, *[for (pic in after) depth_drawn(nodes(pic)^, by_id)^]]))
        raise fail("shader depth input requires after-view picture content") else true
}
// SH5: a GPU simulation of one to four variables, stepped toward its numeric `time` uniform; each variable
// has its own shader, or (SH12) the simulation's one `shader` writes `next_<name>` for every variable.
// SH13: its samplers read textures or another simulation's variables, not a picture or itself.
fn check_simulation(n, by_id) bool^ {
    let w = n.width, h = n.height, step = value(n.timestep, 1.0 / 60.0)
    let checked_flags = if (any([for (k in ["field-grid","scratch","linear-filter"] where n[k] != null) not (n[k] is bool)]))
        raise fail("simulation storage flags must be boolean")
    let large = n["field-grid"] == true
    let checked_storage = if ((large or n.scratch == true) and (n.manual != true or n["active-rows"] == true or n["scatter-vertex"] != null))
        raise fail("field-grid and scratch require a manual full-grid simulation")
    let checked_shape = if (not text(n.id) or contains(string(n.id), ".") or not numeric(w) or not numeric(h) or w < 1 or h < 1 or
        floor(w) != w or floor(h) != h or (large and (w > 4096 or h > 4096)) or not numeric(step) or step <= 0 or step > 1)
        raise fail("invalid simulation ID, texture dimensions or timestep")
    // record grids have an area budget, while field grids are limited per axis.
    let max_records = 262144
    let checked_records = if (not large and w * h > max_records)
        raise fail("simulation requires at most " ++ string(max_records) ++ " width × height records")
    let joint = n.shader != null
    let checked_joint = if (joint and not text(n.shader)) raise fail("a simulation shader requires GLSL text")
    let variables = content(n)
    let names = [for (v in variables) string(v.name)]
    let outputs = if (joint) [for (x in names) "next_" ++ x] else []
    let checked_variables = if (len(variables) < 1 or len(variables) > 4) raise fail("simulation requires one to four variable children")
        else if (any([for (v in variables) not glsl_name(v.name, SIMULATION_RESERVED) or (if (joint) v.shader != null else not text(v.shader)) or
            (v.format != null and not contains(["r32f","rg32f","rgba32f"],v.format)) or
            (v.initial != null and (large or not (v.initial is array) or len(v.initial) != w * h * 4 or not all([for (x in v.initial) numeric(x)])))]))
            raise fail("simulation variable requires a GLSL name, a shader unless the simulation has one, and 4 initial numbers per record")
        else if (len(unique(names)) != len(names)) raise fail("duplicate simulation variable")
        else if (any([for (x in names) contains(outputs, x)])) raise fail("simulation variable takes another variable's output name")
    let u = uniform_map(n)^
    let checked_values = [for (k, v in u) if (check_uniform(k, v, true, SIMULATION_RESERVED)^ and (contains(names, string(k)) or contains(outputs, string(k))))
        raise fail("simulation uniform repeats a variable or output name") else true]
    let checked_samplers = [for (k, v in u) if (uniform_type(v)^ == null) check_simulation_sampler(n, by_id, v)^ else true]
    if (not numeric(u.time)) raise fail("simulation requires a numeric time uniform") else true
}
fn check_simulation_sampler(n, by_id, v) bool^ {
    let parts = split(string(v), ".")
    let found = by_id[id_key(v)^]
    if (len(parts) == 1 and found != null and name(found) == 'picture') raise fail("a simulation cannot sample a picture")
    else if (len(parts) == 2 and parts[0] == string(n.id)) raise fail("shader uniform names no simulation variable")
    else check_sampler(by_id, v)^
}
fn display_effect(n) bool => n.domain == 'display' or (n.domain == null and n.type == 'fxaa')
fn opaque_color(v) bool^ {
    if (not color(v) or v == "transparent") false else {
        let hex = if (slice(v, 0, 1) == "#") slice(v, 1, len(v)) else v
        contains([3, 6], len(hex)) or (len(hex) == 4 and contains(["f", "F"], slice(hex, 3, 4))) or
            (len(hex) == 8 and lower(slice(hex, 6, 8)) == "ff")
    }
}
// SH16: a postprocessing target, an RGBA16F texture one effect writes (its `output`) and later effects
// sample by its ID: `resolution-scale` of the postprocessing raster (default 1), or a fixed integer `width` and `height`
fn check_post_target(n) bool^ {
    let w = n.width, h = n.height, scale = n["resolution-scale"]
    let sized = w != null or h != null
    if (not text(n.id) or contains(string(n.id), ".") or (sized and scale != null) or
        (sized and (not numeric(w) or not numeric(h) or w < 1 or h < 1 or w > 4096 or h > 4096 or floor(w) != w or floor(h) != h)) or
        (scale != null and (not numeric(scale) or scale <= 0 or scale > 1)) or (n.mipmaps != null and not (n.mipmaps is bool)))
        raise fail("postprocessing target requires an ID without dots and a resolution-scale in (0, 1] or integer width and height from 1 to 4096")
    else true
}
// SH16: the target IDs an effect's uniforms sample, and whether an effect before `i` writes target `id`
fn sampled_targets(e, ids) any^ => [for (k, v in uniform_map(e)^ where ((text(v) and contains(ids, string(v))) ^ { false })) string(v)]
fn written_before(effects, i: int, id) bool =>
    any([for (j in ((0 to (i - 1)) ^ { [] })) effects[j].output != null and string(effects[j].output) == id])
fn check_effect(n, by_id) bool^ {
    let checked_type = if (not contains(['bloom', 'fxaa', 'shader'], n.type)) raise fail("unknown postprocessing effect")
    let checked_profile = if (n.profile != null and
        (n.type != 'bloom' or not contains(['simple','unreal'],n.profile))) raise fail("invalid unreal bloom profile")
    let checked_unreal_radius = if (n.type == 'bloom' and n.profile == 'unreal' and n.radius != null and
        numeric(n.radius) and n.radius > 1) raise fail("unreal bloom radius must be at most one")
    let checked_domain = if ((n.domain != null and not contains(['linear', 'display'], n.domain)) or
        (n.type == 'bloom' and display_effect(n)) or (n.type == 'fxaa' and not display_effect(n)))
        raise fail("postprocessing requires linear effects before display effects")
    let post_flags = ["sample-sequence", "background-input", "depth-input", "shadow-input", "half-a-input", "half-b-input", "history-input"]
    let checked_flags = if (any([for (k in post_flags where n[k] != null and k != "shadow-input") not (n[k] is bool)]) or
        not shadow_input(n["shadow-input"]))
        raise fail("postprocessing inputs must be boolean")
    let checked_sequence = if (n["sample-sequence"] == true and (n["history-input"] != true or n["half-target"] != null)) raise fail("a sample sequence requires main-chain shader history")
    let checked_target = if (n["half-target"] != null and not contains(['a', 'b'], n["half-target"]))
        raise fail("postprocessing half-target must be a or b")
    // SH16: `output` names the chain's <target> this effect writes instead of the chain color
    let checked_output = if (n.output != null and (not text(n.output) or n["half-target"] != null or n["history-input"] == true))
        raise fail("postprocessing output requires a target ID, without half-target or history-input")
    let checked_inputs = if ((n.type != 'shader' or display_effect(n)) and
        (n["half-target"] != null or n.output != null or any([for (k in post_flags) n[k] != null and n[k] != false])))
        raise fail("postprocessing inputs require a linear shader effect")
    if (n.type == 'shader') {
        let checked_source = if (not text(n.fragment)) raise fail("shader effect requires a fragment source")
        let u = uniform_map(n)^
        let checked_values = [for (k, v in u) if (check_uniform(k, v, true, POST_RESERVED)^ and uniform_type(v) == null) check_sampler(by_id, v, true)^ else true]
        if (len([for (k, v in u where ((uniform_type(v) == null) ^ { false })) k]) > 8) raise fail("shader sampler quota exceeded") else true
    } else {
        let checked_uniforms = if (n.uniforms != null) raise fail("built-in effects take numeric options, not uniforms")
        if (n.type == 'bloom' and any([for (k in ["strength", "threshold", "radius"] where n[k] != null) not numeric(n[k]) or n[k] < 0]))
            raise fail("bloom strength, threshold and radius must be finite nonnegative numbers") else true
    }
}

// Typed streams can use the numeric mask kernels. Other arrays still check
// every item for an admissible real numeric type.
fn geometry_components(values) bool^ =>
    if (values is float[] or values is int[])
        all(values ge -3.4028234e38)^ and all(values le 3.4028234e38)^
    else all([for (x in values) numeric(x)])
fn geometry_indices(values, vertices) bool^ =>
    if (values is int[]) all(values ge 0)^ and all(values lt vertices)^
    else all([for (x in values) numeric(x) and x >= 0 and x < vertices and floor(x) == x])

pub fn check_geometry(n) bool^ {
    let checked_uv_mode = if (n["drawable-uvs"] != null and not contains(['source', 'surface'], n["drawable-uvs"])) raise fail("invalid drawable-uvs mode")
    let checked_type = if (not contains(['box', 'plane', 'buffer'], n.type)) raise fail("unknown geometry type")
    if (n.type == 'buffer') {
        let p = n.positions
        let checked_positions = if (not (p is array) or len(p) == 0 or len(p) % 3 != 0 or len(p) > 786432 or not geometry_components(p)^)
            raise fail("invalid geometry positions")
        let vertices = len(p) / 3
        let checked_arrays = [for (key in ["normals", "uvs", "uvs1", "colors", "tangents", "point-sizes"] where n[key] != null)
            if (not (n[key] is array) or not contains((if (key == "point-sizes") [len(p) / 3] else if (contains(["uvs", "uvs1"], key)) [len(p) / 3 * 2] else if (key == "tangents") [len(p) / 3 * 4] else if (key == "colors") [len(p), len(p) / 3 * 4] else [len(p)]), len(n[key])) or
                not geometry_components(n[key])^) raise fail("invalid geometry components") else true]
        let checked_colors = if (n.colors != null and any([for (x in n.colors) x < 0 or x > 1])) raise fail("vertex color out of range")
        // glTF tangents: a unit direction and a handedness of exactly ±1
        let checked_tangents = if (n.tangents != null and any([for (i in ((0 to (len(p) / 3 - 1)) ^ { [] }), let t = slice(n.tangents, i * 4, i * 4 + 4))
            abs(t[3]) != 1 or abs(t[0] * t[0] + t[1] * t[1] + t[2] * t[2] - 1) > 0.01])) raise fail("invalid geometry tangent")
        let checked_indices = if (n.indices != null and (not (n.indices is array) or not geometry_indices(n.indices, vertices)^))
            raise fail("geometry index out of bounds")
        let checked_sizes = if (n["point-sizes"] != null and any([for (x in n["point-sizes"]) x <= 0])) raise fail("point-sizes needs one positive number per vertex")
        let skin = n["skin-indices"], weights = n["skin-weights"]
        let checked_skin = if (skin != null or weights != null) {
            if (not (skin is array) or not (weights is array) or len(skin) != vertices * 4 or len(weights) != len(skin) or
                not all([for (x in skin) numeric(x) and x >= 0 and x < 256 and floor(x) == x]) or
                not all([for (x in weights) numeric(x) and x >= 0 and x <= 1]) or
                not all([for (i in ((0 to (vertices - 1)) ^ { [] })) abs(sum(slice(weights, i * 4, i * 4 + 4)) - 1.0) <= 0.00001]))
                raise fail("invalid skin indices or weights") else true
        } else true
        let morph = n["morph-positions"], normals = n["morph-normals"]
        let checked_morph = if (morph != null or normals != null) {
            if (not (morph is array) or len(morph) == 0 or len(morph) % len(p) != 0 or
                len(morph) > MORPH_COMPONENT_LIMIT or len(morph) / len(p) > animation.COMPONENT_LIMIT or not all([for (x in morph) numeric(x)]) or
                (normals != null and (not (normals is array) or len(normals) != len(morph) or not all([for (x in normals) numeric(x)]))))
                raise fail("invalid relative morph targets") else true
        } else true
        // SH9: named per-vertex streams for shader materials share locations 8–13 with skin and morph lanes
        let attributes = n.attributes
        let checked_attributes = if (attributes == null) true
            else if (not (attributes is map) or len([for (k, v in attributes) k]) > 6 or skin != null or morph != null)
            raise fail("geometry attributes need a buffer geometry without skin or morph data and at most 6 streams")
            else if (any([for (k, v in attributes) not glsl_name(k) or not (v is array) or len(v) < vertices or
                len(v) > 4 * vertices or len(v) % vertices != 0 or not geometry_components(v)^]))
            raise fail("a geometry attribute needs 1 to 4 numbers per vertex under a GLSL name") else true
        true
    } else if (n.attributes != null) {
        raise fail("geometry attributes need a buffer geometry without skin or morph data and at most 6 streams")
    } else {
        let size = value(n.size, [1.0, 1.0, 1.0])
        if (not t.vector(size, 3) or not all([for (x in size) x > 0])) raise fail("invalid primitive size") else true
    }
}
// a drawable or emitter's geometry and material: each either one inline child or one resource reference
fn parts(n, children, by_id) bool^ {
    let geometries = [for (c in children where ((name(c) == 'geometry') ^ { false })) c]
    let materials = [for (c in children where ((name(c) == 'material') ^ { false })) c]
    let checked_geometry = if (n.geometry != null) {
        let d = definition(by_id, n.geometry, 'geometry')^
        if (len(geometries) != 0) raise fail("duplicate mesh geometry") else true
    } else if (len(geometries) != 1) raise fail("mesh requires geometry") else true
    if (n.material != null) {
        let d = definition(by_id, n.material, 'material')^
        if (len(materials) != 0) raise fail("duplicate mesh material") else true
    } else if (len(materials) != 1) raise fail("mesh requires material") else true
}
fn check_node(n, all_nodes, by_id) bool^ {
    let checked_element = if (not (n is element)) raise fail("scene children must be elements")
    let kind = name(n)
    let checked_kind = if (not contains(['scene', 'group', 'lod', 'skeleton', 'bone', 'bone-group', 'camera', 'light', *DRAWABLES, 'resources', 'geometry', 'collision-geometry', 'material', 'texture', 'animation-clip', 'keyframe-track', 'physics', 'rigid-body', 'collider', 'joint', 'motion-controller', 'motion-state', 'environment', 'fog', 'simulation', 'variable', 'picture', 'postprocessing', 'effect', 'target', *particles.KINDS], kind))
        raise fail("unknown scene element")
    let checked_refs = [for (key in (if (kind == 'scene') ["camera", "environment"] else if (contains(DRAWABLES, kind)) ["geometry", "material", "skeleton"]
        else if (kind == 'particle-emitter') ["geometry", "material", "surface"] else if (kind == 'material') ["texture", *MAPS] else []) where n[key] != null)
        if (not text(n[key])) raise fail("resource reference requires text") else true]
    let checked_vectors = [for (key in ["position", "rotation", "scale", "target", "up"] where n[key] != null)
        if (not t.vector(n[key], 3) or (key == "scale" and any([for (x in n[key]) x == 0])))
            raise fail("invalid object transform") else true]
    let checked_quaternion = if (n.quaternion != null and (not t.vector(n.quaternion, 4) or sum([for (q in n.quaternion) q * q]) == 0))
        raise fail("invalid object quaternion")
    let checked_matrix = if (n.matrix != null and (not t.affine(n.matrix) or n.position != null or n.rotation != null or n.scale != null or n.quaternion != null))
        raise fail("matrix and TRS transforms are exclusive")
    let checked_bind = if (n["inverse-bind-matrix"] != null and (kind != 'bone' or not t.affine(n["inverse-bind-matrix"])))
        raise fail("invalid authored inverse bind matrix")
    let color_key = if (kind == 'scene' or kind == 'environment') "background" else "color"
    let checked_color = if ((contains(['scene', 'environment', 'material', 'light'], kind) and n[color_key] != null and not color(n[color_key])) or
        (kind == 'light' and n["ground-color"] != null and not color(n["ground-color"]))) raise fail("invalid color")
    let checked_visible = if (n.visible != null and not (n.visible is bool)) raise fail("invalid visibility")
    let checked_depth_write = if (kind == 'material' and n["depth-write"] != null and not (n["depth-write"] is bool))
        raise fail("invalid material depth-write flag")
    let checked_linear_transparency = if (kind == 'scene' and n["linear-transparency"] != null and not (n["linear-transparency"] is bool))
        raise fail("invalid linear transparency flag")
    let checked_culling = if ((kind == 'scene' or contains(DRAWABLES,kind)) and n["frustum-culling"] != null and not (n["frustum-culling"] is bool)) raise fail("invalid frustum-culling flag")
    let checked_bounds = if (contains(DRAWABLES,kind) and n.bounds != null and
        (not t.vector(n.bounds,6) or any([for (i in 0 to 2) n.bounds[i] > n.bounds[i+3]]))) raise fail("bounds requires six ordered finite numbers")
    let checked_tone = if (kind == 'scene' and ((n["tone-mapping"] != null and not contains(['none', 'neutral', 'aces'], n["tone-mapping"])) or
        (n.exposure != null and (not numeric(n.exposure) or n.exposure <= 0)))) raise fail("invalid tone mapping or exposure")
    // the environment that lights the scene is an <environment> named by id
    let checked_lighting = if (kind == 'scene' and n.environment != null) definition(by_id, n.environment, 'environment')^
    let checked_intensity = if (kind == 'scene' and n["environment-intensity"] != null and
        (not numeric(n["environment-intensity"]) or n["environment-intensity"] < 0)) raise fail("invalid environment intensity")
    let checked_density = if (kind == 'scene' and n["max-pixel-ratio"] != null and
        (not numeric(n["max-pixel-ratio"]) or n["max-pixel-ratio"] <= 0)) raise fail("max-pixel-ratio must be a positive number")
    // SH17: antialias:false renders the scene into single-sample targets
    let checked_antialias = if (kind == 'scene' and n.antialias != null and not (n.antialias is bool))
        raise fail("scene antialias must be a boolean")
    let children = content(n)
    let allowed = if (kind == 'scene') ['fog', 'postprocessing', *OBJECT_CHILDREN]
        else if (kind == 'group' or kind == 'rigid-body') OBJECT_CHILDREN
        else if (kind == 'lod') ['group']
        else if (kind == 'postprocessing') ['effect', 'target']
        else if (kind == 'simulation') ['variable'] else if (kind == 'picture') ['group', *DRAWABLES]
        else if (kind == 'environment') ['group', 'lod', 'light', *DRAWABLES, 'resources', 'geometry', 'material', 'texture']
        else if (kind == 'skeleton' or kind == 'bone' or kind == 'bone-group') ['bone', 'bone-group']
        else if (kind == 'resources') ['geometry', 'collision-geometry', 'material', 'texture', 'environment']
        else if (kind == 'animation-clip') ['keyframe-track'] else if (kind == 'motion-controller') ['motion-state']
        else if (contains(DRAWABLES, kind)) ['geometry', 'material'] else if (kind == 'material') ['texture']
        else if (kind == 'particle-emitter') ['geometry', 'material', *particles.CONTROLS]
        else if (kind == 'particle-collision') ['particle-plane', 'particle-sphere'] else []
    let checked_children = if (any([for (child in children) not (child is element) or not contains(allowed, name(child))])) raise fail("invalid scene child")
    let checked_lod = if (kind == 'lod') {
        let distances=n.distances, hysteresis=value(n.hysteresis,0.1)
        let checked_distances=if (not (distances is array) or len(distances)<1 or len(distances)>16 or len(distances)!=len(children) or
            not all([for (d in distances) numeric(d)]) or distances[0]!=0 or
            any([for (i in ((1 to (len(distances)-1)) ^ { [] })) distances[i]<=distances[i-1]])) raise fail("LOD requires ordered distances starting at zero, matching its groups")
        let checked_hysteresis=if (not numeric(hysteresis) or hysteresis<0 or hysteresis>=0.5) raise fail("LOD hysteresis must be in [0,0.5)")
        let checked_content=if (any([for (child in nodes(n)^) not contains(['lod','group','resources','geometry','material','texture',*DRAWABLES],name(child))])) raise fail("LOD levels accept geometric content only")
        true
    }
    let checked_uv = if (kind == 'texture' and
        ((n["uv-set"] != null and (not numeric(n["uv-set"]) or not contains([0, 1], n["uv-set"]))) or
         (n["uv-transform"] != null and not t.vector(n["uv-transform"], 6))))
        raise fail("texture requires uv-set 0 or 1 and a six-number UV transform")
    if (kind == 'fog') {
        let near=value(n.near,0.0),far=value(n.far,1000.0),density=value(n.density,0.002),falloff=value(n.falloff,0.1)
        let checked_distance_mode = if (n["distance-mode"] != null and not contains(['radial','view'],n["distance-mode"]))
            raise fail("invalid fog distance mode")
        if (not contains(['linear','exp2','height'],n.type) or (n.color!=null and not color(n.color)) or
            not numeric(near) or near<0 or not numeric(far) or far<=near or not numeric(density) or density<0 or
            not numeric(falloff) or falloff<0 or (n.height!=null and not numeric(n.height))) raise fail("invalid fog type, color or range") else true
    } else if (kind == 'effect') check_effect(n, by_id)^
    else if (kind == 'target') check_post_target(n)^
    else if (kind == 'postprocessing') {
        let children = (content(n)) ^ { [] }
        let effects = [for (c in children where ((name(c) == 'effect') ^ { false })) c]
        let ids = [for (c in children where ((name(c) == 'target') ^ { false })) string(c.id)]
        if (len(effects) > 16) raise fail("postprocessing requires at most sixteen effect children")
        else if (len(ids) > 16) raise fail("postprocessing holds at most sixteen targets")
        // SH16: every target has one writer, and only effects after it sample it
        else if (any([for (e in effects where e.output != null) not contains(ids, string(e.output))]))
            raise fail("postprocessing output names no target of the chain")
        else if (any([for (id in ids) len([for (e in effects where ((e.output != null and string(e.output) == id) ^ { false })) e]) != 1]))
            raise fail("postprocessing target requires exactly one writer")
        else if (any([for (i, e in effects) any([for (id in sampled_targets(e, ids)^) not written_before(effects, i, id)])]))
            raise fail("postprocessing targets are sampled only by effects after their writer")
        else if (any([for (i in ((1 to (len(effects) - 1)) ^ { [] })) not display_effect(effects[i]) and
            any([for (j in 0 to (i - 1)) display_effect(effects[j])])]))
            raise fail("postprocessing requires linear effects before display effects")
        else if (any([for (i, effect in effects, slot in ['a', 'b']
            where effect[if (slot == 'a') "half-a-input" else "half-b-input"] == true)
            effect["half-target"] == slot or not any([for (j in ((0 to (i - 1)) ^ { [] })) effects[j]["half-target"] == slot])]))
            raise fail("postprocessing half inputs must name an earlier different target")
        // one history per target (the main chain, a, b); a half target with one has no other writer, so its
        // previous content is that effect's last output
        else if (any([for (slot in [null, 'a', 'b'])
            len([for (effect in effects where effect["history-input"] == true and effect["half-target"] == slot) effect]) > 1]))
            raise fail("postprocessing history input allows one shader effect per target")
        else if (any([for (slot in ['a', 'b'] where any([for (effect in effects) effect["history-input"] == true and effect["half-target"] == slot]))
            len([for (effect in effects where effect["half-target"] == slot) effect]) > 1]))
            raise fail("postprocessing history target must have one writer") else true
    } else if (kind == 'animation-clip') {
        if (not text(n.id) or len(children) == 0 or len(children) > 1024 or
            (n.duration != null and not numeric(n.duration)) or
            (n.autoplay != null and not (n.autoplay is bool)) or (n.additive != null and not (n.additive is bool)))
            raise fail("invalid animation clip") else true
    } else if (kind == 'keyframe-track') {
        if (not animation.valid_track(n)) raise fail("invalid animation track")
        else {
            let path = split(n.path, ".")
            let target = by_id[id_key(path[0])^]
            // SH2/SH5: `<material or simulation>.uniforms.<name>` or `<mesh>.material.uniforms.<name>` drives a uniform
            let uniform_at = if (len(path) == 3 and path[1] == "uniforms") 1
                else if (len(path) == 4 and path[1] == "material" and path[2] == "uniforms") 2 else 0
            if (len(path) < 2 or len(path) > (if (uniform_at > 0) 4 else 3) or target == null) raise fail("invalid animation target")
            else if (uniform_at > 0) {
                let owner = if (uniform_at == 1) target else if (not contains(DRAWABLES, name(target))) raise fail("invalid material animation path")
                    else mesh_material(target, by_id)^
                let uniforms_owner = name(owner) == 'simulation' or (contains(['material', 'effect'], name(owner)) and owner.type == 'shader')
                let authored = if (not uniforms_owner or owner.uniforms == null) null else owner.uniforms[path[len(path) - 1]]
                let expected = if (authored == null) null else uniform_type(authored)
                let components = len(n.values) / len(n.times)
                if (expected == null or n.type != expected or components > 16 or
                    components != (if (expected == 'number') 1 else if (expected == 'color') 3 else len(authored)))
                    raise fail("invalid animation binding type or components") else true
            } else {
                let property = path[len(path) - 1]
                let nested = len(path) == 3
                let checked_matrix = if (target.matrix != null and contains(["position", "scale", "quaternion"], property)) raise fail("cannot animate matrix node TRS")
                let checked_material = if (nested and (not contains(DRAWABLES, name(target)) or path[1] != "material")) raise fail("invalid material animation path")
                let kind = if (nested) 'material' else name(target)
                let owner = if (nested) mesh_material(target, by_id)^ else target
                let material_type = if (kind == 'material' and contains(["opacity", "color", "emissive"], property))
                    (if (contains(["color", "emissive"], property)) 'color' else 'number')
                    else if (kind == 'material' and contains(['standard', 'physical'], owner.type) and contains(["metalness", "roughness"], property)) 'number'
                    else if (kind == 'material' and owner.type!='shader' and contains(OUTDOOR_NUMBERS,property)) 'number'
                    else if (kind == 'material' and contains(['standard','physical'],owner.type) and property=="foliage-color") 'color'
                    else if (kind == 'material' and owner.type == 'physical' and property == "fresnel-rim") 'vector'
                    else if (kind == 'material' and owner.type == 'physical' and contains(PHYSICAL_NUMBERS, property)) 'number'
                    else if (kind == 'material' and owner.type == 'physical' and contains(PHYSICAL_COLORS, property)) 'color' else null
                let expected = if (material_type != null) material_type else if (contains(["position", "scale"], property)) 'vector'
                    else if (kind == 'sprite' and contains(["size","center"],property)) 'vector'
                    else if ((kind == 'points' and property == "size") or (contains(['line','line-segments'],kind) and property == "width")) 'number'
                    else if (property == "quaternion") 'quaternion' else if (property == "visible") 'bool'
                    else if (property == "name") 'string' else if (property == "color" and contains(['material', 'light', 'fog'], kind)) 'color'
                    else if (kind == 'scene' and property == "background") 'color'
                    else if (kind == 'scene' and property == "environment-intensity") 'number'
                    else if (property == "morph-weights" and kind == 'mesh') 'vector'
                    else if ((kind == 'effect' and target.type == 'bloom' and contains(["strength", "threshold", "radius"], property)) or
                        (property == "opacity" and kind == 'material') or (contains(["intensity", "distance", "angle", "penumbra", "decay"], property) and kind == 'light') or
                        (contains(["fov", "near", "far", "aspect", "view_height"], property) and kind == 'camera')) 'number' else null
                let components = len(n.values) / len(n.times)
                if (expected == null or n.type != expected or
                    (contains(["position", "scale", "fresnel-rim"], property) and components != 3) or
                    (kind == 'sprite' and contains(["size","center"],property) and components != 2) or
                    (property == "morph-weights" and (target["morph-weights"] == null or components != len(target["morph-weights"]))))
                    raise fail("invalid animation binding type or components") else true
            }
        }
    } else if (kind == 'camera') {
        let fov = value(n.fov, 50.0), near = value(n.near, 0.1), far = value(n.far, 1000.0)
        if (not contains(['perspective','orthographic'],n.type) or not numeric(fov) or fov <= 0 or fov >= 180 or not numeric(near) or (if (n.type == 'orthographic') near < 0 else near <= 0) or
            (n.view_height!=null and (not numeric(n.view_height) or n.view_height<=0)) or
            (n["infinite-far"] != null and not (n["infinite-far"] is bool)) or (n["infinite-far"] == true and n.type != 'perspective') or
            not numeric(far) or (n["infinite-far"] != true and far <= near) or (n.aspect != null and (not numeric(n.aspect) or n.aspect <= 0)))
            raise fail("invalid scene camera") else true
    } else if (kind == 'motion-controller') {
        // Lambda_Pkg_Motion.md §9.2: unique state names; `state` and every `next` name a state
        let names = [for (st in children) string(st.name)]
        if (not text(n.id) or len(children) == 0 or len(children) > 64 or len(unique(names)) != len(names) or
            (n.fade != null and (not numeric(n.fade) or n.fade < 0)) or (n.cue != null and not numeric(n.cue)) or
            (n.state != null and not contains(names, string(n.state))) or
            any([for (st in children) st.next != null and not contains(names, string(st.next))]))
            raise fail("invalid motion controller") else true
    } else if (kind == 'motion-state') {
        // a state's clip is an animation-clip that no other state uses and that does not autoplay
        let clip = by_id[id_key(n.clip)^]
        let users = [for (c in all_nodes where ((name(c) == 'motion-state' and string(c.clip) == string(n.clip)) ^ { false })) c]
        if (not text(n.name) or not text(n.clip) or clip == null or name(clip) != 'animation-clip' or clip.autoplay == true or len(users) != 1 or
            (n.loop != null and not contains(["repeat", "once", "pingpong"], string(n.loop))) or
            (n.fade != null and (not numeric(n.fade) or n.fade < 0)) or (n["time-scale"] != null and not numeric(n["time-scale"])))
            raise fail("invalid motion state") else true
    } else if (kind == 'environment') {
        // an environment is a scene of its own, captured from its origin: no cameras and no nested environments
        let inside = nodes(n)^
        let near = value(n.near, 0.1), far = value(n.far, 100.0)
        if (any([for (c in ((slice(inside, 1, len(inside))) ^ { [] })) contains(['camera', 'environment'], name(c))]))
            raise fail("environments cannot hold cameras or environments")
        else if (any([for (c in inside) name(c) == 'picture'])) raise fail("pictures cannot sit inside environments, LODs or pictures")
        else if (any([for (c in inside) name(c) == 'light' and c["cast-shadow"] == true])) raise fail("environment lights cannot cast shadows")
        // an image environment takes its light from `src` (a Radiance HDR file) instead of content
        else if (n.src != null and (not (n.src is string) or len(n.src) == 0 or len(inside) > 1))
            raise fail("an image environment names a file and holds no content")
        else if (not numeric(near) or not numeric(far) or near <= 0 or far <= near) raise fail("invalid environment background or clip planes")
        else true
    } else if (kind == 'geometry') check_geometry(n)^
    else if (kind == 'material' and n.type == 'shader') check_shader(n, by_id)^
    else if (kind == 'simulation') check_simulation(n, by_id)^
    else if (kind == 'picture') check_picture(n, all_nodes, by_id)^
    else if (kind == 'material') {
        let checked_type = if (not contains(['basic', 'lambert', 'standard', 'physical'], n.type)) raise fail("unknown material type")
        let checked_mtoon = if ((n.mtoon != null and not (n.mtoon is bool)) or
            (n.mtoon == true and n.type != 'standard') or
            (n.mtoon != true and (n["mtoon-zwrite"] != null or n["mtoon-queue"] != null or n["mtoon-outline-mode"] != null or
                any([for (key in [*MTOON_COLORS,*MTOON_NUMBERS]) n[key] != null]))) or
            (n["mtoon-outline-mode"] != null and not contains(['none','world','screen'],n["mtoon-outline-mode"])) or
            (n["mtoon-zwrite"] != null and not (n["mtoon-zwrite"] is bool)) or not mtoon_queue_valid(n)^ or
            any([for (key in MTOON_COLORS where n[key] != null) not color(n[key])]) or
            any([for (key in MTOON_NUMBERS where n[key] != null) not numeric(n[key]) or not mtoon_range(key,n[key])]))
            raise fail("invalid MToon shading factors")
        let checked_outdoor = [for (key in OUTDOOR_NUMBERS where n[key]!=null)
            if (not numeric(n[key]) or not outdoor_range(key,n[key]) or
                (not starts_with(key,"wind-") and not contains(['standard','physical'],n.type))) raise fail("invalid outdoor material factor or model") else true]
        let checked_wind_profile = if (n["wind-profile"] != null and
            not contains(['quadratic','gust','gust-linear','gust-flutter'],n["wind-profile"])) raise fail("invalid wind profile")
        let checked_gust = [for (key in ["wind-lateral","wind-flutter"] where n[key] != null)
            if (not numeric(n[key]) or n[key] < 0) raise fail("invalid gust wind factors") else true]
        let checked_foliage_color = if (n["foliage-color"]!=null and (not contains(['standard','physical'],n.type) or not color(n["foliage-color"]))) raise fail("invalid foliage color")
        let checked_fresnel = if (n["fresnel-rim"] != null and
            (n.type != 'physical' or not t.vector(n["fresnel-rim"],3) or any([for (v in n["fresnel-rim"]) v < 0])))
            raise fail("invalid physical fresnel rim")
        let checked_pbr = [for (key in ["metalness", "roughness"] where n[key] != null)
            if (not contains(['standard', 'physical'], n.type) or not numeric(n[key]) or n[key] < 0 or n[key] > 1) raise fail("invalid material metalness or roughness") else true]
        let checked_physical = [for (key in PHYSICAL_NUMBERS where n[key] != null)
            if (n.type != 'physical' or not numeric(n[key]) or not physical_range(key, n[key]))
                raise fail("invalid physical material factor") else true]
        let checked_physical_colors = [for (key in PHYSICAL_COLORS where n[key] != null)
            if (n.type != 'physical' or not color(n[key])) raise fail(if (key == "sheen-color") "invalid sheen color" else "invalid attenuation color") else true]
        // glTF alpha coverage and optical transmission are independent; depth-only has no color to transmit.
        let checked_transmission_coverage = if ((n.transmission != null or n["transmission-texture"] != null) and n.depth_only == true)
            raise fail("transmission requires color output")
        let checked_opacity = if (n.opacity != null and (not numeric(n.opacity) or n.opacity < 0 or n.opacity > 1)) raise fail("invalid material opacity")
        let checked_transparent = if (n.transparent != null and not (n.transparent is bool)) raise fail("invalid transparency")
        let checked_depth = if (n.depth_only!=null and (not (n.depth_only is bool) or n.depth_only and (n.transparent==true or n.opacity!=null and n.opacity!=1)))
            raise fail("depth-only materials must be opaque")
        let checked_blend = if (n["blend-space"] != null and not contains(["linear", "srgb"], string(n["blend-space"]))) raise fail("invalid material blend space")
        let checked_alpha = if (n["alpha-mode"] != null and not contains(['opaque', 'blend', 'mask'], n["alpha-mode"])) raise fail("invalid material alpha mode")
        let checked_cutoff = if (n["alpha-cutoff"] != null and (not numeric(n["alpha-cutoff"]) or n["alpha-cutoff"] <= 0 or n["alpha-cutoff"] > 1))
            raise fail("invalid material alpha cutoff")
        // the maps of a standard material each name a texture
        let checked_maps = [for (key in MAPS where n[key] != null)
            if (not contains(['standard', 'physical'], n.type)) raise fail("texture maps require a standard material")
            else if (contains(PHYSICAL_MAPS, key) and n.type != 'physical') raise fail("extension maps require a physical material")
            else if (contains(MTOON_MAPS, key) and n.mtoon != true) raise fail("MToon maps require an MToon material")
            else definition(by_id, n[key], 'texture')^]
        let checked_strengths = if ((n["normal-scale"] != null and not numeric(n["normal-scale"])) or
            (n["occlusion-strength"] != null and (not numeric(n["occlusion-strength"]) or n["occlusion-strength"] < 0 or n["occlusion-strength"] > 1)))
            raise fail("invalid material normal scale or occlusion strength")
        let checked_side = if (n.side != null and not contains(['front', 'back', 'double'], n.side)) raise fail("invalid material side")
        let checked_emissive = if ((n.emissive != null and not color(n.emissive)) or
            (n["emissive-intensity"] != null and (not numeric(n["emissive-intensity"]) or n["emissive-intensity"] < 0)))
            raise fail("invalid material emission")
        let checked_texture = if (n.texture != null) {
            let d = definition(by_id, n.texture, 'texture')^
            if (len(children) != 0) raise fail("duplicate material texture") else true
        } else if (len(children) > 1) raise fail("duplicate material texture") else true
        true
    } else if (kind == 'light') {
        let checked_decay = if (n.decay != null and (not numeric(n.decay) or n.decay < 0))
            raise fail("invalid light decay")
        let checked_shadow_interval = if (n["shadow-update-interval"] != null and
            (not numeric(n["shadow-update-interval"]) or n["shadow-update-interval"] < 0))
            raise fail("invalid shadow update interval")
        if (not contains(['ambient', 'directional', 'point', 'spot', 'hemisphere'], n.type) or (n.intensity != null and (not numeric(n.intensity) or n.intensity < 0)) or
            (n.distance != null and (not numeric(n.distance) or n.distance < 0)) or
            (n.angle != null and (not numeric(n.angle) or n.angle <= 0 or n.angle > 1.5707963267948966)) or
            (n.penumbra != null and (not numeric(n.penumbra) or n.penumbra < 0 or n.penumbra > 1)))
            raise fail("invalid light")
        // shadows (SP3: lights opt in)
        else if ((n["cast-shadow"] != null and not (n["cast-shadow"] is bool)) or
            (n["shadow-map-size"] != null and (not numeric(n["shadow-map-size"]) or floor(n["shadow-map-size"]) != n["shadow-map-size"] or
                n["shadow-map-size"] < 512 or n["shadow-map-size"] > 4096)) or
            (n["shadow-intensity"] != null and (not numeric(n["shadow-intensity"]) or n["shadow-intensity"] < 0 or n["shadow-intensity"] > 1)) or
            any([for (key in ["shadow-bias", "shadow-normal-bias"] where n[key] != null) not numeric(n[key])]) or
            (n["shadow-softness"] != null and (not numeric(n["shadow-softness"]) or n["shadow-softness"] < 0 or n["shadow-softness"] > 16)) or
            (n["shadow-extent"] != null and (not numeric(n["shadow-extent"]) or n["shadow-extent"] < 0)))
            raise fail("invalid light shadow")
        else if ((n["shadow-cascades"]!=null and (not numeric(n["shadow-cascades"]) or n["shadow-cascades"]<1 or n["shadow-cascades"]>4 or floor(n["shadow-cascades"])!=n["shadow-cascades"] or (n.type!='directional' and n["shadow-cascades"]!=1))) or
            (n["shadow-distance"]!=null and (not numeric(n["shadow-distance"]) or n["shadow-distance"]<=0)) or
            (n["shadow-split"]!=null and (not numeric(n["shadow-split"]) or n["shadow-split"]<0 or n["shadow-split"]>1)) or
            (n["shadow-transition"]!=null and (not numeric(n["shadow-transition"]) or n["shadow-transition"]<0 or n["shadow-transition"]>0.25))) raise fail("invalid directional shadow cascades")
        else if (n["cast-shadow"] == true and not contains(['directional', 'point', 'spot'], n.type))
            raise fail("cast-shadow requires a directional, point or spot light")
        // SP5: cube maps stay within 1024 texels a face
        else if (n.type == 'point' and n["shadow-map-size"] != null and n["shadow-map-size"] > 1024)
            raise fail("point-light shadow maps are at most 1024 texels")
        else true
    } else if (kind == 'texture') {
        let checked_source = if (not (n.src is string) or len(n.src) == 0) raise fail("texture requires source")
        let checked_raster_size = [for (key in ["width", "height"] where n[key] != null)
            if (not numeric(n[key]) or n[key] < 1 or floor(n[key]) != n[key]) raise fail("invalid SVG texture dimensions") else true]
        let checked_space = if (n["color-space"] != null and not contains(['srgb', 'linear'], n["color-space"])) raise fail("invalid texture color space")
        let checked_size = if (n["max-size"] != null and ((not numeric(n["max-size"]) or floor(n["max-size"]) != n["max-size"]) or n["max-size"] < 1 or n["max-size"] > 4096))
            raise fail("texture max-size must be an integer in 1..4096")
        let checked_anisotropy = if (n.anisotropy != null and (not numeric(n.anisotropy) or n.anisotropy < 0 or (n.anisotropy > 0 and n.anisotropy < 1)))
            raise fail("texture anisotropy must be zero (GPU maximum) or at least one")
        let checked_mipmaps = if (n.mipmaps != null) {
            if (not (n.mipmaps is array) or len(n.mipmaps) < 1 or len(n.mipmaps) > 12 or
                any([for (src in n.mipmaps) not (src is string) or len(src) == 0]) or
                not contains([9984, 9985, 9986, 9987], n["min-filter"]))
                raise fail("texture mipmaps require image sources and a mipmap min-filter") else true
        }
        let checked_sampler = [for (key in ["wrap-s", "wrap-t", "min-filter", "mag-filter"] where n[key] != null)
            if (not contains(if (key == "wrap-s" or key == "wrap-t") [10497, 33071, 33648]
                else if (key == "min-filter") [9728, 9729, 9984, 9985, 9986, 9987] else [9728, 9729], n[key]))
                raise fail("invalid texture sampler") else true]
        true
    } else if (kind == 'particle-emitter') {
        let checked_parts = parts(n, children, by_id)^
        let checked_surface = if (n.surface != null) definition(by_id, n.surface, 'geometry')^
        particles.check_emitter(n, children, mesh_material(n, by_id)^, mesh_part(n, 'geometry', by_id)^)^
    } else if (contains(particles.KINDS, kind)) particles.check_control(n)^
    else if (contains(DRAWABLES, kind)) {
        let checked_parts = parts(n, children, by_id)^
        let checked_instances = if (n.instances != null and (not (n.instances is array) or len(n.instances) > INSTANCE_LIMIT or
            not all([for (m in n.instances) t.affine(m)]))) raise fail("invalid instance matrices")
        let checked_skeleton = if (n.skeleton != null) {
            let rig = definition(by_id, n.skeleton, 'skeleton')^
            let bones = [for (b in nodes(rig)^ where ((name(b) == 'bone') ^ { false })) b]
            if (len(bones) == 0 or len(bones) > 256 or n.instances != null or
                (n["instance-count"] != null and n["instance-count"] != 1)) raise fail("invalid skeleton or skinned instances") else true
        } else true
        let checked_render_order = if (n["render-order"] != null and not numeric(n["render-order"]))
            raise fail("invalid mesh render order") else true
        let checked_shadows = if (any([for (key in ["cast-shadow", "receive-shadow"] where n[key] != null) not (n[key] is bool)]))
            raise fail("invalid mesh shadow flags")
        let checked_shadow_distance = if (n["shadow-cull-distance"] != null and
            (not numeric(n["shadow-cull-distance"]) or n["shadow-cull-distance"] < 0)) raise fail("invalid shadow cull distance")
        let checked_weights = if (n["morph-weights"] != null and
            (not (n["morph-weights"] is array) or len(n["morph-weights"]) < 1 or len(n["morph-weights"]) > animation.COMPONENT_LIMIT or
            not all([for (x in n["morph-weights"]) numeric(x)]))) raise fail("invalid morph weights")
        // SH3: a shader mesh may draw instances its vertex shader places, with named per-instance numbers
        let drawn_with = mesh_material(n, by_id)^
        let drawn_geometry = mesh_part(n, 'geometry', by_id)^
        let checked_drawable_attributes = if (kind != 'mesh' and drawn_geometry.attributes != null)
            raise fail("geometry attributes require triangle meshes")
        let checked_drawable_material = if (kind != 'mesh' and (drawn_with.type != 'basic' or drawn_with.depth_only == true or
            n.skeleton != null or n["morph-weights"] != null or drawn_geometry["skin-indices"] != null or drawn_geometry["morph-positions"] != null))
            raise fail("drawables require basic color without deformation")
        let checked_drawable_shadows = if (kind != 'mesh' and (n["cast-shadow"] == true or n["receive-shadow"] == true)) raise fail("unlit drawables do not cast or receive shadows")
        let checked_size_mode = if (kind != 'mesh' and n["size-mode"] != null and not contains(['screen','world'], n["size-mode"])) raise fail("size-mode must be screen or world")
        let size = value(n.size, if (kind == 'sprite') [1.0,1.0] else 1.0)
        let checked_size = if (kind == 'sprite') {
            if (not t.vector(size,2) or any([for (v in size) v <= 0]) or (n.center != null and not t.vector(n.center,2))) raise fail("sprite size must be positive and its center finite") else true
        } else if (kind == 'points' and (not numeric(size) or size <= 0)) raise fail("drawable size must be positive")
        let width = value(n.width,1.0)
        let checked_width = if (contains(['line','line-segments'],kind) and (not numeric(width) or width <= 0)) raise fail("drawable width must be positive")
        // leave unsupported slots to material validation before resolving their UV streams.
        let map_textures = if (drawn_with.type == 'shader') [] else [
            *[for (key in (if (drawn_with.type == 'physical') ["texture", *STANDARD_MAPS, *PHYSICAL_MAPS] else if (drawn_with.type == 'standard') ["texture", *STANDARD_MAPS, *(if (drawn_with.mtoon == true) MTOON_MAPS else [])] else ["texture"]) where drawn_with[key] != null) {key:key,texture:definition(by_id, drawn_with[key], 'texture')^}],
            *[for (c in ((content(drawn_with)) ^ { [] }) where ((name(c) == 'texture') ^ { false })) {key:null,texture:c}]]
        let checked_map_uv = [for (entry in map_textures, let tex = entry.texture,
            let set = value(tex["uv-set"], 0) where entry.key != "mtoon-matcap-texture")
            if ((set == 1 and drawn_geometry.uvs1 == null) or
                (tex["uv-set"] != null and set == 0 and (kind == 'mesh' or drawn_geometry["drawable-uvs"] == 'source') and drawn_geometry.type == 'buffer' and drawn_geometry.uvs == null))
                raise fail("material requests an absent texture coordinate set") else true]
        let shaded = drawn_with.type == 'shader'
        let instance_colors = n["instance-colors"]
        let checked_instance_colors = if (instance_colors != null and
            (kind != 'mesh' or shaded or n.instances == null or len(n.instances) == 0 or
             n.skeleton != null or n["morph-weights"] != null or drawn_geometry["skin-indices"] != null or
             drawn_geometry["morph-positions"] != null or drawn_geometry.attributes != null or not (instance_colors is array) or
             len(instance_colors) != len(n.instances)*3 or
             not all([for (channel in instance_colors) numeric(channel) and channel >= 0])))
            raise fail("instance colors require three nonnegative values per built-in mesh instance")
        let count_value = n["instance-count"], data = n["instance-data"]
        let checked_shaded = if (not shaded and (count_value != null or data != null))
            raise fail("instance-count and instance-data require a shader material")
            else if (shaded and (n["morph-weights"] != null or drawn_geometry["morph-positions"] != null))
            raise fail("shader materials cannot draw skinned or morphed geometry")
            else if (shaded and (n.skeleton != null or drawn_geometry["skin-indices"] != null) and drawn_with["skin-input"] != true)
            raise fail("shader materials cannot draw skinned or morphed geometry without skin input")
            else if (shaded and drawn_with["skin-input"] == true and data is map and len(data) > 0)
            raise fail("shader skin input cannot share instance data locations")
        let morph = drawn_geometry["morph-positions"]
        let checked_morph_weights = if ((morph == null and n["morph-weights"] != null) or
            (morph != null and (n["morph-weights"] == null or
                len(morph) / len(drawn_geometry.positions) != len(n["morph-weights"]))))
            raise fail("morph weights must match geometry targets")
        let checked_count = if (count_value != null and (not numeric(count_value) or floor(count_value) != count_value or
            count_value < 1 or count_value > INSTANCE_LIMIT or n.instances != null))
            raise fail("instance-count must be an integer in 1..16384 without instance matrices")
        let count = if (count_value != null) count_value else if (n.instances != null) len(n.instances) else 1
        let ring = n["instance-ring"]
        let checked_ring = if (ring != null and (not (ring is array) or len(ring) != 4 or
            not all([for (v in ring) numeric(v)]) or ring[2] < 0 or ring[2] >= ring[3] or
            n.instances == null or count < 1 or count > 64 or n["cast-shadow"] != false or shaded or
            n.skeleton != null or morph != null or n["instance-colors"] != null or data != null or
            drawn_with.transparent == true))
            raise fail("instance-ring requires opaque indexed static placements and an ordered XZ ring")
        let checked_data = if (data == null) true
            else if (not (data is map)) raise fail("instance-data must be a map of at most 6 attributes")
            else {
                let entries = [for (k, v in data) [k, v]]
                if (len(entries) > 6) raise fail("instance-data must be a map of at most 6 attributes")
                else if (any([for (e in entries) not glsl_name(e[0]) or not (e[1] is array) or len(e[1]) < count or
                    len(e[1]) > 4 * count or len(e[1]) % count != 0 or not all([for (x in e[1]) numeric(x)])]))
                    raise fail("instance data needs 1 to 4 numbers per instance under a GLSL name") else true
            }
        let attribute_names = if (shaded and drawn_geometry.attributes is map) [for (k, v in drawn_geometry.attributes) k] else []
        let data_names = if (data is map) [for (k, v in data) k] else []
        let checked_inputs = if (len(attribute_names) + len(data_names) > 6)
            raise fail("geometry attributes and instance data share at most 6 shader inputs")
            else if (any([for (k in attribute_names) contains(data_names, k)]))
            raise fail("geometry attributes and instance data need distinct names") else true
        true
    } else true
}
// source data validates without a draw topology; each actual consumer checks its primitive counts.
fn check_topology(n, by_id) bool^ {
    let geometries = [for (c in ((content(n)) ^ { [] }) where ((name(c) == 'geometry') ^ { false })) c]
    let g = if (n.geometry != null) definition(by_id, n.geometry, 'geometry')^ else geometries[0]
    let count = if (g.type != 'buffer') (if (g.type == 'box') 36 else 6)
        else if (g.indices != null and len(g.indices) > 0) len(g.indices) else len(g.positions) / 3
    let kind = name(n)
    if (kind == 'mesh') {
        if (count % 3 != 0) raise fail(if (g.indices != null and len(g.indices) > 0) "geometry index out of bounds" else "geometry requires triangles") else true
    } else {
        let valid = if (kind == 'sprite') count == 1 else if (kind == 'line') count >= 2
            else if (kind == 'line-segments') count >= 2 and count % 2 == 0 else count >= 1
        let vertices = if (kind == 'line') 4 * (count - 1) + 3 * max(count - 2, 0)
            else if (kind == 'line-segments') count * 2 else count * 4
        if (not valid) raise fail("invalid drawable topology component counts")
        else if (vertices > 262144) raise fail("expanded drawable vertex quota exceeded") else true
    }
}
fn rebuild(n, children, defaults) element^ {
    let kind = name(n)
    let attrs = {*: defaults, *: fields(n)}
    if (kind == 'scene') <scene *: attrs, *children>
    else if (kind == 'group') <group *: attrs, *children>
    else if (kind == 'rigid-body') <'rigid-body' *: attrs, *children>
    else if (kind == 'lod') <lod *: attrs, *children>
    else if (kind == 'camera') <camera *: attrs>
    else if (kind == 'mesh') <mesh *: attrs, *children>
    else if (kind == 'points') <points *: attrs, *children>
    else if (kind == 'sprite') <sprite *: attrs, *children>
    else if (kind == 'line') <line *: attrs, *children>
    else if (kind == 'line-segments') <'line-segments' *: attrs, *children>
    else if (kind == 'resources') <resources *: attrs, *children>
    else if (kind == 'environment') <environment *: attrs, *children>
    else if (kind == 'picture') <picture *: attrs, *children>
    else n
}
fn normalized(n) element^ {
    let kind = name(n)
    let defaults = if (kind == 'group' and n.matrix == null) {position: [0.0,0.0,0.0], scale: [1.0,1.0,1.0],
        *:(if (n.quaternion == null) {rotation: [0.0,0.0,0.0]} else {})}
        else if (kind == 'camera') {fov:50.0,near:0.1,far:1000.0} else if (contains(DRAWABLES,kind)) {visible:true} else {}
    let children = [for (c in ((content(n)) ^ { [] })) normalized(c)^]
    if (kind == 'rigid-body') n else rebuild(n,children,defaults)^
}
// Preserve the traversal path even when an inline patch has no resource ID.
fn lower_node(n, options, path) map^ {
    if (name(n)=='material' and n.type=='graph') {
        {node:graph.lower(n)^,mappings:[],changed:true}
    } else if (polygon.editable(n)) {
        // A polygon mesh can also own an inline graph material. Lower
        // its new buffer mesh without losing the original face mapping.
        let result=polygon.prepare(n,options)^
        let ready=lower_node(result.node,options,path)^;
        {node:ready.node,mappings:[{*:result,node:ready.node,path:path},*ready.mappings]}
    } else if (nurbs.analytic(n)) {
        let result = nurbs.tessellate(n, {*:options,anonymous:false})^;
        {node:result.geometry, mappings:[{*:result, path:path}]}
    } else {
        let parts = [for (i,c in (content(n) ^ { [] })) lower_node(c,options,[*path,i])^]
        let mappings = [for (p in parts) *p.mappings]
        let changed = len(mappings)>0 or any([for (p in parts) p.changed==true])
        let node = if (changed) rebuild(n,[for (p in parts) p.node],{})^ else n;
        {node:node,mappings:mappings,changed:changed}
    }
}
fn validate_buffers(scene,all_nodes) bool^ {
    let checked_root = if (not (scene is element) or name(scene) != 'scene') raise fail("expected scene root")
    let checked_count = if (len(all_nodes) > 8192) raise fail("node quota exceeded")
    let named = [for (n in all_nodes where n.id != null) n]
    let checked_ids = if (any([for (n in named) not text(n.id) or len(string(n.id)) >= 128]))
        raise fail("invalid or duplicate scene ID")
    let by_id = map([for (n in named) (id_key(n.id)^, n)])
    let unique_ids = if (len(by_id) != len(named)) raise fail("invalid or duplicate scene ID")
    let checked_nodes = [for (n in all_nodes) check_node(n, all_nodes, by_id)^]
    let checked_topologies = [for (n in all_nodes where ((contains(DRAWABLES,name(n))) ^ { false })) check_topology(n,by_id)^]
    let checked_simulations = if (len([for (n in all_nodes where ((name(n) == 'simulation') ^ { false })) n]) > 8) raise fail("simulation quota exceeded")
    let checked_chains = if (len([for (n in all_nodes where ((name(n) == 'postprocessing') ^ { false })) n]) > 1)
        raise fail("scene accepts one postprocessing chain")
    let checked_bloom = if (any([for (n in all_nodes) name(n) == 'effect' and n.type == 'bloom']) and
        not opaque_color(scene.background)) raise fail("bloom currently requires an opaque viewport background")
    let checked_blend_background = if (any([for (n in all_nodes) name(n) == 'material' and n["blend-space"] != null and string(n["blend-space"]) == "srgb"]) and
        not opaque_color(scene.background)) raise fail("sRGB blending requires an opaque scene background")
    // physical descriptions share the native validator used by batch and live worlds.
    let checked_physics = if (any([for (n in all_nodes) contains(['physics','rigid-body','collider','collision-geometry','joint'],name(n)) or n.physics != null]))
        lambda.sys.physics_validate(scene)^
    // SP5: each casting light owns a depth map and a texture unit
    let checked_fog = if (len([for (n in all_nodes where ((name(n)=='fog') ^ { false })) n])>1) raise fail("one leaf fog belongs directly to the scene")
    let checked_shadows = if (sum([for (n in all_nodes where ((name(n) == 'light' and n["cast-shadow"] == true) ^ { false })) value(n["shadow-cascades"],1)]) > 4)
        raise fail("shadow light quota exceeded")
    let cameras = [for (n in all_nodes where ((name(n) == 'camera') ^ { false })) n]
    let checked_camera = if (scene.camera != null) definition(by_id, scene.camera, 'camera')^
        else if (len(cameras) == 0) raise fail("active camera is missing") else cameras[0]
    let checked_depth_inputs = check_depth_inputs(all_nodes, by_id)^
    true
}
fn prepared(scene,options) map^ {
    let source = nodes(scene)^
    let analytic = [for (n in source where name(n)^ == 'geometry' and nurbs.analytic(n)^) n]
    if (len(analytic) == 0 and not any([for (n in source) polygon.editable(n) or (name(n)=='material' and n.type=='graph')])) {
        let valid = validate_buffers(scene,source)^;
        {node:scene,mappings:[]}
    } else {
        let by_id = map([for (g in analytic where g.id != null) (id_key(g.id)^,g)])
        let compatible = [for (n in source where contains(DRAWABLES,name(n))^,
            let g = if (n.geometry != null) by_id[id_key(n.geometry)^]
                else [for (c in (content(n) ^ { [] }) where nurbs.analytic(c)^) c][0])
            if (g != null and name(n) != (if (g.type == 'nurbs-patch') 'mesh' else 'line-segments'))
                raise fail("NURBS patches require mesh and curve sets require line-segments") else true]
        let result = lower_node(scene,options,[])^
        let valid = validate_buffers(result.node,nodes(result.node)^)^;
        result
    }
}
pub fn validate(scene) bool^ => prepared(scene,{})^.node != null
pub fn prepare(scene,options={}) map^ {
    let result = prepared(scene,options)^;
    {scene:normalized(result.node)^,mappings:result.mappings}
}
pub fn normalize(scene) element^ => prepare(scene)^.scene
