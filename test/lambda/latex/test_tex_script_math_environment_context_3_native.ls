// S1.8, D10.2.2v2: compare native environment math mode and spacing.
import compare: ._tex_generated_mapping
let native=input("test/lambda/latex/fixtures/tex_math_environment_context_native.json","json")^;
compare.check_context(slice(native.cases,60,90),native.kernel_messages)^
