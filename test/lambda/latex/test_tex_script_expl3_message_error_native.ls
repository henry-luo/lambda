// S1.8, D10.2.2v2: message output, help, group state and meanings match native TeX.
import compare: ._tex_script_recovery
import profile: lambda.doc.latex.tex_engine.profile
let native=input("test/lambda/latex/fixtures/tex_expl3_message_error_native.json","json")^;
let checked=compare.check_native_tex_modes(native.cases,[0,1,2,6,11,12])^;
let kernel=input(sys.lambda.home ++ "/package/doc/latex/tex_engine/kernel.tex","text")^;
let options={script_expl3:true}; let cache=profile.preload_expl3_kernel(kernel,options,100000,false)^;
let changes=["\\cs_set_protected:Npn\\iow_term:n#1{X}",
 "\\cs_set_protected:Npn\\__msg_interrupt_wrap:nnn#1#2#3{X}",
 "\\cs_set_protected:Npn\\str_set:Ne#1#2{X}","\\cs_set_eq:NN\\tex_errmessage:D\\relax",
 "\\tl_set:Nn\\l__iow_one_indent_tl{changed}"];
let guards=[for(change in changes) {
 let result=profile.expand_with_kernel("\\ExplSyntaxOn\\msg_new:nnn{demo}{oops}{Oops}" ++ change ++
     "\\msg_error:nn{demo}{oops}",kernel,options,100000,cache)^;
 {change:change,issue:result.issue,unsupported:result.unsupported}
}];
{native:checked,guard_cases:len(guards),guard_failures:[for(result in guards where
 result.issue!="tex-unsupported-primitive" or result.unsupported!="expl3 message interrupt state") result]}
