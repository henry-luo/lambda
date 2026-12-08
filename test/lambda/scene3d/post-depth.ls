import s: lambda.scene
import post: lambda.scene.postprocessing
let COPY="void main(){fragment_color=texture(color_input,gl_FragCoord.xy/resolution);}"
fn scene(passes) => s.scene([s.camera({id:"camera"}),post.chain(passes)],{camera:"camera"})
fn valid(passes) => s.validate(scene(passes)) ^ { false }
fn message(passes) => s.normalize(scene(passes)) ^ { ^.message }
let a=post.shader(COPY,{}, {'half-target':'a','depth-input':true,'shadow-input':true})
let b=post.shader(COPY,{}, {'half-target':'b','half-a-input':true})
let join=post.shader(COPY,{}, {'half-a-input':true,'half-b-input':true});
[
 valid([a,b,join]),
 valid([a,post.shader(COPY,{}, {'half-a-input':true})]),
 contains(message([join]),"earlier different target"),
 contains(message([post.shader(COPY,{}, {'half-target':'a','half-a-input':true})]),"earlier different target"),
 contains(message([post.shader(COPY,{}, {'half-target':'c'})]),"half-target"),
 contains(message([post.shader(COPY,{}, {'depth-input':1})]),"boolean"),
 contains(message([post.shader(COPY,{}, {domain:'display','depth-input':true})]),"linear shader"),
 contains(message([post.effect('bloom',{'half-target':'a'})]),"linear shader"),
 contains(message([post.shader(COPY,{scene_depth:1})]),"uniform name"),
 valid([a,post.shader(COPY,{}, {'depth-input':true,'history-input':true})]),
 contains(message([post.shader(COPY,{}, {'history-input':true}),post.shader(COPY,{}, {'history-input':true})]),"history input"),
 valid([post.shader(COPY,{}, {'half-target':'a','history-input':true}),post.shader(COPY,{}, {'history-input':true,'half-a-input':true})]),
 contains(message([post.shader(COPY,{}, {'half-target':'a','history-input':true}),post.shader(COPY,{}, {'half-target':'a','history-input':true})]),"history input"),
 contains(message([post.shader(COPY,{}, {'half-target':'a','history-input':true}),post.shader(COPY,{}, {'half-target':'a'})]),"one writer"),
 contains(message([post.shader(COPY,{}, {'half-target':'b'}),post.shader(COPY,{}, {'half-target':'b','history-input':true})]),"one writer"),
 contains(message([post.shader(COPY,{}, {'history-input':1})]),"boolean"),
 contains(message([post.effect('bloom',{'history-input':true})]),"linear shader"),
 contains(message([post.shader(COPY,{scene_history:1})]),"uniform name")
]
