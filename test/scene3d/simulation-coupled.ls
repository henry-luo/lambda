// Coupled simulations (SH15): `pace` (1/4 s steps) samples `tick` (1/8 s steps), declared after it.
// Every projection declares its simulations before any binds its uniforms, so a sampler may name a
// later one; steps run in time order, ties to the earlier declared, so each `pace` step reads `tick`
// one step short of its own end.
import s: lambda.scene

let QUAD = "uniform sampler2D positions;
void main() {
    vec4 p = texelFetch(positions, ivec2(gl_InstanceID, 0), 0);
    gl_Position = projection_matrix * view_matrix * vec4(position * 0.4 + p.xyz, 1.0);
}"
let WHITE = "void main() { fragment_color = vec4(1.0); }"
fn camera() element => s.camera({id: "main", type: 'orthographic', view_height: 4.0, position: [0.0, 0.0, 4.0]})

// `tick` climbs a quarter unit a step from y = -1.5 at x = 1; `pace` (x = -1) takes the height `tick`
// has reached. A one-second seek steps `tick` 8 times and `pace` 4: tick, pace, tick, tick, pace, ...,
// pace, tick, so `pace` rides at 7 of `tick`'s steps (y = 0.25) and `tick` at 8 (y = 0.5).
let TICK = "void main() { fragment_color = texelFetch(position, ivec2(0), 0) + vec4(0.0, 0.25, 0.0, 0.0); }"
let PACE = "uniform sampler2D climber;
void main() { fragment_color = vec4(-1.0, texelFetch(climber, ivec2(0), 0).y, 0.0, 1.0); }"
fn coupled() element => <scene id: "coupled", width: 128, height: 128, camera: "main", background: "#000000",
    style: "display:block",
    camera();
    s.simulation("pace", 1, 1, [s.variable("position", PACE, [-1.0, -1.5, 0.0, 1.0])], {time: 0.0, climber: "tick.position"},
        {timestep: 0.25});
    s.simulation("tick", 1, 1, [s.variable("position", TICK, [1.0, -1.5, 0.0, 1.0])], {time: 0.0}, {timestep: 0.125});
    <mesh 'instance-count': 1, <geometry type: 'plane'> s.shader_material(QUAD, WHITE, {positions: "pace.position"})>
    <mesh 'instance-count': 1, <geometry type: 'plane'> s.shader_material(QUAD, WHITE, {positions: "tick.position"})>
    s.clip("climb", [s.track("pace.uniforms.time", [0.0, 8.0], [0.0, 8.0]), s.track("tick.uniforms.time", [0.0, 8.0], [0.0, 8.0])],
        {duration: 8.0})>;

<html
    <head <style "html,body{margin:0;background:#ffffff}">>
    <body coupled()>
>
