// S1.8, S4.6.2, D10.2.2v2: compare exceptional powers with the retired engine.
import fp: lambda.doc.latex.tex_engine.fp
import profile: lambda.doc.latex.tex_engine.profile
import reconstruct: lambda.doc.latex.tex_engine.reconstruct
let native=input("test/lambda/latex/fixtures/tex_expl3_power_domains_native.json","json")^;
let functions=input("test/lambda/latex/fixtures/tex_expl3_power_functions_native.json","json")^;
let cases=[*native.cases,*functions.cases];
fn same_text(text,entry) bool^ => if (text == null) false
    else if (entry.text != null) text == entry.text
    else len(text) == entry.length and decimal(text)^ == decimal(entry.expected)^
let evaluated=[for(entry in cases) {
 let result=fp.evaluate(entry.expression)^;
 {expression:entry.expression,issue:result.issue,
  text:same_text(result.value,entry)^,diagnostics:result.diagnostic_count == len(entry.diagnostics)}
}];
let kernel=input(sys.lambda.home ++ "/package/doc/latex/tex_engine/kernel.tex","text")^;
let options={script_expl3:true,echo_definitions:false,adapters:[],resources:{local:{},bundled:{}}};
let preloads=[for(mode in [false,true])
 profile.preload_expl3_kernel(kernel,{*:options,constructor_argument_mode:mode},100000,false)^];
let selected=["(-2)^0.5","0^-1","(-10)^-10001","0*(0^-1)",
 "abs((-2)^0.5)","sqrt(0^-1)","sqrt(-1)","sqrt(((-2)^0.5)^0-2)"];
let expanded=[for(entry in cases,mode in [false,true] where contains(selected,entry.expression)^) {
 let result=profile.expand_with_kernel(entry.source,kernel,{*:options,constructor_argument_mode:mode},
  100000,preloads[if(mode) 1 else 0])^;
 let built=reconstruct.reconstruct(result)^;
 {expression:entry.expression,mode:mode,issue:result.issue,
  text:same_text(built.text,entry)^,diagnostics:result.diagnostic_records == entry.diagnostics,
  messages:len(result.messages)==0}
}];
let public_selected=["(-2)^0.5","0^-1","abs((-2)^0.5)","sqrt(0^-1)","sqrt(-1)"];
let public=[for(entry in cases where contains(public_selected,entry.expression)^) {
 let result=parse(entry.source,{type:"tex"})^;
 {expression:entry.expression,text:same_text(result.text,entry)^,
  diagnostics:result.diagnostics==entry.diagnostics,messages:len(result.messages)==0}
}];
{evaluation_cases:len(evaluated),evaluation_failures:[for(r in evaluated where r.issue!=null or not r.text or not r.diagnostics) r],
 tex_cases:len(expanded),tex_failures:[for(r in expanded where r.issue!=null or not r.text or not r.diagnostics or not r.messages) r],
 public_cases:len(public),public_failures:[for(r in public where not r.text or not r.diagnostics or not r.messages) r]}
