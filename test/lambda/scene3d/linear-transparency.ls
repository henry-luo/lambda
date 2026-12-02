// linear transparency and transparent depth-write validation
import s: lambda.scene
fn message(scene) any^ => s.validate(scene) ^ { ^.message }
let camera=s.camera({id:"camera"})
let vertex="void main(){}"
let fragment="void main(){}"
fn stage(material, options={}) element^ => s.scene([camera,s.mesh(s.plane(),material)^],{camera:"camera",*:options});
[
 s.validate(stage(s.material('basic',{'depth-write':true}),{'linear-transparency':true})) ^ { ^.message },
 contains(message(stage(s.material('basic',{'depth-write':"yes"}))),"depth-write"),
 contains(message(stage(s.shader_material(vertex,fragment,{}, {'depth-write':"yes"}))),"depth-write"),
 contains(message(stage(s.material(),{'linear-transparency':"yes"})),"linear transparency")
]
