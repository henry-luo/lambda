// native byte-level captures cover ASCII controls, punctuation and scripts.
import ascii_test: ._asciimath_test_helpers
let cases = input("test/lambda/math/fixtures/asciimath_native_punctuation.json", "json")^;
[for (entry in cases, let actual = ascii_test.snapshot(entry.source)^ where actual != entry.expected)
    {source:format(entry.source,"json")^, expected:entry.expected, actual:actual}]
