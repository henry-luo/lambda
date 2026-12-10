// Postprocessing targets (SH16): `halves` (half the raster, mipmapped) and `sized` (a fixed 4 × 2) are
// each written by one shader effect, which leaves the chain color alone, and sampled by a later effect.
import s: lambda.scene
import post: lambda.scene.postprocessing

// SPLIT writes 1 into its target's left half and 0 into its right; SIZE records whether the pass runs at
// its target's own 4 × 2 size. READ shows the split (red), its 1 × 1 mip level (green: their mean, 0.5)
// and the chain color passed through the target passes (the blue background) times SIZE's flag (blue).
let SPLIT = "void main() { fragment_color = vec4(gl_FragCoord.x < resolution.x * 0.5 ? 1.0 : 0.0, 0.0, 0.0, 1.0); }"
let SIZE = "void main() { fragment_color = vec4(0.0, resolution == vec2(4.0, 2.0) ? 1.0 : 0.0, 0.0, 1.0); }"
let READ = "uniform sampler2D halves;
uniform sampler2D sized;
void main() {
    vec2 uv = gl_FragCoord.xy / resolution;
    float flag = texture(sized, vec2(0.5)).g;
    fragment_color = vec4(texture(halves, uv).r, textureLod(halves, vec2(0.5), 20.0).r,
                          texture(color_input, uv).b * flag, 1.0);
}"
fn camera() element => s.camera({id: "main", type: 'orthographic', view_height: 4.0, position: [0.0, 0.0, 4.0]})
fn stage(id, children) element => <scene id: id, width: 128, height: 128, camera: "main", background: "#0000ff",
    'tone-mapping': 'none', style: "display:block", camera(); *children>

let WRITERS = [post.target("halves", {'resolution-scale': 0.5, mipmaps: true}), post.target("sized", {width: 4, height: 2}),
    post.shader(SPLIT, {}, {output: "halves"}), post.shader(SIZE, {}, {output: "sized"})]
let WHITE = "void main() { fragment_color = vec4(1.0); }"
let PLACE = "void main() { gl_Position = projection_matrix * view_matrix * model_matrix * vec4(position, 1.0); }"
let SAMPLE = "uniform sampler2D halves; void main() { fragment_color = texture(halves, vec2(0.5)); }";

<html
    <head <style "html,body{margin:0;background:#ffffff}">>
    <body
        stage("targets", [post.chain([*WRITERS, post.shader(READ, {halves: "halves", sized: "sized"})])]);
        // refused: a target nobody writes, a read before the write, a second writer, a missing output,
        // an effect sampling its own output and a material sampling a target
        stage("unwritten", [post.chain([post.target("idle"), post.shader(WHITE)])]);
        stage("early", [post.chain([post.target("halves"), post.shader(SAMPLE, {halves: "halves"}),
            post.shader(SPLIT, {}, {output: "halves"})])]);
        stage("doubled", [post.chain([post.target("halves"), post.shader(SPLIT, {}, {output: "halves"}),
            post.shader(SPLIT, {}, {output: "halves"})])]);
        stage("nowhere", [post.chain([post.shader(SPLIT, {}, {output: "halves"})])]);
        stage("looped", [post.chain([post.target("halves"), post.shader(SAMPLE, {halves: "halves"}, {output: "halves"})])]);
        stage("material", [<mesh <geometry type: 'plane'> s.shader_material(PLACE, SAMPLE, {halves: "halves"})>,
            post.chain([post.target("halves"), post.shader(SPLIT, {}, {output: "halves"})])])
    >
>
