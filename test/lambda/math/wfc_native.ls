// Preserve native math.wfc admission and result checks independently of the generator.
import rng: lambda.math.rng
import native_math: lambda.math

"native kernel";
[math.wfc is fn, lambda.math.wfc is fn, native_math.wfc is fn,
 math.fft is fn, lambda.sys.len is fn, math.__missing_procgen_kernel is fn];
fn shadowed() => (let math = {wfc: 7}, math.wfc);
shadowed();
// Checkerboard adjacency permits the opposite tile in every direction.
let checker = {weights:[2,2], masks:[for (d in 0 to 3) [[0,1],[1,0]]]};

"boxed flat result and boundary validation";
let k = rng.key(7);
let grid = math.wfc(k, checker.weights, checker.masks, [4, 4, true, 3])^;
len(grid) == 16 and (grid[0] == 0 or grid[0] == 1) and grid ==
    [for (y in 0 to 3) for (x in 0 to 3) (x + y + grid[0]) % 2];
[math.wfc(7, checker.weights, checker.masks, [4, 4, false, 3]) ^ { "key" },
 math.wfc(k, [], [], [4, 4, false, 3]) ^ { "empty" },
 math.wfc(k, [0, 1], checker.masks, [4, 4, false, 3]) ^ { "weight" },
 math.wfc(k, [1e308, 1e308], checker.masks, [4, 4, false, 3]) ^ { "sum" },
 math.wfc(k, checker.weights, [], [4, 4, false, 3]) ^ { "masks" },
 math.wfc(k, checker.weights, [[[1]]], [4, 4, false, 3]) ^ { "shape" },
 math.wfc(k, checker.weights, checker.masks, [10001, 1, false, 3]) ^ { "size" },
 math.wfc(k, checker.weights, checker.masks, [4, 4, 1, 3]) ^ { "periodic" },
 math.wfc(k, checker.weights, checker.masks, [4, 4, false, 0]) ^ { "retries" },
 math.wfc(k, checker.weights, checker.masks, [3, 3, true, 2]) ^ { "contradiction" }];
[math.wfc(null, checker.weights, checker.masks, [4, 4, false, 3]),
 math.wfc(k, null, checker.masks, [4, 4, false, 3])]
