// physical Fresnel rim options and animation validation
import s: lambda.scene
fn message(scene) any^ => s.validate(scene) ^ { ^.message }
let camera=s.camera({id:"camera"})
fn stage(material,clips=[]) any^ => s.scene([camera,s.mesh(s.plane(),material)^,*clips],{camera:"camera"});
let good=s.material('physical',{id:"glass",'fresnel-rim':[0.1,0.2,0.3]})
let clip=s.clip("cycle",[s.track("glass.fresnel-rim",[0.0,1.0],[0.1,0.2,0.3,0.4,0.5,0.6],'vector')^])^;
[
 s.validate(stage(good,[clip])^) ^ { ^.message },
 contains(message(stage(s.material('physical',{'fresnel-rim':[-1.0,0.0,0.0]}))^),"fresnel rim"),
 contains(message(stage(s.material('physical',{'fresnel-rim':[0.0,0.0]}))^),"fresnel rim"),
 contains(message(stage(s.material('physical',{'fresnel-rim':"bad"}))^),"fresnel rim"),
 contains(message(stage(s.material('basic',{'fresnel-rim':[0.0,0.0,0.0]}))^),"fresnel rim"),
 contains(message(stage(good,[s.clip("bad",[s.track("glass.fresnel-rim",[0.0,1.0],[0.0,0.0,1.0,1.0],'vector')^])^])^),"animation")
]
