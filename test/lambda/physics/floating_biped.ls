// Twelve joint coordinates and six unactuated floating-base coordinates.
import p: lambda.physics
fn segment(id,x,y,size) => p.body(id,[p.collider(id++"Shape",'box',{size:size,density:850,friction:0.8})],
    {position:[x,y,0],'angular-damping':0.1})
let lock={'lower-limit':0,'upper-limit':0}
let ankle={motor:true,'motor-target':0,'motor-max-force':50,stiffness:80,damping:6}
fn leg(side,x) => [
    segment(side++"Thigh",x,0.70,[0.11,0.4,0.12]),
    segment(side++"Shin",x,0.30,[0.09,0.4,0.10]),
    segment(side++"Foot",x,0.05,[0.12,0.1,0.28]),
    p.joint(side++"Hip",'spherical',"pelvis",side++"Thigh",{'anchor-a':[x,-0.15,0],'anchor-b':[0,0.2,0]}),
    p.joint(side++"Knee",'hinge',side++"Thigh",side++"Shin",{'anchor-a':[0,-0.2,0],'anchor-b':[0,0.2,0],
        limits:true,'lower-limit':0,'upper-limit':2.2,motor:true,'motor-target':0,'motor-max-force':60,stiffness:60,damping:8}),
    p.joint(side++"Ankle",'six-dof',side++"Shin",side++"Foot",{'anchor-a':[0,-0.2,0],'anchor-b':[0,0.05,0],
        axes:{x:lock,y:lock,z:lock,rx:ankle,ry:lock,rz:ankle}})]
let human=<scene <physics solver:'reduced','solver-iterations':16>
    p.body("ground",[p.collider("floor",'box',{size:[8,1,8],friction:0.8})],{type:'fixed',position:[0,-0.5,0]});
    segment("pelvis",0,1.05,[0.34,0.3,0.17]); *leg("left",-0.10); *leg("right",0.10)>
let dofs=p.dynamics(human)^.coordinates
fn bend(t) => [for (c in dofs) if (c.joint=="leftKnee") t else 0]
let trace=p.simulate(human,{steps:36,sample_every:12,commands:[
    {tick:0,effort:bend(2.0)}, {tick:12,effort:bend(0)}]})^
let mid=trace.frames[1],end=trace.frames[3];
[len(dofs),len([for (c in dofs where c.joint==null) c]),len(trace.events)>=2,
    mid.joints[1].coordinate>0,abs(end.bodies[1].position[1]-1.05)<0.02,
    all([for (j in end.joints) j.linear_error<1e-9])]
