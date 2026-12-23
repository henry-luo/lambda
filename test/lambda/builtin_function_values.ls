// D7.3.1: invocation uses the registry ABI even through a dynamic binding.
import math
let count = len;
let has_text = contains;
let root = math.sqrt;
[count([4, 5]), has_text("abc", "b"), root(9)]
