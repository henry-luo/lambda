import compare: ._tex_script_recovery
pub fn preload_modes() any^ => compare.preload_modes({script_expl3:true})

pub fn check(body,constructor,expl=true,preloads=null) any^ {
 let source=(if(expl) "\\ExplSyntaxOn" else "") ++ "\\begin{document}" ++ body ++
  (if(expl) "\\ExplSyntaxOff" else "") ++ "\\end{document}";
 let cached=if (preloads == null) null else preloads[if (constructor) 1 else 0];
 let result=compare.inspect_tree(source,{script_expl3:expl,constructor_argument_mode:constructor},cached)^;
 {body:body,constructor:constructor,issue:result.issue,unsupported:result.unsupported,
  text:result.text,diagnostics:result.diagnostics,messages:result.messages,ast:result.ast}
}
