import usd: lambda.scene.usd
import stage: lambda.scene.stage
import p: lambda.physics
fn servo(target) => {motor:true,'motor-target':target,stiffness:40,damping:8,'motor-max-force':10,'motor-acceleration':true}
let lock={'lower-limit':0,'upper-limit':0}
let obj=<scene articulation:true,
    <physics gravity:[0,0,0]>
    <'rigid-body' id:"tool",type:'dynamic',<collider id:"ball",shape:'sphere',radius:0.5>>
    <joint id:"head",type:'six-dof','body-a':"world-anchor",'body-b':"tool",
        axes:{x:{*:servo(0.5),'upper-limit':0.2},y:servo(-0.12),z:lock,rx:servo(0.15),ry:servo(0.25),rz:lock}>>
let source=usd.from_scene(obj)^
let rig=stage.project(stage.compose(source)^,{physics:true})^.scene
let end=p.simulate(rig,{steps:240,sample_every:240})^.frames[1].joints[0];
[rig[3].articulated,rig[3].type,abs(end.translation[0]-0.2)<1e-6,abs(end.translation[1]+0.12)<1e-4,
    abs(end.translation[2])<1e-8,abs(end.rotation_vector[0]-0.15)<1e-4,
    abs(end.rotation_vector[1]-0.25)<1e-4,abs(end.rotation_vector[2])<1e-8];
fn link(id,x=0,speed=0) => <'rigid-body' id:id,type:'dynamic',position:[x,0,0],'linear-velocity':[speed,0,0],
    <collider id:id++"Shape",shape:'box',size:[1,1,1],density:1>>
let robot=<scene articulation:true,<physics gravity:[0,-10,0]>
    link("base");link("tip");link("free");
    <joint id:"pivot",type:'fixed','body-a':"world-anchor",'body-b':"base">
    <joint id:"elbow",type:'hinge','body-a':"base",'body-b':"tip">
    <joint id:"separate",type:'fixed','body-a':"tip",'body-b':"free",'exclude-from-articulation':true>>
let scene=stage.project(stage.compose(usd.from_scene(robot)^)^,{physics:true})^.scene;
[for (j in scene where name(j)^=='joint') j.articulated];
let malformed=<scene <physics> link("base");link("tip");
    <joint id:"bad",type:'six-dof','body-a':"base",'body-b':"tip",axes:{unknown:{}}>>;
p.validate(malformed) is error;
// One sweep distributes initial momentum across a floating chain.
fn bar(id,a,b) => <joint id:id,type:'fixed','body-a':a,'body-b':b,'anchor-a':[1,0,0]>
let floating=<scene articulation:true,<physics gravity:[0,0,0],'solver-iterations':1>
    link("a",0,3);link("b",1,0);link("c",2,0);bar("ab","a","b");bar("bc","b","c")>
let step=p.simulate(floating,{steps:1})^.frames[1];
[for (b in step.bodies) abs(b.velocity[0]-1)<1e-10]
