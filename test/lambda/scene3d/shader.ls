// Shader materials, shader instances and uniform tracks in the package validator (SH1–SH3)
import s: lambda.scene
fn message(scene) any^ => s.normalize(scene) ^ { ^.message }
let camera = s.camera({id: "main"})
let VERTEX = "void main() { gl_Position = projection_matrix * view_matrix * vec4(position, 1.0); }"
let FRAGMENT = "void main() { fragment_color = vec4(1.0); }"
fn shader(uniforms, options = {}) element^ => s.shader_material(VERTEX, FRAGMENT, uniforms, options)
fn scene(mesh_options, uniforms = {time: 0.0}, extra = []) element^ => s.scene([camera,
    s.resources([s.texture("image.png", {id: "atlas"})]),
    s.mesh(s.plane(), shader(uniforms, {id: "wing"}), {id: "flock", *: mesh_options}), *extra]);
fn shadow_scene(options, uniforms = {}) element^ => s.scene([camera, s.mesh(s.plane(), shader(uniforms, options)^)])
fn skin_scene(options, mesh_options = {}, uniforms = {}) element^ {
 let rig = <skeleton id:"rig", <bone id:"bone">>
 let g = s.geometry([0,0,0,1,0,0,0,1,0], {'skin-indices':[0,0,0,0,0,0,0,0,0,0,0,0],
  'skin-weights':[1,0,0,0,1,0,0,0,1,0,0,0]})
 s.scene([camera,rig,s.mesh(g,shader(uniforms,options)^,{skeleton:"rig",*:mesh_options})^])
};
[
 s.validate(scene({'instance-count': 4, 'instance-data': {seed: [0.0, 1.0, 2.0, 3.0], offset: [0, 0, 1, 1, 2, 2, 3, 3]}},
    {time: 0.0, tint: "#ff8800", atlas: "atlas", weights: [1.0, 2.0, 3.0, 4.0]},
    [s.clip("beat", [s.track("wing.uniforms.time", [0.0, 1.0], [0.0, 1.0]),
        s.track("flock.material.uniforms.weights", [0.0, 1.0], [0, 0, 0, 0, 1, 1, 1, 1], 'vector'),
        s.track("wing.uniforms.tint", [0.0, 1.0], [1, 0.5, 0, 0, 0.5, 1], 'color')])])) ^ { ^.message },
 contains(message(s.scene([camera, s.mesh(s.plane(), <material type: 'shader', fragment: FRAGMENT>)])), "vertex and fragment"),
 contains(message(scene({}, {gl_time: 0.0})), "uniform name"),
 contains(message(scene({}, {position: 0.0})), "uniform name"),
 contains(message(scene({}, {time: ["soon"]})), "uniform value"),
 contains(message(scene({}, {tint: "#zz0000"})), "uniform value"),
 contains(message(scene({}, {atlas: "missing"})), "reference"),
 contains(message(s.scene([camera, s.mesh(s.plane(), s.material(), {'instance-count': 2})])), "require a shader material"),
 contains(message(scene({'instance-count': 2, instances: [s.transform()^]})), "instance-count must be"),
 contains(message(scene({'instance-count': 0})), "instance-count must be"),
 contains(message(scene({'instance-count': 2, 'instance-data': {seed: [0.0, 1.0, 2.0]}})), "1 to 4 numbers"),
 contains(message(scene({'instance-count': 2, 'instance-data': {color: [0.0, 1.0]}})), "1 to 4 numbers"),
 contains(message(scene({'morph-weights': [0.5]})), "skinned or morphed"),
 contains(message(scene({}, {time: 0.0}, [s.clip("beat", [s.track("wing.uniforms.time", [0.0, 1.0], [0, 0, 1, 1], 'vector')])])), "binding type"),
 contains(message(scene({}, {time: 0.0}, [s.clip("beat", [s.track("wing.uniforms.missing", [0.0, 1.0], [0.0, 1.0])])])), "binding type"),
 contains(message(scene({}, {time: 0.0}, [s.clip("beat", [s.track("camera-less.uniforms.time", [0.0, 1.0], [0.0, 1.0])])])), "target"),
 s.validate(skin_scene({'skin-input': true})^) ^ { false },
 s.validate(shadow_scene({'skin-input': true})^) ^ { false },
 s.validate(shadow_scene({}, {scene_skin_active: 0.0})^) ^ { false },
 contains(message(skin_scene({})^), "without skin input"),
 contains(message(shadow_scene({'skin-input': "yes"})^), "invalid shader material"),
 contains(message(skin_scene({'skin-input': true}, {}, {scene_skin_palette: 0.0})^), "host-owned"),
 contains(message(skin_scene({'skin-input': true}, {'instance-data':{seed:[0.0]}})^), "instance data locations"),
 contains(message(skin_scene({'skin-input': true}, {'instance-data':[1.0]})^), "instance-data must be a map"),
 contains(message(skin_scene({'skin-input': true}, {'instance-count':2})^), "skinned instances"),
 contains(message(skin_scene({'skin-input': true}, {'morph-weights':[0.0]})^), "skinned or morphed"),
 s.validate(shadow_scene({'shadow-input': true})^) ^ { false },
 contains(message(shadow_scene({'shadow-input': "yes"})^), "invalid shader material"),
 contains(message(shadow_scene({'shadow-input': true}, {scene_shadow_active: 0.0})^), "host-owned"),
 s.validate(shadow_scene({}, {scene_shadow_active: 0.0})^) ^ { false },
 s.validate(shadow_scene({transparent: true, 'blend-mode': 'additive'})^) ^ { false },
 s.validate(shadow_scene({'blend-mode': 'normal'})^) ^ { false },
 contains(message(shadow_scene({'blend-mode': 'additive'})^), "additive blending requires transparency"),
 contains(message(shadow_scene({transparent: true, 'blend-mode': 'multiply'})^), "invalid shader blend mode"),
 s.validate(shadow_scene({'shadow-caster': true})^) ^ { false },
 s.validate(shadow_scene({'shadow-caster': true, 'shadow-input': true})^) ^ { false },
 contains(message(shadow_scene({'shadow-caster': "yes"})^), "invalid shader material"),
 s.validate(shadow_scene({'shadow-caster': true, transparent: true})^) ^ { false },
 contains(message(shadow_scene({'shadow-caster': true, transparent: true, 'blend-mode': 'additive'})^), "additive shader shadow caster"),
 contains(message(shadow_scene({'shadow-caster': true}, {scene_shadow_pass: 0.0})^), "host-owned"),
 s.validate(shadow_scene({}, {scene_shadow_pass: 0.0})^) ^ { false },
 s.validate(scene({'shadow-cull-distance': 34.0})^) ^ { false },
 contains(message(scene({'shadow-cull-distance': -1.0})^), "invalid shadow cull distance")
]
