// S1.8, D10.2.2v2: recover duplicate declarations and retain included-file locations.
import compare: ._tex_script_recovery
let native=input("test/lambda/latex/fixtures/tex_expl3_duplicate_error_native.json","json")^;
let checked=compare.check_native_tex_modes(native.cases,[0,3,5,7,10,12])^;
let foreign=input("test/lambda/latex/fixtures/tex_expl3_foreign_messages_native.json","json")^;
let included=[for(entry in foreign.cases) {
 let actual=parse(entry.source,{type:"tex",base:"test/lambda/latex/fixtures/local_packages"}) ^ {null};
 {source:entry.source,match:actual==entry.tex}
}];
{native:checked,foreign_cases:len(included),foreign_failures:[for(result in included where not result.match) result]}
