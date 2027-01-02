import usd: lambda.scene.usd
import stage: lambda.scene.stage
let obj=<scene <resources
    <texture id:"color",src:"grid.png",'uv-set':1,'uv-transform':[0,-3,0.1,2,0,0.2]>
    <texture id:"orm",src:"grid.png",'color-space':'linear'>
    <material id:"coat",type:'physical',texture:"color",opacity:0.65,'alpha-mode':'blend',metalness:0.8,roughness:0.35,ior:1.45,clearcoat:0.7,
        'normal-texture':"orm",'normal-scale':0.7,'occlusion-strength':0.4,'metal-rough-texture':"orm",'occlusion-texture':"orm",emissive:"#336699">>
    <mesh name:"Panel",positions:[[0,0,0],[1,0,0],[1,1,0],[0,1,0]],faces:[[0,1,2,3]],
        uvs:[[0,0],[1,0],[1,1],[0,1]],uvs1:[[0,0],[0,1],[1,1],[1,0]],material:"coat">>
let pixels=input("test/scene3d/assets/pbr/checker.png",'binary')^
let data=usd.encode(obj,'usdz',{resources:{'grid.png':pixels}})^
let s=usd.read_stage(data)^
let result=stage.project(s)^
let m=result.group[0][1];
let uv=m[0]["uv-transform"];
[m.type,abs(m.roughness-0.35)<1e-6,abs(m.metalness-0.8)<1e-6,abs(m.clearcoat-0.7)<1e-6,
    abs(m.ior-1.45)<1e-6,m.emissive,m["alpha-mode"],abs(m.opacity-0.65)<1e-6,
    all([for (v in abs(uv-[0,-3,0.1,2,0,0.2])) v<1e-6]),m[0]["uv-set"],len(result.group[1]),
    abs(m["normal-scale"]-0.7)<1e-6,abs(m["occlusion-strength"]-0.4)<1e-6];
let graph=input("test/scene3d/assets/usd/shading.usda",'usda')^
let material=stage.project(stage.compose(graph)^)^.group[0][1]
let cyclic=stage.compose(parse(replace(graph.source,"Coat.inputs:finish","Coat/Graph.inputs:finish"),'usda')^)^;
[material.type,abs(material.roughness-0.32)<1e-6,stage.project(cyclic) is error,
    stage.project(cyclic,{preview:true})^.diagnostics[0].reason]
