// Built-in instanced colors retain one linear RGB multiplier per matrix.
import s: lambda.scene
fn message(scene) any^ => s.normalize(scene) ^ { ^.message }
let identity=[1.0,0.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,0.0,1.0]
let mirrored=[-1.0,0.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,0.0,1.0,0.0,1.0,0.0,0.0,1.0]
let vertex="void main(){gl_Position=projection_matrix*view_matrix*vec4(position,1.0);}"
let fragment="void main(){fragment_color=vec4(1.0);}"
fn scene(options, material=s.material('basic')) any^ => s.scene([s.camera({id:"camera"}),s.mesh(s.plane(),material,{*:options})]);
[
 s.validate(scene({instances:[identity,mirrored],'instance-colors':[1.2,0.0,0.0,0.0,0.5,0.0]})^) ^ { false },
 s.validate(scene({instances:[identity],'instance-colors':[0.1,0.2,0.3]},s.material('basic',{transparent:true}))^) ^ { false },
 contains(message(scene({'instance-colors':[1.0,0.0,0.0]})^),"instance colors"),
 contains(message(scene({instances:[identity],'instance-colors':[1.0,0.0]})^),"instance colors"),
 contains(message(scene({instances:[identity],'instance-colors':[1.0,-0.1,0.0]})^),"instance colors"),
 contains(message(scene({instances:[identity],'instance-colors':[1.0,0.0,0.0]},s.shader_material(vertex,fragment,{}))^),"instance colors")
]
