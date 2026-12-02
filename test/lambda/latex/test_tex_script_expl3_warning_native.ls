// S1.8, D10.2.2v2: compare warning classes and redirection with native TeX.
import compare: ._tex_script_recovery
let native=input("test/lambda/latex/fixtures/tex_expl3_warning_native.json","json")^;
let cases=slice(native.cases,0,15);
compare.check_native_tex_modes(cases,[0,1,2,3,4,6,10])^
