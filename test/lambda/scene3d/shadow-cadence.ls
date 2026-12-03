// A light's optional shadow cadence is finite and nonnegative.
import s: lambda.scene
fn message(scene) any^ => s.normalize(scene) ^ { ^.message }
fn scene(interval) any^ => s.scene([s.camera({id:"camera"}),<light type:'directional','cast-shadow':true,'shadow-update-interval':interval>]);
[
 s.validate(scene(0.125)^) ^ { false },
 s.validate(scene(0.0)^) ^ { false },
 contains(message(scene(-0.1)^),"invalid shadow update interval"),
 contains(message(scene("slow")^),"invalid shadow update interval")
]
