import usd: lambda.scene.usd
import stage: lambda.scene.stage
import s: lambda.scene
import graph: lambda.scene.graph

fn panel(m) => <mesh name:"Badge",positions:[[-1,-1,0],[1,-1,0],[0,1,0]],faces:[[0,1,2]],
    uvs:[[0,0],[1,0],[0.5,1]],m>
let coat=s.graph_material([{id:"t",op:'parameter',key:"heat",default:1},
    {id:"pigment",op:'mix',a:[1,0,0],b:[0,1,0],weight:"t"},
    {id:"finish",op:'multiply',a:"t",b:0.5}],{color:"pigment",roughness:"finish",clearcoat:"t"})
let prepared=s.prepare(s.scene([s.camera(),s.mesh(s.plane(),coat)]))^.scene
let layer=usd.encode(panel(coat))^
let draw=stage.project(usd.read_stage(usd.encode(panel(coat),'usdz')^)^,{trustedShaders:true})^.group[0][1];
[prepared[1][1].color,draw.type,draw.color,draw.roughness,draw.clearcoat,not contains(layer,"glsl")^];
let ramp=s.graph_material([{id:"u",op:'u'},{id:"rgb",op:'multiply',a:"u",b:[1,0,1]}],{color:"rgb"},{resolution:4})
let tex=usd.load(usd.encode(panel(ramp),'usdz')^)^;
[graph.sample(ramp,[0.5,0])^.color,starts_with(tex[0][1][0].src,"data:image/png;base64,")^];
let legacy=<material type:'shader',vertex:"void main(){}",fragment:"void main(){}">
let app=parse("#usda 1.0\ndef Cube \"Box\" {\nrel material:binding = </Box/Paint>\ndef Material \"Paint\" {\ntoken outputs:surface.connect = </Box/Paint/S.outputs:surface>\ndef Shader \"S\" {\nuniform token info:id = \"Demo\"\nfloat inputs:gain = 0.25\ntoken outputs:surface\n}\n}\n}\n",'usda')^
let unbound=stage.compose(app)^;
[usd.from_scene(panel(legacy)) is error,stage.project(unbound,{trustedShaders:true,shaders:{Demo:legacy}}) is error,
    stage.project(unbound,{preview:true})^.group[0][1].type,
    graph.sample(s.graph_material([{id:"x",op:'add',a:"x",b:1}],{color:"x"})) is error,
    graph.sample(s.graph_material([{id:"x",op:'glsl',a:1,b:0}],{opacity:"x"})) is error,
    graph.sample(s.graph_material([],{roughness:[1,1,1]})) is error]
