// Large manual fields initialize on GPU. The ordinary simulation limits still apply.
import s: lambda.scene
fn accepts(width,height,options,attrs={}) bool^ {
    let v=<variable name:"field",shader:"void main(){fragment_color=vec4(0);}",*:attrs>
    let grid=s.simulation("grid",width,height,[v],{time:0},options)
    return s.validate(s.scene([s.camera({id:"eye"}),grid])) ^ {false}
}
[
    accepts(4096,2048,{manual:true,'field-grid':true,scratch:true},{format:"rg32f"}),
    accepts(512,512,{},{}),
    accepts(4096,2048,{manual:true},{}),
    accepts(4097,1,{manual:true,'field-grid':true},{}),
    accepts(128,128,{scratch:true},{}),
    accepts(16,16,{manual:true,'field-grid':true},{format:"rgba8"}),
    accepts(2,2,{manual:true,'field-grid':true},{initial:[0.0]})
]
