import s: lambda.scene
import post: lambda.scene.postprocessing
// SH10/SH11: a shader material or linear effect reads the first cascaded directional light's
// cascades (`shadow-input:'cascaded'`), and a shader material the prefiltered environment
// (`environment-input`); the host owns the names of both
let VERTEX="void main(){gl_Position=vec4(position,1.0);}"
let FRAGMENT="void main(){fragment_color=vec4(1.0);}"
fn shader(uniforms, options) element => s.shader_material(VERTEX,FRAGMENT,uniforms,options)
fn mesh(material) element => <mesh <geometry type:'plane'>;material>
fn effect(options) element => post.chain([post.shader(FRAGMENT,{},options)])
fn scene(children) element => s.scene([s.camera({id:"camera"}),*children],{camera:"camera"})
fn valid(children) => s.validate(scene(children)) ^ { false }
fn message(children) => s.normalize(scene(children)) ^ { ^.message };
[
 valid([mesh(shader({},{'shadow-input':'cascaded'}))]),
 valid([mesh(shader({},{'shadow-input':true,'environment-input':true}))]),
 valid([mesh(shader({},{'environment-input':false}))]),
 valid([effect({'shadow-input':'cascaded'})]),
 contains(message([mesh(shader({},{'shadow-input':'cascades'}))]),"invalid shader material side"),
 contains(message([mesh(shader({},{'environment-input':1.0}))]),"invalid shader material side"),
 contains(message([mesh(shader({scene_shadow_ranges:[1.0]},{'shadow-input':'cascaded'}))]),"shadow input uniforms are host-owned"),
 contains(message([mesh(shader({scene_shadow_count:1.0},{'shadow-input':true}))]),"shadow input uniforms are host-owned"),
 valid([mesh(shader({scene_shadow_count:1.0},{}))]),
 contains(message([mesh(shader({scene_environment:1.0},{'environment-input':true}))]),"environment input uniforms are host-owned"),
 contains(message([effect({'shadow-input':'single'})]),"postprocessing inputs must be boolean"),
 contains(message([effect({'shadow-input':'cascaded', domain:'display'})]),"require a linear shader effect"),
 contains(message([post.chain([post.shader(FRAGMENT,{scene_shadow_cascade1:1.0})])]),"invalid shader uniform name")
]
