// S1.8, D10.2.2v2: nested and empty indentation markers retain native separators.
import compare: ._tex_script_recovery
let native=input("test/lambda/latex/fixtures/tex_expl3_message_indent_boundaries_native.json","json")^;
compare.check_native_tex_modes(native.cases,[0,3,4,7])^
