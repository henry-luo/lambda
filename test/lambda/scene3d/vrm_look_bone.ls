// D9.3.4: bone gaze resolves glTF eye roles and rest-relative rotations.
import vrm: lambda.scene.vrm
import t: lambda.scene.transform
fn near(a,b) bool^ => len(a) == len(b) and all([for (i in 0 to len(a)^ - 1) abs(a[i]-b[i]) < 0.000001])
let original = vrm.read_document("test/scene3d/assets/vrm/avatar.vrm")^
let json = original.json, data = json.extensions.VRMC_vrm
let bones = {*:data.humanoid.humanBones,leftEye:{node:6},rightEye:{node:11}}
let look = {type:"bone",rangeMapHorizontalInner:{inputMaxValue:90,outputScale:20},
    rangeMapHorizontalOuter:{inputMaxValue:90,outputScale:40},
    rangeMapVerticalDown:{inputMaxValue:90,outputScale:30},rangeMapVerticalUp:{inputMaxValue:90,outputScale:30}}
fn doc(config) element => <'glb-document' json:{*:json,extensions:{*:json.extensions,
    VRMC_vrm:{*:data,humanoid:{humanBones:bones},lookAt:config}}}>
let parent = t.quaternion_axis_angle([0,1,0],0.3)
let frames = {leftEye:{rest:t.quaternion_axis_angle([0,0,1],0.2),parentWorld:parent},
    rightEye:{rest:t.quaternion_axis_angle([0,0,1],-0.1),parentWorld:parent}}
let both = vrm.look_at_bone_rotations(doc(look),30,15,frames)^;
[len(both) == 2,both[0].node == 6,both[1].node == 11,
 near(both[0].rotation,[0.054250582262974335,0.1111215432769363,0.10698972743872773,0.9865404579470965])^,
 near(both[1].rotation,[0.03939401095250599,0.0601335190992469,-0.03941454065525776,0.9966336166148266])^];
let asymmetric = {*:look,rangeMapVerticalDown:{inputMaxValue:90,outputScale:60},
    rangeMapVerticalUp:{inputMaxValue:90,outputScale:10}}
let simple = {leftEye:{rest:[0,0,0,1],parentWorld:[0,0,0,1]},
    rightEye:{rest:[0,0,0,1],parentWorld:[0,0,0,1]}}
let down = vrm.look_at_bone_rotations(doc(asymmetric),0,45,simple)^
let up = vrm.look_at_bone_rotations(doc(asymmetric),0,-45,simple)^;
[near(down[0].rotation,t.quaternion_axis_angle([1,0,0],math.pi/6))^,
 near(up[0].rotation,t.quaternion_axis_angle([1,0,0],0-math.pi/36))^];
let bad_frame = vrm.look_at_bone_rotations(doc(look),30,15,{}) ^ {^.message}
let bad_type = vrm.look_at_bone_rotations(doc({type:"expression"}),30,15,frames) ^ {^.message};
[contains(bad_frame,"rest frame"),contains(bad_type,"bone look-at")]
;
let identity = [1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]
let target = vrm.look_at_target_bone_rotations(doc(look),identity,[1,0,1],simple)^
let angles = vrm.look_at_bone_rotations(doc(look),45,0,simple)^;
[near(target[0].rotation,angles[0].rotation)^,near(target[1].rotation,angles[1].rotation)^]
