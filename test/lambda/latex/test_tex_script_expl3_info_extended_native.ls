// S1.8, D10.2.2v2: compare informational messages with native TeX.
import compare: ._tex_script_recovery
let native=input("test/lambda/latex/fixtures/tex_expl3_info_native.json","json")^.cases;
compare.check_native_tex_modes(slice(native,14,28),[0,3])^
