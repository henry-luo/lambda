// S1.8, D10.2.2v2: compare nested message indentation and width with native TeX.
import compare: ._tex_script_recovery
let native=input("test/lambda/latex/fixtures/tex_expl3_message_indent_native.json","json")^;
compare.check_native_tex_modes(native.cases,[0,1,4,7,8,9])^
