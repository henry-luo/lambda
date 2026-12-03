// D9.3.4: VRMA maps glTF animation targets to humanoid roles, expressions and gaze.
import vrm: lambda.scene.vrm
import vrma: lambda.scene.vrm.animation
let source = vrm.read_document("test/scene3d/assets/vrm/avatar.vrm")^
let json = source.json
let original = json.extensions.VRMC_vrm
let spec = {specVersion:"1.0",humanoid:original.humanoid,
    expressions:{preset:{happy:{node:5}},custom:{grin:{node:5}}},lookAt:{node:4}}
let animation = json.animations[0]
let channels = [animation.channels[0],animation.channels[1],animation.channels[2]]
fn document(animation_spec, clips) element => <'glb-document' json:{*:json,
    extensions:{VRMC_vrm_animation:animation_spec},animations:clips}, *content(source)>
let doc = document(spec,[{*:animation,channels:channels}])
let profile = vrma.profile(doc)^;
[len(profile.humanoid) == 15, profile.humanoid.hips == 2, profile.preset.happy == 5,
 profile.custom.grin == 5, profile.lookAt.node == 4, len(profile.clips[0].channels) == 3,
 profile.clips[0].channels[0].lookAt, profile.clips[0].channels[1].role == "hips",
 len(profile.clips[0].channels[2].expressions) == 2];
let bad_scale = document(spec,[{*:animation,channels:[{sampler:1,target:{node:2,path:"scale"}}]}])
let bad_spine = document(spec,[{*:animation,channels:[{sampler:1,target:{node:3,path:"translation"}}]}])
let invalid_scale = vrma.profile(bad_scale) ^ {^.message}
let invalid_spine = vrma.profile(bad_spine) ^ {^.message}
let duplicate = vrma.profile(document(spec,[{*:animation,channels:[channels[0],channels[0]]}])) ^ {^.message}
let bad_eyes = vrma.profile(document({*:spec,humanoid:{humanBones:{*:original.humanoid.humanBones,
    leftEye:{node:6}}}},[{*:animation,channels:channels}])) ^ {^.message}
let bad_preset = vrma.profile(document({*:spec,expressions:{preset:{lookLeft:{node:5}}}},[])) ^ {^.message};
[contains(invalid_scale,"forbidden"),contains(invalid_spine,"forbidden"),contains(duplicate,"duplicate"),
 contains(bad_eyes,"eye"),contains(bad_preset,"expression")];
let optional = vrma.profile(<'glb-document' json:{extensions:{VRMC_vrm_animation:{specVersion:"1.0"}}}>)^
let bad_version = vrma.profile(document({*:spec,specVersion:"2.0"},[])) ^ {^.message};
[len(optional.humanoid) == 0,len(optional.clips) == 0,contains(bad_version,"1.0")]
;
let path = "test/scene3d/assets/vrm/avatar-motion.vrma"
let loaded = vrma.load(path)^;
[len(loaded.clips) == 1,len(loaded.clips[0].channels) == 3,
 loaded.clips[0].channels[0].source.lookAt,
 loaded.clips[0].channels[1].source.role == "hips",
 loaded.clips[0].channels[2].source.expressions == ["happy"],
 loaded.clips[0].channels[0].track["gltf-channel"] == 0,
 loaded.clips[0].channels[1].track["gltf-channel"] == 1,
 loaded.clips[0].channels[2].track.interpolation == 'hermite',
 loaded.document.json.extensionsRequired == ["VRMC_vrm_animation"]]
;
import scene_animation: lambda.scene.animation
fn near(a,b) bool^ => len(a) == len(b) and all([for (i in 0 to len(a)^ - 1) abs(a[i]-b[i]) < 0.000001])
let gaze_half = scene_animation.sample(loaded.clips[0].channels[0].track,0.5)^
let expression_middle = scene_animation.sample(loaded.clips[0].channels[2].track,1.0)^
let before = scene_animation.sample(loaded.clips[0].channels[0].track,-1)^
let after = scene_animation.sample(loaded.clips[0].channels[0].track,3)^;
[near(gaze_half,[0,0,0.1986693308,0.9800665778])^,
 abs(expression_middle[0]-0.6) < 0.000001,near(before,[0,0,0,1])^,near(after,[0,0,0,1])^]
;
let at_one = vrma.sample(loaded,0,1)^;
[near(at_one.humanoid.hips.rotation,[0,0,0.3894183338,0.9210609794])^,
 abs(at_one.expressions.happy-0.6) < 0.000001,
 abs(at_one.lookAt.yaw) < 0.000001,abs(at_one.lookAt.pitch) < 0.000001,
 near(at_one.lookAt.rotation,[0,0,0.3894183338,0.9210609794])^];
let invalid_sample = vrma.sample(loaded,1,1) ^ {^.message};
contains(invalid_sample,"invalid clip")
;
import transform: lambda.scene.transform
let vertical = transform.quaternion_multiply(transform.quaternion_axis_angle([0,1,0],math.pi/6),
    transform.quaternion_axis_angle([1,0,0],math.pi/2))
let gaze_track = <'keyframe-track' path:"gaze.quaternion",type:'quaternion',interpolation:'linear',
    times:[0],values:vertical>
let gaze_only = {profile:{humanoid:{}},clips:[{channels:[{source:{role:null,expressions:[],lookAt:true},track:gaze_track}]}]}
let vertical_sample = vrma.sample(gaze_only,0,0)^;
[abs(vertical_sample.lookAt.yaw-30) < 0.000001,abs(vertical_sample.lookAt.pitch-90) < 0.000001]
;
let retargeted = vrma.retarget_sample(loaded,source,0,1)^
let hips = [for (node in retargeted.nodes where node.role == "hips") node][0];
[len(retargeted.nodes) >= 15,hips.node == 2,near(hips.rotation,[0,0,0.3894183338,0.9210609794])^,
 abs(retargeted.expressions.happy-0.6) < 0.000001]
;
let scaled_nodes = [for (i,node in json.nodes) {*:node,
    *:(if (node.translation == null) {} else {translation:[for (v in node.translation) v*2]}),
    *:(if (i == profile.humanoid.hips) {rotation:transform.quaternion_axis_angle([0,0,1],0.2)} else {})}]
let larger = <'glb-document' json:{*:json,nodes:scaled_nodes}>
let retargeted_larger = vrma.retarget_sample(loaded,larger,0,1)^
let larger_hips = [for (node in retargeted_larger.nodes where node.role == "hips") node][0]
let scaled_only = [for (node in json.nodes) {*:node,
    *:(if (node.translation == null) {} else {translation:[for (v in node.translation) v*2]})}]
let uniformly_scaled = vrma.retarget_sample(loaded,<'glb-document' json:{*:json,nodes:scaled_only}>,0,1)^
let scaled_hips = [for (node in uniformly_scaled.nodes where node.role == "hips") node][0];
[near(larger_hips.rotation,transform.quaternion_axis_angle([0,0,1],1.0))^,
 scaled_hips.translation == null]
;
let unsafe_clip = {*:loaded.clips[0],channels:[*loaded.clips[0].channels,
    {source:{node:1,path:"rotation",role:null,expressions:[],lookAt:false},track:null}]}
let unsafe_source = {*:loaded,clips:[unsafe_clip]}
let unsafe_ancestor = vrma.retarget_sample(unsafe_source,source,0,1) ^ {^.message}
let nonuniform_nodes = [for (i,node in json.nodes) if (i == 2) {*:node,scale:[1,2,1]} else node]
let nonuniform_target = vrma.retarget_sample(loaded,<'glb-document' json:{*:json,nodes:nonuniform_nodes}>,0,1)^
let nonuniform_hips = [for (node in nonuniform_target.nodes where node.role == "hips") node][0];
[contains(unsafe_ancestor,"ancestor"),near(nonuniform_hips.rotation,hips.rotation)^]
;
// Three-vrm 3.5.5: rotated, nonuniform parent produces a sheared world rest frame.
let sheared_nodes = [for (i,node in json.nodes) if (i == 0) {*:node,scale:[2,1,0.5]}
    else if (i == 1) {*:node,rotation:[0,0,0.34289780745545134,0.9393727128473789]} else node]
let sheared_sample = vrma.retarget_sample(loaded,<'glb-document' json:{*:json,nodes:sheared_nodes}>,0,1)^
let sheared_hips = [for (node in sheared_sample.nodes where node.role == "hips") node][0];
near(sheared_hips.rotation,[0,0,0.37830971361450605,0.8947866217629012])^
;
let target_avatar = vrm.load("test/scene3d/assets/vrm/avatar.vrm",{id:"avatar"})^
let sheared_target = {*:target_avatar,document:<'glb-document' json:{*:json,nodes:sheared_nodes}>}
let shear_error = vrma.target_frame(loaded,sheared_target,0,1) ^ {^.message};
contains(shear_error,"sheared rest frame")
;
let target_json = target_avatar.document.json
let target_data = target_json.extensions.VRMC_vrm
let animated_target = {*:target_avatar,document:<'glb-document' json:{*:target_json,extensions:{*:target_json.extensions,
    VRMC_vrm:{*:target_data,lookAt:{type:"expression"}}}} >}
let changes = vrma.target_edits(loaded,animated_target,0,1)^
let hips_edits = [for (change in changes where contains(change.id,"node-2")^ and change.attribute == "quaternion") change]
let morph_edits = [for (change in changes where change.attribute == "morph-weights") change]
let missing_look = vrma.target_edits(loaded,target_avatar,0,1) ^ {^.message};
[len(hips_edits) >= 2,len(morph_edits) > 0,abs(morph_edits[0].value[0]-0.48) < 0.000001,
 contains(missing_look,"look-at")]
;
let expression_state = vrm.expression_updates(animated_target,{happy:1})^
let rest = vrma.rest_edits(animated_target,changes,expression_state)^
let rest_hips = [for (change in rest where contains(change.id,"node-2")^ and change.attribute == "quaternion") change]
let rest_morph = [for (change in rest where change.attribute == "morph-weights") change]
let missing_rest = vrma.rest_edits(animated_target,[{id:"missing",attribute:"quaternion",value:[0,0,0,1]}],expression_state) ^ {^.message};
[len(rest_hips)>=2,all([for (change in rest_hips) change.value==[0,0,0,1]]),
 len(rest_morph)>0,abs(rest_morph[0].value[0]-0.8)<0.000001,contains(missing_rest,"missing source node")]
;
let constrained_nodes = [for (i,node in target_json.nodes) if (i == 3)
    {*:node,extensions:{VRMC_node_constraint:{specVersion:"1.0",constraint:{rotation:{source:2}}}}} else node]
let constrained_target = {*:animated_target,document:<'glb-document' json:{*:animated_target.document.json,nodes:constrained_nodes}>}
let constrained_edits = vrma.target_edits(loaded,constrained_target,0,1)^
let spine_edits = [for (change in constrained_edits where contains(change.id,"node-3")^ and
    change.attribute == "quaternion") change]
let invalid_nodes = [for (i,node in constrained_nodes) if (i == 3)
    {*:node,extensions:{VRMC_node_constraint:{specVersion:"1.0",constraint:{rotation:{source:3}}}}} else node]
let bad_constraint = vrma.target_edits(loaded,{*:constrained_target,
    document:<'glb-document' json:{*:animated_target.document.json,nodes:invalid_nodes}>},0,1) ^ {^.message};
[len(spine_edits) > 0,all([for (item in spine_edits) near(item.value,hips.rotation)^]),
 contains(bad_constraint,"constraint")]
;
let spring_target = vrm.load("test/scene3d/assets/vrm/avatar-motion-spring.vrm",{id:"spring"})^
let spring_start = vrma.target_frame(loaded,spring_target,0,0,{springs:true})^
let spring_next = vrma.target_frame(loaded,spring_target,0,0,{springs:true,
    'spring-states':spring_start.states,'spring-rotations':spring_start.rotations,'spring-steps':1})^
let spring_repeat = vrma.target_frame(loaded,spring_target,0,0,{springs:true,
    'spring-states':spring_start.states,'spring-rotations':spring_start.rotations,'spring-steps':1})^
let spring_held = vrma.target_frame(loaded,spring_target,0,0,{springs:true,
    'spring-states':spring_next.states,'spring-rotations':spring_next.rotations,'spring-steps':0})^
let spring_moved = vrma.target_frame(loaded,spring_target,0,1,{springs:true,
    'spring-states':spring_start.states,'spring-rotations':spring_start.rotations,'spring-steps':1})^
let bad_steps = vrma.target_frame(loaded,spring_target,0,0,{springs:true,'spring-steps':4}) ^ {^.message};
[len(spring_start.states) == 1,len(spring_next.rotations) == 1,
 not near(spring_next.rotations[0].rotation,spring_start.rotations[0].rotation)^,
 near(spring_repeat.rotations[0].rotation,spring_next.rotations[0].rotation)^,
 near(spring_held.rotations[0].rotation,spring_next.rotations[0].rotation)^,contains(bad_steps,"step"),
 near(spring_next.rotations[0].rotation,[0,0,-0.06213744155632879,0.9980676020975904])^,
 near(spring_moved.rotations[0].rotation,[0,0,-0.7353478713060093,0.677689831829961])^]
;
let shared_node = {*:spec,expressions:{preset:{happy:{node:4}}},lookAt:{node:4}}
let shared_animation = {*:animation,channels:[{sampler:0,target:{node:4,path:"rotation"}},
    {sampler:2,target:{node:4,path:"translation"}}]}
let shared_profile = vrma.profile(document(shared_node,[shared_animation]))^;
[shared_profile.clips[0].channels[0].lookAt,
 len(shared_profile.clips[0].channels[0].expressions) == 0,
 shared_profile.clips[0].channels[1].expressions == ["happy"],
 not shared_profile.clips[0].channels[1].lookAt]
;
// Rotation-only VRMA leaves the target's authored hip translation untouched.
let offset_nodes = [for (i,node in target_json.nodes) if (i == 2) {*:node,translation:[0.1,0.2,0.3]} else node]
let offset_target = {*:animated_target,document:<'glb-document' json:{*:animated_target.document.json,nodes:offset_nodes}>}
let offset_sample = vrma.retarget_sample(loaded,offset_target.document,0,1)^
let offset_hips = [for (node in offset_sample.nodes where node.role == "hips") node][0]
let offset_edits = vrma.target_edits(loaded,offset_target,0,1)^
let hip_positions = [for (change in offset_edits where contains(change.id,"node-2")^ and change.attribute == "position") change];
[offset_hips.translation == null,len(hip_positions) == 0]
