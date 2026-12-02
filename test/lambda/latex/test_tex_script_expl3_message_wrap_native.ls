// S1.8, D10.2.2v2: compare message wrapping and escape settings with native TeX.
import compare: ._tex_script_recovery
let native=input("test/lambda/latex/fixtures/tex_expl3_message_wrap_native.json","json")^;
compare.check_native_tex_modes(native.cases,[0,1,6,8,11,15])^
