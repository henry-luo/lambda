// SH18 after-view pictures: a raster-scaled size, the after-view flag, and depth-input shader materials,
// which only an after-view picture's content may use
import s: lambda.scene
fn message(scene) any^ => s.validate(scene) ^ { ^.message }
let camera=s.camera({id:"camera"})
fn stage(children) element^ => s.scene([camera,*children],{camera:"camera"});
let PLACE="void main(){gl_Position=vec4(position,1.0);}"
let DEPTH="uniform sampler2D scene_depth;void main(){fragment_color=texelFetch(scene_depth,ivec2(gl_FragCoord.xy),0);}"
fn depth_mesh(uniforms={}) element^ => <mesh s.plane([1.0,1.0,1.0]); s.shader_material(PLACE,DEPTH,uniforms,{'depth-input':true})>
fn snow(options, children) element^ => s.picture("snow",null,null,children,{'resolution-scale':1.0,*:options});
[
 s.validate(stage([snow({'after-view':true},[depth_mesh()])])) ^ { ^.message },
 s.validate(stage([s.picture("half",null,null,[],{'resolution-scale':0.5})])) ^ { ^.message },
 contains(message(stage([s.picture("both",8,8,[],{'resolution-scale':0.5})])),"or a resolution-scale in (0, 1]"),
 contains(message(stage([s.picture("wide",null,null,[],{'resolution-scale':1.5})])),"or a resolution-scale in (0, 1]"),
 contains(message(stage([s.picture("bare",null,null,[])])),"or a resolution-scale in (0, 1]"),
 contains(message(stage([snow({'after-view':1},[])])),"after-view flag"),
 contains(message(stage([depth_mesh()])),"shader depth input requires after-view picture content"),
 contains(message(stage([snow({},[depth_mesh()])])),"shader depth input requires after-view picture content"),
 contains(message(stage([snow({'after-view':true},[depth_mesh({scene_depth_size:[1.0,1.0]})])])),"shader depth input uniforms are host-owned"),
 contains(message(stage([<material id:"m",type:'shader',vertex:PLACE,fragment:DEPTH,'depth-input':"yes">])),"invalid shader material side")
]
