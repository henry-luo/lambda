import s: lambda.scene
import post: lambda.scene.postprocessing
// SH8: a picture holds groups and drawables that materials and effects sample by its ID
let READ="uniform sampler2D mirror;void main(){fragment_color=texture(mirror,vec2(0.5));}"
let COPY="uniform sampler2D mirror;void main(){fragment_color=texture(mirror,gl_FragCoord.xy/resolution);}"
fn reader() element => s.shader_material("void main(){gl_Position=vec4(position,1.0);}",READ,{mirror:"mirror"})
fn square(material) element => <mesh s.plane([1.0,1.0,1.0]);material>
let red=square(s.material('basic',{color:"#ff0000"}))
fn scene(children) element => s.scene([s.camera({id:"camera"}),*children],{camera:"camera"})
fn shown(pictures) element => scene([*pictures,square(reader())])
fn valid(children) => s.validate(scene(children)) ^ { false }
fn message(children) => s.normalize(scene(children)) ^ { ^.message }
let mirror=s.picture("mirror",64,32,[s.group([red])],{mipmaps:true,background:"#0000ff"});
[
 valid([mirror,square(reader())]),
 name(content(s.normalize(shown([mirror]))^)[1]) == 'picture',
 valid([s.picture("mirror",4096,1,[]),post.chain([post.shader(COPY,{mirror:"mirror"})])]),
 contains(message([s.picture("mirror",64,64,[square(reader())])]),"cannot sample its own picture"),
 contains(message([s.picture("mirror",64,64,[s.group([square(reader())])]),square(reader())]),"cannot sample its own picture"),
 contains(message([s.picture("mirror",64,64,[s.group([s.picture("inner",8,8,[])])])]),"cannot sit inside"),
 contains(message([<environment id:"room",s.group([s.picture("mirror",8,8,[])])>]),"cannot sit inside"),
 contains(message([s.picture("mirror",64,64,[s.group([s.camera({id:"inner"})])])]),"groups and drawables only"),
 contains(message([s.picture("mirror",64,64,[s.light('point')])]),"invalid scene child"),
 contains(message([for (i in 0 to 8) s.picture("p"++string(i),8,8,[])]),"at most eight pictures"),
 contains(message([s.picture("mirror",0,64,[])]),"integer width and height"),
 contains(message([s.picture("mirror",64,64.5,[])]),"integer width and height"),
 contains(message([s.picture("mirror",4097,64,[])]),"integer width and height"),
 contains(message([s.picture("mir.ror",64,64,[])]),"without dots"),
 contains(message([s.picture("mirror",64,64,[],{mipmaps:1})]),"mipmaps flag or background"),
 contains(message([s.picture("mirror",64,64,[],{background:"nope"})]),"mipmaps flag or background"),
 contains(message([square(reader())]),"missing texture reference")
]
