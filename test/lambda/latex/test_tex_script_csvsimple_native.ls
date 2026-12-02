// S1.8, D10.2.2v2: compare complete CSV document trees with the retired engine.
import snapshot: ._tex_native_snapshot
import registry: lambda.doc.latex.packages.registry
let native=input("test/lambda/latex/fixtures/tex_csvsimple_native.json","json")^;
let options={type:"latex",base:"test/lambda/latex/fixtures",packages:registry.adapter_names(),
 raw:registry.RAW_ARGUMENT_COMMANDS,chaptered:registry.chaptered_classes()};
let checked=[for(entry in native.cases) {
 let actual=parse(entry.source,options)^;
 {source:entry.source,tree:snapshot.tree_matches(actual,entry,entry.source)^}
}];
{cases:len(checked),failures:[for(result in checked where not result.tree) result]}
