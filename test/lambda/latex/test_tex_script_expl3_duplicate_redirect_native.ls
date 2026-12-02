// S1.8, D10.2.2v2: redirected duplicate checks still perform the native assignment.
import compare: ._tex_script_recovery
let native=input("test/lambda/latex/fixtures/tex_expl3_duplicate_redirect_native.json","json")^;
compare.check_native_tex_modes(native.cases,0 to len(native.cases) - 1)^
