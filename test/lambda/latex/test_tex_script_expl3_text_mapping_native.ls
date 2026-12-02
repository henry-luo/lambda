// S1.8, D10.2.2v2: qualify plain expl3 emissions against native document trees.
import snapshot: ._tex_native_snapshot
import facade: lambda.doc.latex.tex_engine.facade
let native=input("test/lambda/latex/fixtures/tex_expl3_text_mapping_native.json","json")^;
let checked=[for(entry in native.cases) {
 let actual=parse(entry.source,{type:"latex"})^;
 {source:entry.source,tree:snapshot.tree_matches(actual,entry,entry.source)^}
}];
let guarded=[
 "\\ExplSyntaxOn\\begin{document}\\tl_tail:n{aé}\\ExplSyntaxOff\\end{document}",
 "\\ExplSyntaxOn\\begin{document}\\begin{quote}\\tl_tail:n{abc}\\end{quote}\\ExplSyntaxOff\\end{document}",
 "\\ExplSyntaxOn\\begin{document}$\\tl_tail:n{abc}$\\ExplSyntaxOff\\end{document}",
 "\\ExplSyntaxOn\\begin{document}\\begin{itemize}\\item \\tl_tail:n{abc}\\end{itemize}\\ExplSyntaxOff\\end{document}"
];
let guards=[for(source in guarded) (let result=facade.latex(source,{script_expl3:true})^,
 {source:source,issue:result.issue,unsupported:result.unsupported})];
{cases:len(checked),failures:[for(r in checked where not r.tree) r],
 guard_cases:len(guards),guard_failures:[for(r in guards where r.issue!="latex-digest-unsupported" or
  r.unsupported!="expl3 token tail source mapping") r]}
