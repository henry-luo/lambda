// S1.8, D10.2.2v2: qualify warning trees and unsupported message states.
import compare: ._tex_script_recovery
import snapshot: ._tex_native_snapshot
let native=input("test/lambda/latex/fixtures/tex_expl3_warning_native.json","json")^;
let trees=[for(i,entry in native.cases where entry.latex!=null and entry.tree_guarded!=true) {
 let actual=parse(entry.source,{type:"latex"}) ^ {null};
 {index:i,match:actual!=null and snapshot.tree_matches(actual,entry,entry.source)^}
}];
let tree_guards=[for(entry in native.cases where entry.tree_guarded==true)
 (parse(entry.source,{type:"latex"}) ^ {null})==null];
let guarded=[
 {source:native.guarded.source,reason:"expl3 message wrapping"},
 {source:"\\ExplSyntaxOn\\msg_new:nnn{demo}{oops}{hello}\\cs_set:Npn\\iow_term:n#1{X}\\msg_warning:nn{demo}{oops}\\ExplSyntaxOff",reason:"expl3 message info state"},
 {source:"\\ExplSyntaxOn\\msg_new:nnn{demo}{oops}{hello}\\globaldefs=1 \\msg_warning:nn{demo}{oops}\\ExplSyntaxOff",reason:"expl3 message info state"},
 {source:"\\ExplSyntaxOn\\msg_new:nnn{demo}{oops}{café}\\msg_warning:nn{demo}{oops}\\ExplSyntaxOff",reason:"expl3 message wrapping"}
];
let cached=compare.preload_expl3()^;
let guards=[for(entry in guarded) {
 let result=compare.expand(entry.source,{script_expl3:true},cached)^;
 {reason:entry.reason,guarded:result.issue=="tex-unsupported-primitive" and result.unsupported==entry.reason and
  (parse(entry.source,{type:"tex"}) ^ {null})==null}
}];
{tree_cases:len(trees),tree_failures:[for(tree in trees where not tree.match) tree],
 tree_guards:all(tree_guards),guard_cases:len(guards),guard_failures:[for(guard in guards where not guard.guarded) guard]}
