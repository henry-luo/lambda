// Target options (SH17): `antialias: false` renders one-sample targets (hard silhouettes, the scene depth a
// plain texture) and a picture with `'depth-buffer': false` draws without depth. A postprocessing chain that
// replaces the scene (BLACK) leaves no silhouette sample of it, multisampled or not.
import s: lambda.scene
import post: lambda.scene.postprocessing

let WHITE = "void main() { fragment_color = vec4(1.0); }"
let PLACE = "void main() { gl_Position = projection_matrix * view_matrix * model_matrix * vec4(position, 1.0); }"
let BLACK = "void main() { fragment_color = vec4(0.0, 0.0, 0.0, 1.0); }"
// red where the one-sample scene's depth holds geometry
let DEPTH = "uniform sampler2D scene_depth;
void main() { fragment_color = vec4(texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r < 1.0 ? 1.0 : 0.0, 0.0, 0.0, 1.0); }"
let MULTISAMPLED = "uniform sampler2DMS scene_depth; void main() { fragment_color = texelFetch(scene_depth, ivec2(0), 0); }"
// the picture's centre, read by a quad in front of the camera
let READ = "uniform sampler2D mirror; void main() { fragment_color = texture(mirror, vec2(0.5)); }"
let SCREEN = "void main() { gl_Position = vec4(position, 1.0); }"

fn camera() element => s.camera({id: "main", type: 'perspective', fov: 40.0, position: [0.0, 0.0, 4.0], target: [0.0, 0.0, 0.0]})
fn stage(id, antialias, children) element => <scene id: id, width: 64, height: 64, camera: "main", background: "#000000",
    'tone-mapping': 'none', antialias: antialias, style: "display:block", camera(); *children>
fn ball() element => <mesh rotation: [0.0, 0.0, 0.3], s.sphere(16, 24); s.shader_material(PLACE, WHITE)>
let mirror = s.picture("mirror", 16, 16, [s.group([<mesh s.plane([1.0, 1.0, 1.0]); s.material('basic', {color: "#ff0000"})>])],
    {'depth-buffer': false});

<html
    <head <style "html,body{margin:0;background:#ffffff}">>
    <body
        stage("hard", false, [ball()]);
        stage("soft", true, [ball()]);
        stage("covered-single", false, [ball(), post.chain([post.shader(BLACK)])]);
        stage("covered-multi", true, [ball(), post.chain([post.shader(BLACK)])]);
        stage("depth", false, [ball(), post.chain([post.shader(DEPTH, {}, {'depth-input': true})])]);
        stage("pictured", false, [mirror, <mesh s.plane([1.0, 1.0, 1.0]); s.shader_material(SCREEN, READ, {mirror: "mirror"})>]);
        // refused: a one-sample scene's depth is not multisampled
        stage("mismatched", false, [ball(), post.chain([post.shader(MULTISAMPLED, {}, {'depth-input': true})])])
    >
>
