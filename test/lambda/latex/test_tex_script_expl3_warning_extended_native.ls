// S1.8, D10.2.2v2: compare warning wrapping and continuation with native TeX.
import compare: ._tex_script_recovery
let native=input("test/lambda/latex/fixtures/tex_expl3_warning_native.json","json")^;
let cases=slice(native.cases,15,len(native.cases));
compare.check_native_tex_modes(cases,[7])^
