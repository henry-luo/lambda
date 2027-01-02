import p: lambda.physics
import usd: lambda.scene.usd
import stage: lambda.scene.stage

fn link(id,y) => p.body(id,[p.collider(id++"Box",'box',{size:[1,1,1],density:1})],{position:[0,y,0]})
fn rig(n) => <scene <physics solver:'reduced',gravity:[0,0,0]> <'rigid-body' id:"root",type:'fixed'>;
    *[for (i in 1 to n) link("link"++string(i),i)];
    *[for (i in 1 to n) p.joint("j"++string(i),'hinge',if (i==1) "root" else "link"++string(i - 1),"link"++string(i),
        {'anchor-a':[0,0.5,0],'anchor-b':[0,-0.5,0]})]>
let sizes=[for (i in 3 to 18) len(p.dynamics(rig(i))^.coordinates)];
sizes;
let arm=rig(3)
let at=p.dynamics(arm,{desired:[1.0,2.0,3.0]})^
let forward=p.dynamics(arm,{effort:at.inverse})^
let load=p.dynamics(arm,{external:[{type:'force',body:"link3",value:[0,0,1]}]})^
let end=p.simulate(arm,{steps:1,commands:[{tick:0,effort:at.inverse}]})^.frames[1];
[at.coordinates[2].joint,at.coordinates[2].axis,abs(at.mass_matrix[2][2]-5/12)<1e-10,
    all([for (x in abs(forward.acceleration-[1,2,3])) x<1e-9]),
    abs(load.inverse[0]+2.5)<1e-9,abs(end.bodies[3].angular_velocity[0]-6/120)<1e-9,
    p.dynamics(arm,{effort:[1,2]}) is error,p.simulate(arm,{solver:'other'}) is error];
let floating=<scene <physics solver:'reduced',gravity:[0,-9.81,0]>
    link("pelvis",1.5);link("foot",0.5);
    p.joint("ankle",'spherical',"pelvis","foot",{'anchor-a':[0,-0.5,0],'anchor-b':[0,0.5,0]});
    p.body("floor",[p.collider("floorBox",'box',{size:[10,1,10]})],{type:'fixed',position:[0,-0.5,0]})>
let dyn=p.dynamics(floating)^
let step=p.simulate(floating,{steps:90,sample_every:90})^.frames[1];
[len(dyn.coordinates),dyn.coordinates[0].joint,dyn.coordinates[6].joint,abs(dyn.acceleration[1]+9.81)<1e-10,
    abs(step.bodies[0].position[1]-1.5)<0.01,step.joints[0].linear_error<1e-10];
let projected=stage.project(usd.read_stage(usd.from_scene(arm)^)^,{physics:true,solver:'reduced'})^.scene;
[[for (node in projected where name(node)^=='physics') node.solver][0],len(p.dynamics(projected)^.coordinates)]
