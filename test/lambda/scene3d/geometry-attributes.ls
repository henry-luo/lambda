import s: lambda.scene
// SH9: a buffer geometry's `attributes` map names per-vertex streams that shader materials read
// from location 8, ahead of instance data; together they hold at most six inputs
let VERTEX="void main(){gl_Position=vec4(position,1.0);}"
let FRAGMENT="void main(){fragment_color=vec4(1.0);}"
let POSITIONS=[0.0,0.0,0.0, 1.0,0.0,0.0, 0.0,1.0,0.0]
fn triangle(attributes) element => <geometry type:'buffer',positions:POSITIONS,attributes:attributes>
fn shader() element => s.shader_material(VERTEX,FRAGMENT,{})
fn mesh(attributes, extra) element => <mesh *:extra,triangle(attributes);shader()>
fn scene(children) element => s.scene([s.camera({id:"camera"}),*children],{camera:"camera"})
fn valid(children) => s.validate(scene(children)) ^ { false }
fn message(children) => s.normalize(scene(children)) ^ { ^.message }
let tint={tint:[1.0,0.0,0.0, 0.0,1.0,0.0, 0.0,0.0,1.0],weight:[0.5,0.5,0.5]}
fn streams(n) map => map([for (i in 0 to (n - 1)) ("s"++string(i), [0.0,0.0,0.0])]);
[
 valid([mesh(tint,{})]),
 valid([mesh(tint,{'instance-count':2,'instance-data':{shift:[0.0,1.0]}})]),
 valid([mesh(streams(6),{})]),
 valid([<mesh triangle(tint);s.material('basic',{color:"#ffffff"})>]),
 contains(message([<mesh triangle(streams(7));s.material('basic',{color:"#ffffff"})>]),"at most 6 streams"),
 contains(message([mesh(streams(7),{})]),"at most 6"),
 contains(message([mesh({tint:[1.0,0.0]},{})]),"1 to 4 numbers per vertex"),
 contains(message([mesh({tint:[for (i in 0 to 14) 0.0]},{})]),"1 to 4 numbers per vertex"),
 contains(message([mesh({position:[0.0,0.0,0.0]},{})]),"1 to 4 numbers per vertex"),
 contains(message([mesh(streams(5),{'instance-count':1,'instance-data':{a:[0.0],b:[0.0]}})]),"share at most 6 shader inputs"),
 contains(message([mesh(tint,{'instance-count':1,'instance-data':{weight:[0.0]}})]),"distinct names"),
 contains(message([<points triangle(tint);s.material('basic',{color:"#ffffff"})>]),"require triangle meshes"),
 contains(message([<mesh <geometry type:'box',attributes:tint>;shader()>]),"buffer geometry"),
 contains(message([<mesh instances:[[1.0,0.0,0.0,0.0, 0.0,1.0,0.0,0.0, 0.0,0.0,1.0,0.0, 0.0,0.0,0.0,1.0]],
   'instance-colors':[1.0,1.0,1.0],triangle(tint);s.material('basic',{color:"#ffffff"})>]),"instance colors")
]
