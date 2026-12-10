// S12.1.1v3: native postprocessing is described and validated as pure scene data.
import s: lambda.scene
import post: lambda.scene.postprocessing
let COPY = "void main(){fragment_color=texture(color_input,gl_FragCoord.xy/resolution);}"
let TINT = "uniform float amount;void main(){fragment_color=texture(color_input,gl_FragCoord.xy/resolution)*amount;}"
fn scene(passes, options = {}) element^ => s.scene([s.camera({id: "main"}),
    s.mesh(s.plane(), s.material()), post.chain(passes)], {camera: "main", background: "#123456", *: options})
fn valid(scene) any^ => s.validate(scene) ^ { ^.message }
fn message(scene) => s.normalize(scene) ^ { ^.message }
[
 valid(scene([])),
 valid(scene([post.effect('bloom'), post.effect('fxaa')])),
 valid(scene([post.effect('bloom', {profile: 'unreal'})])),
 valid(scene([post.effect('bloom', {profile: 'simple'})])),
 contains(message(scene([post.effect('bloom', {profile: 'invalid'})])), "bloom profile"),
 contains(message(scene([post.effect('bloom', {profile: 'unreal', radius: 1.1})])), "radius"),
 valid(scene([post.shader(COPY), post.shader(COPY, {}, {domain: 'display'})])),
 valid(scene([post.shader(TINT, {amount: 1.0}, {id: "tint"})])),
 valid(s.scene([s.camera(), post.chain([post.effect('bloom', {id: "glow"})]),
    s.clip("pulse", [s.track("glow.strength", [0.0, 1.0], [0.0, 2.0])])], {background: "#000"})),
 valid(s.scene([s.camera(), post.chain([post.shader(TINT, {amount: 1.0}, {id: "tint"})]),
    s.clip("tinting", [s.track("tint.uniforms.amount", [0.0, 1.0], [0.0, 1.0])])])),
 contains(message(scene([post.effect('unknown')])), "unknown postprocessing"),
 contains(message(scene([post.effect('bloom', {strength: -1.0})])), "nonnegative"),
 contains(message(scene([post.effect('bloom', {radius: "large"})])), "nonnegative"),
 contains(message(scene([post.effect('bloom')], {background: "transparent"})), "opaque viewport"),
 contains(message(scene([post.effect('bloom')], {background: "#1234"})), "opaque viewport"),
 contains(message(scene([post.effect('fxaa'), post.effect('bloom')])), "linear effects before"),
 contains(message(scene([post.effect('bloom', {domain: 'display'})])), "linear effects before"),
 contains(message(scene([post.effect('fxaa', {domain: 'linear'})])), "linear effects before"),
 contains(message(scene([post.effect('fxaa', {uniforms: {amount: 1}})])), "numeric options"),
 contains(message(scene([post.effect('shader')])), "fragment source"),
 contains(message(scene([post.shader(COPY, {color_input: 1})])), "uniform name"),
 contains(message(scene([post.shader(COPY, {atlas: "missing"})])), "reference"),
 contains(message(scene([for (i in 1 to 17) post.effect('fxaa')])), "sixteen effect"),
 // SH16: targets written once by a linear shader effect and sampled only after it
 valid(scene([post.target("half", {'resolution-scale': 0.5, mipmaps: true}), post.shader(COPY, {}, {output: "half"}),
    post.target("fixed", {width: 4, height: 2}), post.shader(COPY, {half: "half"}, {output: "fixed"}),
    post.shader(COPY, {half: "half", fixed: "fixed"})])),
 contains(message(scene([post.target("idle"), post.shader(COPY)])), "exactly one writer"),
 contains(message(scene([post.target("t"), post.shader(COPY, {}, {output: "t"}), post.shader(COPY, {}, {output: "t"})])), "exactly one writer"),
 contains(message(scene([post.shader(COPY, {}, {output: "missing"})])), "names no target"),
 contains(message(scene([post.target("t"), post.shader(COPY, {t: "t"}), post.shader(COPY, {}, {output: "t"})])), "after their writer"),
 contains(message(scene([post.target("t"), post.shader(COPY, {t: "t"}, {output: "t"})])), "after their writer"),
 contains(message(scene([post.target("t"), post.shader(COPY, {}, {output: "t", 'half-target': 'a'})])), "without half-target"),
 contains(message(scene([post.target("t"), post.shader(COPY, {}, {output: "t", domain: 'display'})])), "linear shader"),
 contains(message(scene([post.target("t", {'resolution-scale': 0.5, width: 4, height: 4}), post.shader(COPY, {}, {output: "t"})])), "resolution-scale in (0, 1]"),
 contains(message(scene([post.target("t", {'resolution-scale': 2.0}), post.shader(COPY, {}, {output: "t"})])), "resolution-scale in (0, 1]"),
 contains(message(scene([post.target("a.b"), post.shader(COPY, {}, {output: "a.b"})])), "without dots"),
 contains(message(s.scene([s.camera({id: "main"}), s.mesh(s.plane(), s.shader_material("void main(){gl_Position=vec4(position,1.0);}",
    "uniform sampler2D t;void main(){fragment_color=texture(t,vec2(0.5));}", {t: "t"})),
    post.chain([post.target("t"), post.shader(COPY, {}, {output: "t"})])], {camera: "main"})), "only postprocessing effects"),
 contains(message(s.scene([s.camera(), post.chain([]), post.chain([])])), "one postprocessing"),
 contains(message(s.scene([s.camera(), s.group([post.chain([])])])), "invalid scene child")
]
