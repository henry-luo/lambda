import s: lambda.scene
let rig = <skeleton id: "rig", <bone id: "root", <bone id: "tip", position: [0, 1, 0]>>>
let geometry = s.geometry([0, 0, 0, 1, 0, 0, 0, 1, 0], {
    'skin-indices': [0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0],
    'skin-weights': [1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0],
    'morph-positions': [0, 0, 0, 0, 0, 0, 1, 0, 0]
})
let ribbon = s.mesh(geometry, s.material(), {id: "ribbon", skeleton: "rig", 'morph-weights': [0]})
let movement = s.clip("bend", [
    s.track("tip.quaternion", [0, 1], [0, 0, 0, 1, 0, 0, 1, 0], 'quaternion'),
    s.track("ribbon.morph-weights", [0, 1], [0, 1], 'vector')
])
let checked = s.validate(s.scene([s.camera(), rig, ribbon, movement]))^;
[
    checked,
    contains((s.validate(s.scene([s.camera(), ribbon, movement])) ^ { ^.message }), "reference"),
    contains((s.validate(s.scene([s.camera(), rig, ribbon, s.clip("bad", [s.track("ribbon.opacity", [0, 1], [0, 1])])])) ^ { ^.message }), "binding")
]
;
// A vector track and geometry retain all weights of an avatar-sized morph set.
import animation: lambda.scene.animation
let targets = [for (t in 0 to 56) for (i in 0 to 8) if (t == 56 and i % 3 == 0) 1 else 0]
let zeros = [for (i in 0 to 56) 0]
let end_weights = [for (i in 0 to 56) if (i == 56) 1 else 0]
let wide_geometry = s.geometry([0,0,0,1,0,0,0,1,0],{'morph-positions':targets})
let wide_mesh = s.mesh(wide_geometry,s.material(),{id:"wide",'morph-weights':zeros})^
let wide_track = s.track("wide.morph-weights",[0,1],[*zeros,*end_weights],'vector')^
let wide_clip = s.clip("wide-clip",[wide_track])^
let wide_scene = s.scene([s.camera(),wide_mesh,wide_clip])
let sample = animation.sample(wide_track,0.5)^
let bad_mesh = s.mesh(wide_geometry,s.material(),{id:"bad-wide",'morph-weights':[0,0]})^
let bad_result = s.validate(s.scene([s.camera(),bad_mesh])) ^ {^.message};
[s.validate(wide_scene)^,len(sample) == 57,abs(sample[56]-0.5) < 0.000001,contains(bad_result,"match")]
