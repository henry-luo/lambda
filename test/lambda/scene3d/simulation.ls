// GPU simulations, their variables, samplers and uniform tracks in the package validator (SH5), and
// joint simulations whose one shader writes every variable (SH12), simulation samplers (SH13) and
// simulations coupled both ways (SH15)
import s: lambda.scene
fn message(scene) any^ => s.normalize(scene) ^ { ^.message }
let camera = s.camera({id: "main"})
let STEP = "void main() { fragment_color = texelFetch(position, ivec2(gl_FragCoord.xy), 0); }"
let QUAD = "uniform sampler2D records; void main() { gl_Position = vec4(position, 1.0) + texelFetch(records, ivec2(0), 0); }"
let WHITE = "void main() { fragment_color = vec4(1.0); }"
let JOINT = "void main() { ivec2 at = ivec2(gl_FragCoord.xy); next_position = texelFetch(position, at, 0) + texelFetch(velocity, at, 0); next_velocity = texelFetch(velocity, at, 0); }"
fn walker(variables, uniforms = {time: 0.0}, options = {}) element^ => s.simulation("swarm", 2, 2, variables, uniforms, options)
fn scene(simulation, sampled = "swarm.position", extra = []) element^ => s.scene([camera, simulation,
    s.mesh(s.plane(), s.shader_material(QUAD, WHITE, {records: sampled}, {id: "wing"})), *extra]);
[
 s.validate(scene(walker([s.variable("position", STEP, [for (i in 0 to 15) 0.0]), s.variable("velocity", STEP)],
    {time: 0.0, gust: [1.0, 0.0, 0.0]}, {timestep: 0.05}), "swarm.velocity",
    [s.clip("flight", [s.track("swarm.uniforms.time", [0.0, 60.0], [0.0, 60.0]),
        s.track("swarm.uniforms.gust", [0.0, 1.0], [1, 0, 0, 0, 1, 0], 'vector')])])) ^ { ^.message },
 contains(message(scene(walker([s.variable("position", STEP)], {gust: 1.0}))), "numeric time uniform"),
 contains(message(scene(walker([]))), "one to four variable"),
 contains(message(scene(walker([for (n in ["a", "b", "c", "d", "e"]) s.variable(n, STEP)]))), "one to four variable"),
 contains(message(scene(walker([s.variable("delta", STEP)]))), "GLSL name"),
 contains(message(scene(walker([s.variable("step_time", STEP)]))), "GLSL name"),
 contains(message(scene(walker([s.variable("position", STEP, [0.0, 1.0])]))), "4 initial numbers"),
 contains(message(scene(walker([s.variable("position", STEP), s.variable("position", STEP)]))), "duplicate"),
 contains(message(scene(walker([s.variable("position", STEP)], {time: 0.0, position: 1.0}))), "repeats a variable"),
 contains(message(scene(walker([s.variable("position", STEP)], {time: 0.0, atlas: "atlas"}))), "missing texture reference"),
 contains(message(scene(walker([s.variable("position", STEP)], {time: 0.0}, {timestep: 0.0}))), "timestep"),
 contains(message(scene(s.simulation("swarm", 1024, 512, [s.variable("position", STEP)]))), "262144"),
 contains(message(scene(walker([s.variable("position", STEP)]), "swarm.heading")), "no simulation variable"),
 contains(message(scene(walker([s.variable("position", STEP)]), "flock.position")), "simulation reference"),
 contains(message(scene(walker([s.variable("position", STEP)]), "swarm.position", [s.clip("flight",
    [s.track("swarm.uniforms.time", [0.0, 1.0], [0, 0, 1, 1], 'vector')])])), "binding type"),
 s.validate(scene(walker([s.variable("position", null), s.variable("velocity", null, [for (i in 0 to 15) 0.5])], {time: 0.0},
    {shader: JOINT}), "swarm.velocity")) ^ { ^.message },
 contains(message(scene(walker([s.variable("position", STEP)], {time: 0.0}, {shader: JOINT}))), "unless the simulation has one"),
 contains(message(scene(walker([s.variable("position", null)], {time: 0.0}, {shader: ""}))), "GLSL text"),
 contains(message(scene(walker([s.variable("position", null)]))), "unless the simulation has one"),
 contains(message(scene(walker([s.variable("position", null), s.variable("next_position", null)], {time: 0.0}, {shader: JOINT}))),
    "output name"),
 contains(message(scene(walker([s.variable("position", null)], {time: 0.0, next_position: 1.0}, {shader: JOINT}))), "output name"),
 // a variable's own shader declares no outputs, so `next_` names are free there
 s.validate(scene(walker([s.variable("position", STEP), s.variable("next_position", STEP)]))) ^ { ^.message },
 // SH13: a simulation samples a texture and another simulation's variable, but neither itself nor a picture
 s.validate(scene(walker([s.variable("position", STEP)], {time: 0.0, rest: "rest", lead: "lead.position"}), "swarm.position",
    [s.resources([s.texture("rest.png", {id: "rest"})]), s.simulation("lead", 2, 2, [s.variable("position", STEP)])])) ^ { ^.message },
 contains(message(scene(walker([s.variable("position", STEP)], {time: 0.0, own: "swarm.position"}))), "no simulation variable"),
 contains(message(scene(walker([s.variable("position", STEP)], {time: 0.0, view: "mirror"}), "swarm.position",
    [s.picture("mirror", 4, 4, [])])), "cannot sample a picture"),
 // SH15: two simulations sample each other, the earlier one naming the later
 s.validate(scene(walker([s.variable("position", STEP)], {time: 0.0, lead: "lead.position"}), "swarm.position",
    [s.simulation("lead", 2, 2, [s.variable("position", STEP)], {time: 0.0, trail: "swarm.position"})])) ^ { ^.message }
]
