// S1.8, S2.5.8, D10.2.2v2: retain native generated-source trees.
import compare: ._tex_generated_mapping
let native=input("test/lambda/latex/fixtures/tex_expl3_generated_mapping_native.json","json")^;
compare.check(slice(native.cases,150,200))^
