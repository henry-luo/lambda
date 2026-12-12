// SH17 target options: a scene's antialias flag and a picture's depth-buffer flag
import s: lambda.scene
fn message(scene) any^ => s.validate(scene) ^ { ^.message }
let camera=s.camera({id:"camera"})
fn stage(children, options={}) element^ => s.scene([camera,*children],{camera:"camera",*:options});
[
 s.validate(stage([],{antialias:false})) ^ { ^.message },
 s.validate(stage([],{antialias:true})) ^ { ^.message },
 contains(message(stage([],{antialias:"no"})),"antialias must be a boolean"),
 s.validate(stage([s.picture("mirror",8,8,[],{'depth-buffer':false})])) ^ { ^.message },
 contains(message(stage([s.picture("mirror",8,8,[],{'depth-buffer':0})])),"depth-buffer or after-view flag"),
 contains(message(stage([s.picture("mirror",8,8,[],{mipmaps:1})])),"mipmaps flag or background")
]
