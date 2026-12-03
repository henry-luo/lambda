// native AsciiMath ASTs, including shared TeX commands and recovery cases.
import ascii_test: ._asciimath_test_helpers
let cases = input("test/lambda/math/fixtures/asciimath_native_edges.json", "json")^;
[for (source in cases) ascii_test.snapshot(source)^]
