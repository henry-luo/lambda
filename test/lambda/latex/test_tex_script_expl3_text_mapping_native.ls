// S1.8, D10.2.2v2: qualify plain expl3 emissions against native document trees.
import snapshot: ._tex_native_snapshot
let native=input("test/lambda/latex/fixtures/tex_expl3_text_mapping_native.json","json")^;
let checked=[for(entry in native.cases) {
 let actual=parse(entry.source,{type:"latex"})^;
 {source:entry.source,tree:snapshot.tree_matches(actual,entry,entry.source)^}
}];
{cases:len(checked),failures:[for(r in checked where not r.tree) r]}
