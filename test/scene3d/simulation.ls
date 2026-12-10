// GPU simulation (SH5/SH6): four particles drift up by velocities a second variable keeps at the
// `speed` uniform. A `time` track steps the simulation in fixed 0.25 s steps; a shader material
// places one quad per particle from the position records. `faster` re-renders the template with
// only a new `speed`, which must keep the simulated state; rewinding the time restarts it.
// `fall` is a joint simulation (SH12): one shader writes both variables in one pass, the particles
// falling upward at one unit per second squared from rest. `follow` (SH13) samples both a texture
// and `fall`'s positions: it rides half a unit above them, by the green of quadrants.png's top right.
import dom
import s: lambda.scene

// each step reads the previous records of both variables, as GPUComputationRenderer does
let POSITION = "void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    fragment_color = texelFetch(position, at, 0) + vec4(texelFetch(velocity, at, 0).xyz * delta, 0.0);
}"
let VELOCITY = "uniform float speed;
void main() { fragment_color = vec4(0.0, speed, 0.0, 0.0); }"
let QUAD = "uniform sampler2D positions;
void main() {
    vec4 p = texelFetch(positions, ivec2(gl_InstanceID, 0), 0);
    gl_Position = projection_matrix * view_matrix * vec4(position * 0.4 + p.xyz, 1.0);
}"
let WHITE = "void main() { fragment_color = vec4(1.0); }"
// both outputs from the previous records: explicit Euler, so a swapped output shows at once. The
// velocity is the time each step reaches (SH14), one unit per second squared from rest: the steps of
// one frame share its uniforms but not their times.
let FALL = "void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    vec4 p = texelFetch(position, at, 0);
    next_position = p + vec4(texelFetch(velocity, at, 0).xyz * delta, 0.0);
    next_velocity = vec4(0.0, step_time, 0.0, 0.0);
}"

fn camera() element => s.camera({id: "main", type: 'orthographic', view_height: 4.0, position: [0.0, 0.0, 4.0]})

// particles at x = -1.5, -0.5, 0.5, 1.5: 32 pixels per unit in a 128 × 128 view
fn stage(speed) element => <scene id: "drift", width: 128, height: 128, camera: "main", background: "#000000",
    style: "display:block",
    camera();
    s.simulation("swarm", 4, 1, [
        s.variable("position", POSITION, [-1.5, 0.0, 0.0, 1.0, -0.5, 0.0, 0.0, 1.0, 0.5, 0.0, 0.0, 1.0, 1.5, 0.0, 0.0, 1.0]),
        s.variable("velocity", VELOCITY, [0.0, 0.5, 0.0, 0.0, 0.0, 0.5, 0.0, 0.0, 0.0, 0.5, 0.0, 0.0, 0.0, 0.5, 0.0, 0.0])],
        {time: 0.0, speed: speed}, {timestep: 0.25});
    <mesh 'instance-count': 4, <geometry type: 'plane'> s.shader_material(QUAD, WHITE, {positions: "swarm.position"})>
    s.clip("run", [s.track("swarm.uniforms.time", [0.0, 8.0], [0.0, 8.0])], {duration: 8.0})>

// rows are uploaded bottom first, so texel (1, 1) is the image's top right
let FOLLOW = "uniform sampler2D lead, art;
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    fragment_color = texelFetch(lead, at, 0) + vec4(texelFetch(art, ivec2(1, 1), 0).rgb * 0.5, 0.0);
}"
// the same four particles a unit below the centre, at rest
fn fall() element => <scene id: "joint", width: 128, height: 128, camera: "main", background: "#000000",
    style: "display:block",
    camera();
    s.simulation("fall", 4, 1, [
        s.variable("position", null, [-1.5, -1.0, 0.0, 1.0, -0.5, -1.0, 0.0, 1.0, 0.5, -1.0, 0.0, 1.0, 1.5, -1.0, 0.0, 1.0]),
        s.variable("velocity", null)],
        {time: 0.0}, {timestep: 0.25, shader: FALL});
    s.resources([s.texture("quadrants.png", {id: "quadrants", 'color-space': 'linear', 'min-filter': 9728, 'mag-filter': 9728})]);
    s.simulation("follow", 4, 1, [s.variable("position", FOLLOW)], {time: 0.0, lead: "fall.position", art: "quadrants"},
        {timestep: 0.25});
    <mesh 'instance-count': 4, <geometry type: 'plane'> s.shader_material(QUAD, WHITE, {positions: "fall.position"})>
    <mesh 'instance-count': 4, <geometry type: 'plane'> s.shader_material(QUAD, WHITE, {positions: "follow.position"})>
    s.clip("drop", [s.track("fall.uniforms.time", [0.0, 8.0], [0.0, 8.0]), s.track("follow.uniforms.time", [0.0, 8.0], [0.0, 8.0])],
        {duration: 8.0})>

fn broken(id, simulation, uniforms) element => <scene id: id, width: 32, height: 32, camera: "main", style: "display:block",
    camera(); simulation;
    <mesh <geometry type: 'plane'> s.shader_material(QUAD, WHITE, uniforms)>>
// a picture is drawn with the view, after the simulations step, so none may sample it
fn pictured() element => <scene id: "pictured", width: 32, height: 32, camera: "main", style: "display:block",
    camera(); <picture id: "mirror", width: 4, height: 4>;
    walker("mirrored", WHITE, {time: 0.0, view: "mirror"});
    <mesh <geometry type: 'plane'> s.shader_material(QUAD, WHITE, {positions: "mirrored.position"})>>
fn walker(id, shader, uniforms) element => s.simulation(id, 2, 2, [s.variable("position", shader)], uniforms)

view <lab> state speed: 0.5 {
    <div id: "lab", 'data-speed': string(speed),
        <button id: "faster", "faster">
        stage(speed)
        fall()
        broken("untimed", walker("stopped", WHITE, {speed: 1.0}), {positions: "stopped.position"})
        broken("uncompiled", walker("bad", "void main() { fragment_color = ; }", {time: 0.0}), {positions: "bad.position"})
        broken("unnamed", walker("walk", WHITE, {time: 0.0}), {positions: "walk.heading"})
        broken("doubled", s.simulation("twice", 2, 2, [s.variable("position", WHITE)], {time: 0.0}, {shader: FALL}),
            {positions: "twice.position"})
        broken("selfish", walker("loop", WHITE, {time: 0.0, own: "loop.position"}), {positions: "loop.position"})
        pictured()>
}
on click(evt) {
    if (dom.get_attribute(evt.target, "id") == "faster") { speed = 1.0 }
}

<html
    <head <style "html,body{margin:0;background:#ffffff} button{font-size:10px;margin:1px}">>
    <body apply(<lab>)>
>
