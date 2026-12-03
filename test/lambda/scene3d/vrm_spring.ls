// D9.3.4/S12.1.1v5: spring steps are pure values driven by caller-provided frames.
import vrm: lambda.scene.vrm
import t: lambda.scene.transform

fn near(a,b) bool^ => len(a) == len(b) and all([for (i in 0 to len(a)^ - 1) abs(a[i]-b[i]) < 0.000001])
let identity = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]
let frame = {origin:[0,0,0],restWorld:identity,length:1}
let rest = vrm.spring_initialize(frame,[0,1,0],[0,0,0,1])^
let options = {stiffness:1,dragForce:0.5,gravityDir:[1,0,0],gravityPower:2}
let first = vrm.spring_step(rest,frame,options,0.1)^
let second = vrm.spring_step(first,frame,options,0.1)^;
[near(first.current,[0.17888543819998318,0.9838699100999075,0])^,
 near(first.rotation,[0,0,-0.08980559531591707,0.9959593139531121])^,
 near(second.current,[0.3991467573829965,0.916887051970219,0])^,
 near(second.rotation,[0,0,-0.2038540507689029,0.9790012900834756])^,
 vrm.spring_step(rest,frame,options,0)^ == rest];
let collider_sphere = {*:options,hitRadius:0.1,colliders:[{type:"sphere",center:[0.2,0.9,0],radius:0.2}]}
let collider_capsule = {*:options,hitRadius:0.1,colliders:[{type:"capsule",center:[0.2,0.9,-0.2],tail:[0.2,0.9,0.2],radius:0.2}]}
let expected_collision = [0.10584002098611481,0.9943831705925331,0];
[near((vrm.spring_step(rest,frame,collider_sphere,0.1)^).current,expected_collision)^,
 near((vrm.spring_step(rest,frame,collider_capsule,0.1)^).current,expected_collision)^];
let qy = [0,0.7071067811865476,0,0.7071067811865476]
let qz = [0,0,0.3826834323650898,0.9238795325112867]
let matrix = t.multiply(t.compose([1,2,3],qy,[1,1,1]),t.compose([0,0,0],qz,[1,1,1]))^
let rotated_frame = {origin:[1,2,3],restWorld:matrix,length:1}
let rotated = vrm.spring_initialize(rotated_frame,[0,1,0],qz)^
let rotated_first = vrm.spring_step(rotated,rotated_frame,options,0.1)^
let rotated_second = vrm.spring_step(rotated_first,rotated_frame,options,0.1)^;
[near(rotated_first.current,[1.1788854381999831,2.6957010852370433,3.6957010852370433])^,
 near(rotated_first.rotation,[0.08296955141736741,0.03436711346108543,0.3811371287595569,0.920146425375263])^,
 near(rotated_second.current,[1.3991467573829965,2.6483370520302842,3.6483370520302842])^,
 near(rotated_second.rotation,[0.18833658512490636,0.07801156784977112,0.37464757397899545,0.904479254210268])^];
let bad_drag = vrm.spring_step(rest,frame,{dragForce:1.5},0.1) ^ {^.message}
let bad_delta = vrm.spring_step(rest,frame,options,-1) ^ {^.message}
let bad_center = vrm.spring_step(rest,{*:frame,center:identity},options,0.1) ^ {^.message}
let bad_collider = vrm.spring_step(rest,frame,{colliders:[{type:"plane",center:[0,0,0],radius:1}]},0.1) ^ {^.message}
let bad_child = vrm.spring_initialize(frame,[0,0,0],[0,0,0,1]) ^ {^.message};
[contains(bad_drag,"invalid"),contains(bad_delta,"invalid"),contains(bad_center,"center space"),
 contains(bad_collider,"invalid collider"),contains(bad_child,"undefined")]
;
let reversed = {*:rest,current:[0,-1,0],previous:[0,-1,0]}
let flip = vrm.spring_step(reversed,frame,{stiffness:0,dragForce:0,gravityPower:0},0.1)^
let coincident = vrm.spring_step(rest,frame,{stiffness:0,dragForce:0,gravityPower:0,
    colliders:[{type:"sphere",center:[0,1,0],radius:0.5}]},0.1) ^ {^.message};
[near(flip.rotation,[0,0,1,0])^,contains(coincident,"undefined"),
    vrm.spring_initialize(frame,[0,1,0],[0,0,0,1])^ == rest]
;
let center0 = identity
let center1 = t.compose([1,0,0],[0,0,0.7071067811865476,0.7071067811865476],[1,1,1])
let center2 = t.compose([2,0,0],[0,0,0.5,0.8660254037844386],[1,1,1])
let centered = vrm.spring_initialize_center(frame,[0,1,0],[0,0,0,1],center0)^
let center_first = vrm.spring_step_center(centered,frame,options,0.1,center0)^
let center_second = vrm.spring_step_center(center_first,{origin:[1,0,0],restWorld:center1,length:1},options,0.1,center1)^
let center_third = vrm.spring_step_center(center_second,{origin:[2,0,0],restWorld:center2,length:1},options,0.1,center2)^;
[near(center_first.current,[0.17888543819998318,0.9838699100999075,0])^,
 near(center_second.current,[0.04386870884810401,0.29293848173329573,0])^,
 near(center_second.rotation,[0,0,-0.14810251322665666,0.988972014556503])^,
 near(center_third.current,[1.460838496602959,0.8422023944721615,0])^,
 near(center_third.rotation,[0,0,-0.2366128103880596,0.9716040232318226])^,
 vrm.spring_step_center(center_first,frame,options,0,center1)^ == center_first]
;
let bad_center_initial = vrm.spring_initialize_center(frame,[0,1,0],[0,0,0,1],[1,2]) ^ {^.message}
let bad_center_step = vrm.spring_step_center(centered,frame,options,0.1,[1,2]) ^ {^.message}
let missing_center_state = vrm.spring_step_center(rest,frame,options,0.1,center0) ^ {^.message};
[contains(bad_center_initial,"center matrix"),contains(bad_center_step,"center matrix"),
 contains(missing_center_state,"center matrix"),
 vrm.spring_initialize_center(frame,[0,1,0],[0,0,0,1],center0)^ == centered]
