// S1.8, S2.5.8, D10.2.2v2: compare Unicode and irregular native diagnostics.
import compare: ._tex_script_recovery
let native=input("test/lambda/latex/fixtures/tex_expl3_message_unicode_wrapping_native.json","json")^;
compare.check_native_tex_modes(slice(native.cases,120,137),[0,16])^
