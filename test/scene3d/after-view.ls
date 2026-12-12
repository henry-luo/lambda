// After-view pictures (SH18): `glints` follows the view's raster (`resolution-scale`) and draws after the
// view, so its depth-input content can read the view's depth. Its plane, between the camera and the empty
// background, shows (green) on the left and hides behind the near wall (blue) on the right. The chain reads
// the picture. `halved` checks a scaled picture's size; `unchained` draws a forward transparent quad after an
// after-view picture without a chain.
import s: lambda.scene
import post: lambda.scene.postprocessing

let PLACE = "void main() { gl_Position = projection_matrix * view_matrix * model_matrix * vec4(position, 1.0); }"
let SCREEN = "void main() { gl_Position = vec4(position * 4.0, 1.0); }"
let RED = "void main() { fragment_color = vec4(1.0, 0.0, 0.0, 1.0); }"
let YELLOW = "void main() { fragment_color = vec4(1.0, 1.0, 0.0, 1.0); }"
// the plane's view depth, which its fragments compare with the view's
let DEPTH_PLACE = "out float view_z;
void main() {
    vec4 v = view_matrix * model_matrix * vec4(position, 1.0);
    view_z = v.z;
    gl_Position = projection_matrix * v;
}"
// green where the plane is nearer than the view's depth (a GL window depth turned back into view z),
// magenta for a fragment outside scene_depth_size
fn hidden(sampler: string) string => "uniform " ++ sampler ++ " scene_depth;
uniform vec2 scene_depth_size;
in float view_z;
void main() {
    float d = texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r;
    float behind = -projection_matrix[3][2] / (d * 2.0 - 1.0 + projection_matrix[2][2]);
    bool inside = all(lessThan(gl_FragCoord.xy, scene_depth_size));
    fragment_color = !inside ? vec4(1.0, 0.0, 1.0, 1.0) : view_z > behind ? vec4(0.0, 1.0, 0.0, 1.0) : vec4(0.0);
}"
// the picture over the view where it has content; red when the picture is not the raster's size
let SHOW = "uniform sampler2D glints;
void main() {
    vec4 g = texelFetch(glints, ivec2(gl_FragCoord.xy), 0);
    vec4 scene = texelFetch(color_input, ivec2(gl_FragCoord.xy), 0);
    fragment_color = textureSize(glints, 0) == ivec2(resolution) ? mix(scene, g, g.a) : vec4(1.0, 0.0, 0.0, 1.0);
}"
// green when the picture is half the raster and holds its content
let HALF = "uniform sampler2D halved;
void main() {
    bool sized = textureSize(halved, 0) == ivec2(floor(resolution * 0.5));
    fragment_color = vec4(sized ? 0.0 : 1.0, sized ? texture(halved, vec2(0.5)).r : 0.0, 0.0, 1.0);
}"

fn camera() element => s.camera({id: "main", type: 'perspective', fov: 40.0, position: [0.0, 0.0, 4.0], target: [0.0, 0.0, 0.0]})
fn stage(id, antialias, children) element => <scene id: id, width: 64, height: 64, camera: "main", background: "#000000",
    'tone-mapping': 'none', antialias: antialias, style: "display:block", camera(); *children>
// the near wall: the right half of the view, 3 m away
fn wall() element => <mesh position: [1.0, 0.0, 1.0], s.plane([2.0, 4.0, 1.0]); s.material('basic', {color: "#0000ff"})>
// the depth-tested plane, 4 m away, across the whole view
fn plane(sampler: string) element => <mesh s.plane([4.0, 4.0, 1.0]);
    s.shader_material(DEPTH_PLACE, hidden(sampler), {}, {'depth-input': true, side: 'double'})>
fn glints(sampler: string, options) element => s.picture("glints", null, null, [s.group([plane(sampler)])],
    {'resolution-scale': 1.0, 'depth-buffer': false, *: options})
fn shown(id, antialias, sampler: string) element =>
    stage(id, antialias, [wall(), glints(sampler, {'after-view': true}), post.chain([post.shader(SHOW, {glints: "glints"})])])
let halved = s.picture("halved", null, null, [<mesh s.plane([1.0, 1.0, 1.0]); s.shader_material(SCREEN, RED)>],
    {'resolution-scale': 0.5, 'depth-buffer': false});

<html
    <head <style "html,body{margin:0;background:#ffffff}">>
    <body
        shown("single", false, "sampler2D");
        shown("multi", true, "sampler2DMS");
        stage("scaled", false, [halved, post.chain([post.shader(HALF, {halved: "halved"})])]);
        stage("unchained", false, [glints("sampler2D", {'after-view': true}),
            <mesh s.plane([1.0, 1.0, 1.0]); s.shader_material(PLACE, YELLOW, {}, {transparent: true})>]);
        // refused: depth-input content in the view and in a picture drawn before it, a multisampled depth in
        // a one-sample scene, and a picture sized both ways
        stage("outside", false, [wall(), plane("sampler2D")]);
        stage("early", false, [wall(), glints("sampler2D", {})]);
        stage("mismatched", false, [wall(), glints("sampler2DMS", {'after-view': true}),
            post.chain([post.shader(SHOW, {glints: "glints"})])]);
        stage("sized-twice", false, [s.picture("twice", 16, 16, [s.group([])], {'resolution-scale': 0.5})])
    >
>
