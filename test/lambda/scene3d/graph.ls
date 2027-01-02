import s: lambda.scene
import graph: lambda.scene.graph
import img: lambda.image
let pixels=img.from_array([[[255u8,0u8,0u8,255u8],[0u8,255u8,0u8,255u8]]])^
let coat=s.graph_material([
    {id:"coord",op:'u'},{id:"uv",op:'multiply',a:"coord",b:2},
    {id:"tint",op:'sample',key:"palette",u:"uv"},
    {id:"rgb",op:'mix',a:"tint",b:[0,0,1],weight:0.25},
    {id:"alpha",op:'sample',channel:'a',key:"palette"},
    {id:"gloss",op:'parameter',key:"gloss",default:0.2},
    {id:"finish",op:'one-minus',a:"gloss"}],
    {color:"rgb",opacity:"alpha",roughness:"finish",clearcoat:0.3},
    {parameters:{palette:pixels,gloss:0.7},resolution:4})
let m=graph.lower(coat)^;
[graph.sample(coat,[0.1,0.5])^.color,graph.sample(coat,[0.9,0.5])^.color,
    graph.sample(coat)^.opacity,abs(m.roughness-0.3)<1e-8,m.type,m["alpha-mode"],starts_with(m[0].src,"data:image/png;")^];
let maps=s.graph_material([{id:"albedo",op:'texture',resource:"tiles"}],{texture:"albedo",color:[1,1,1]},{id:"wall"})
let ready=s.prepare(s.scene([s.camera(),s.resources([maps,s.texture("tiles.png",{id:"tiles"})]),s.mesh(s.plane(),"wall")]))^.scene;
[ready[1][0].type,ready[1][0].texture,ready[1][0].id];
fn invalid(nodes,surface) => graph.lower(s.graph_material(nodes,surface)) is error;
[invalid([{id:"x",op:'constant',value:1},{id:"x",op:'constant',value:0}],{metalness:"x"}),
    invalid([{id:"x",op:'u'}],{color:[0,1,0],roughness:"x"}),invalid([],{unknown:1})]
;
let panel=<mesh positions:[[0,0,0],[1,0,0],[0,1,0]],faces:[[0,1,2]],<material type:'graph',nodes:[],surface:{color:[0,1,0]}>>
let prepared=s.prepare(s.scene([s.camera(),panel]))^;
[prepared.scene[1][1].type,prepared.scene[1][1].color,len(prepared.mappings)]
