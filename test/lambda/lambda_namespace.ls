// LR02-16: the reserved root addresses sysfuncs, built-in modules, and docs.
let sum = 99
import util: lambda.doc.math.util
import builtin_math: lambda.math
import rng: lambda.math.rng
import noise: lambda.math.noise
import field: lambda.math.field

"sys escape:"; lambda.sys.sum([1, 2, 3])
"math module:"; lambda.math.pi
"builtin alias:"; builtin_math.pi
"doc package:"; util.clamp(12, 0, 10)

// D9.3.4: built-in math and its script children can be imported together.
let data = noise.field(noise.make(rng.key(17)^, {})^, 3, 2);
[field.width(data), field.height(data), builtin_math.pi == lambda.math.pi, math.rng_keys is fn]
