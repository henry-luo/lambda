import usd: lambda.scene.usd
import stage: lambda.scene.stage
import p: lambda.physics
let scene=<scene <physics gravity:[0,0,0]>
    <'rigid-body' id:"base",type:'fixed',<collider id:"stub",shape:'box',size:[1,1,1]>>
    <'rigid-body' id:"shaft",type:'dynamic',<collider id:"ball",shape:'sphere',radius:0.5>>
    <joint id:"servo",type:'hinge','body-a':"base",'body-b':"shaft",motor:true,'motor-target':0.4,
        'motor-speed':0,stiffness:4,damping:1,'motor-max-force':3,'break-torque':5>>
let v=stage.project(stage.compose(usd.from_scene(scene)^)^,{physics:true})^
let j=v.scene[2]
let trace=p.simulate(v.scene,{steps:240,sample_every:240})^;
[j.motor,j["motor-acceleration"],abs(j.stiffness-4)<1e-6,j["break-torque"],abs(trace.frames[1].joints[0].coordinate-0.4)<0.0001];
let accelerated=<scene scene[0];scene[1];scene[2];
    <joint *:scene[3],'motor-acceleration':true,stiffness:100,damping:15>>
let a=stage.project(stage.compose(usd.from_scene(accelerated)^)^,{physics:true})^.scene;
[a[2]["motor-acceleration"],a[2].stiffness,a[2].damping,p.validate(a)^];
let filtered=stage.project(usd.read_stage("test/scene3d/assets/usd/filter.usda")^,{physics:true})^.scene
let bodies=[for (n in filtered where n.physics!=null) n.physics.id]
let events=p.simulate(filtered,{steps:1})^.events;
[len(events),events[0].type,events[0].body_a==bodies[0],events[0].body_b==bodies[3]]
let rig=stage.project(usd.read_stage("test/scene3d/assets/usd/slider.usda")^,{physics:true})^.scene
let end=p.simulate(rig,{steps:240,sample_every:240})^.frames[1];
[rig[3].type,rig[3]["lower-limit"],rig[3]["upper-limit"],rig[3]["break-force"],end.bodies[1].mass,
    abs(end.joints[0].coordinate-0.15)<1e-6,abs(end.bodies[1].position[1]-0.15)<1e-6]
