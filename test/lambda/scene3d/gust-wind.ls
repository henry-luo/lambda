// The optional gust profiles validate independently of ordinary wind.
import s: lambda.scene
fn message(scene) any^ => s.normalize(scene) ^ { ^.message }
fn scene(material) any^ => s.scene([s.camera({id:"camera"}),s.mesh(s.plane(),material)]);
[
 s.validate(scene(s.material('standard',{'wind-profile':'gust','wind-lateral':0.48}))^) ^ { false },
 s.validate(scene(s.material('basic',{'wind-profile':'gust-linear'}))^) ^ { false },
 s.validate(scene(s.material('standard',{'wind-profile':'gust-flutter','wind-flutter':0.012}))^) ^ { false },
 contains(message(scene(s.material('standard',{'wind-profile':'unknown'}))^),"invalid wind profile"),
 contains(message(scene(s.material('standard',{'wind-profile':'gust','wind-lateral':-1.0}))^),"invalid gust wind factors"),
 contains(message(scene(s.shader_material("void main(){gl_Position=vec4(position,1.0);}","void main(){fragment_color=vec4(1.0);}",{}, {'wind-profile':'gust'}))^),"outdoor factors")
]
