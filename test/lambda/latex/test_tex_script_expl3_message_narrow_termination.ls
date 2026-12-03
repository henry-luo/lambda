// S1.8, D10.2.2v2: narrow indentation must always make wrapping progress.
import facade: lambda.doc.latex.tex_engine.facade
let checked=[for(width in [26,27,28,29,30,31,32]) {
 let source="\\ExplSyntaxOn\\int_set:Nn\\l_iow_line_count_int{" ++ string(width) ++ "}" ++
  "\\msg_new:nnnn{demo}{oops}{before~\\iow_indent:n{nested~value}~after~gamma~delta}{help~text}" ++
  "\\msg_warning:nn{demo}{oops}TAIL\\ExplSyntaxOff";
 let result=facade.tex(source,{script_expl3:true})^;
 {width:width,ok:result.issue==null and result.root!=null and result.root.text=="TAIL" and len(result.root.messages)>0}
}];
{cases:len(checked),failures:[for(result in checked where not result.ok) result]}
