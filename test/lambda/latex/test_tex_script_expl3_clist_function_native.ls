// S1.8, D10.2.2v2: exercise expandable comma-list mapping against native TeX.
import profile: lambda.doc.latex.tex_engine.profile
import reconstruct: lambda.doc.latex.tex_engine.reconstruct
let native=input("test/lambda/latex/fixtures/tex_expl3_clist_function_native.json","json")^;
let kernel=input(sys.lambda.home ++ "/package/doc/latex/tex_engine/kernel.tex","text")^;
let options={script_expl3:true,echo_definitions:true,adapters:[],resources:{local:{},bundled:{}}};
let preloads=[for(mode in [false,true])
 profile.preload_expl3_kernel(kernel,{*:options,constructor_argument_mode:mode},100000,false)^];
let checked=[for(entry in native.cases,mode in [false,true]) {
 let result=profile.expand_with_kernel(entry.source,kernel,{*:options,constructor_argument_mode:mode},
  100000,preloads[if(mode) 1 else 0])^;
 {source:entry.source,mode:mode,issue:result.issue,text:reconstruct.reconstruct(result)^.text==entry.tex.text,
  messages:result.messages==entry.tex.messages,diagnostics:result.diagnostic_records==entry.tex.diagnostics}
}];
let public=[for(entry in native.cases) {
 let result=parse(entry.source,{type:"tex"})^;
 {source:entry.source,text:result.text==entry.tex.text,messages:result.messages==entry.tex.messages,
  diagnostics:result.diagnostics==entry.tex.diagnostics}
}];
{cases:len(checked),failures:[for(r in checked where r.issue!=null or not r.text or not r.messages or not r.diagnostics) r],
 public_cases:len(public),public_failures:[for(r in public where not r.text or not r.messages or not r.diagnostics) r]}
