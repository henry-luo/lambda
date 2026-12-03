// S1.8, S4.6.2, D10.2.2v2: exceptional functions follow the retired engine.
import fp: lambda.doc.latex.tex_engine.fp
import reader: lambda.doc.latex.tex_engine.reader
import profile: lambda.doc.latex.tex_engine.profile
import reconstruct: lambda.doc.latex.tex_engine.reconstruct
let native=input("test/lambda/latex/fixtures/tex_expl3_fp_exceptional_native.json","json")^;
// Long native decimal spellings are stored as an exact run of zeros.
fn native_text(entry) string^ => if(entry.text != null) entry.text
    else entry.lead ++ reader.repeat_text("0",entry.zeroes)^ ++ entry.tail
let evaluated=[for(entry in native.cases) {
 let result=fp.evaluate(entry.expression)^;
 {expression:entry.expression,issue:result.issue,text:result.value == native_text(entry)^,
  diagnostics:result.diagnostic_count == len(entry.diagnostics)}
}];
let kernel=input(sys.lambda.home ++ "/package/doc/latex/tex_engine/kernel.tex","text")^;
let options={script_expl3:true,echo_definitions:false,adapters:[],resources:{local:{},bundled:{}}};
let preloads=[for(mode in [false,true])
 profile.preload_expl3_kernel(kernel,{*:options,constructor_argument_mode:mode},100000,false)^];
let selected=["sign((-2)^0.5)","sign(0^-1)","sin(0^-1)","tan((-2)^0.5)",
 "min((-2)^0.5,1)","max(1,0^-1)","1/0","0/0","(-2)^0.5/0",
 "round(1.234,(-2)^0.5)","round(2.5,0,0)","round(-2.5,0,0)",
 "floor(1.234,-10001)","ceil(-1.234,-10001)","round(1.2345,1.5)"];
let expanded=[for(entry in native.cases,mode in [false,true] where contains(selected,entry.expression)^) {
 let result=profile.expand_with_kernel(entry.source,kernel,{*:options,constructor_argument_mode:mode},
  100000,preloads[if(mode)1 else 0])^;
 {expression:entry.expression,mode:mode,issue:result.issue,
  text:reconstruct.reconstruct(result)^.text == native_text(entry)^,
  diagnostics:result.diagnostic_records == entry.diagnostics,messages:len(result.messages)==0}
}];
{evaluation_cases:len(evaluated),evaluation_failures:[for(r in evaluated where r.issue!=null or not r.text or not r.diagnostics) r],
 expansion_cases:len(expanded),expansion_failures:[for(r in expanded where r.issue!=null or not r.text or not r.diagnostics or not r.messages) r]}
