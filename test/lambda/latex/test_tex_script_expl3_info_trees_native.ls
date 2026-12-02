// S1.8, D10.2.2v2: check informational trees and independent log-writer guards.
import compare: ._tex_script_recovery
import snapshot: ._tex_native_snapshot
let native=input("test/lambda/latex/fixtures/tex_expl3_info_native.json","json")^;
compare.check_native_tex_modes(native.overrides,[0,1,2])^
let trees=[for(i,entry in native.cases where entry.latex!=null) {
 let actual=parse(entry.source,{type:"latex"}) ^ {null};
 {index:i,match:actual!=null and snapshot.tree_matches(actual,entry,entry.source)^}
}];
let source="\\ExplSyntaxOn\\msg_new:nnn{demo}{info}{Hello}\\cs_set:Npn\\iow_log:n#1{X}\\msg_info:nn{demo}{info}TAIL\\ExplSyntaxOff";
let result=compare.expand(source,{script_expl3:true})^;
{tree_cases:len(trees),tree_failures:[for(tree in trees where not tree.match) tree],
 log_writer_guarded:result.issue=="tex-unsupported-primitive" and result.unsupported=="expl3 message info state" and
  (parse(source,{type:"tex"}) ^ {null})==null}
