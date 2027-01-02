# Lambda System Functions Reference

This document provides comprehensive documentation for all built-in system functions in Lambda Script.

## Table of Contents

1. [Type Functions](#type-functions)
2. [Mathematical Functions](#mathematical-functions)
3. [Bitwise Functions](#bitwise-functions)
4. [String Functions](#string-functions)
5. [Collection Functions](#collection-functions)
6. [Date/Time Functions](#datetime-functions)
7. [Variadic Argument Functions](#variadic-argument-functions)
8. [Input/Output Functions](#inputoutput-functions)
9. [Concurrency Functions](#concurrency-functions)
10. [Error Handling](#error-handling)
11. [Quick Reference Table](#quick-reference-table)
12. [Return-Value Conventions](#return-value-conventions)
13. [Physics Functions](#physics-functions)

## Return-Value Conventions

System-function results follow the cardinality and domain of the operation:

- Zero-to-many results return `[]`, including a valid search with no matches
  and an empty collection slice.
- Zero-or-one results return `null` when the operation succeeds but has no
  value, such as an absent index or `reduce([])`.
- Non-admissive invalid input, invalid options, parsing failure, and I/O
  failure return or raise `error`; they are not represented by `null` or `[]`.
- `slice`, `take`, `drop`, `find`, `replace`, and `split` are total queries:
  invalid non-error inputs return `null` (S7.10.7), while valid empty results
  retain their usual `[]` or `""` shape. A valid replacement with no matches
  returns its source. See the
  [implementation and qualification](../vibe/impl/Lambda_Impl_Numerical_Query_Conventions.md).
- Admissive system-function cases use the result-domain absence when that is
  the documented meaning: `arr[-1]`, `argmin([])`, and `argmax([])` return
  `null`, while `varg(non_integer)` returns `null`.
- String-valued functions use `""` when the successful result has no string
  content. For example, `chr(null)` and an empty string slice return `""`.
  A `null` source still propagates as `null`.
- Array-producing numeric operations accept numeric `[...]` values and return
  numeric `[...]` values of the same element type, including a typed empty
  result. The result remains an array at the Lambda surface; `ArrayNum` is an
  internal storage representation.

`index_of`, `last_index_of`, and `ord` return `int | null`, not `-1`, when
there is no result. `null` is Lambda's uniform zero-or-one absence value and
supports the `value or default` idiom; a private foreign-language adapter may
still use `-1` before normalizing its result for Lambda.

---

## Type Functions

Functions for type conversion and inspection.

### Type Conversion

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `int(x)` | Convert to integer | `int("42")` | `42` |
| `i64(x)` | Convert to signed 64-bit integer (the explicit widening constructor) | `i64("9999999999")` | `9999999999` |
| `float(x)` | Convert to float | `float("3.14")` | `3.14` |
| `decimal(x)` | Convert to arbitrary precision decimal | `decimal("123.456")` | `123.456m` |
| `string(x)` | Convert to string | `string(42)` | `"42"` |
| `symbol(x)` | Convert to symbol | `symbol("text")` | `'text'` |
| `binary(x)` | Convert to immutable bytes | `binary("hello")` | `b'\x68656C6C6F'` |
| `binary_decode(bytes, schema)` | Read a binary layout lazily as a read-only element (S11.5.2) | `binary_decode(b'\x1234', Header)^` | Schema-backed element |
| `binary_decode_at(bytes, schema, offset)` | Decode a record at a checked byte offset in the supplied view (S11.5.5) | `binary_decode_at(data, Table, 88)^` | Schema-backed element |
| `binary_encode(value, schema)` | Write a buffer layout or eligible byte grammar (S11.5.6, S11.5.8) | `binary_encode(row, Row)^` | Binary or null for zero bytes |
| `binary_size(value, schema)` | Validate and measure a physical record (S11.5.6) | `binary_size(row, Row)^` | Byte count |
| `binary_bytes(view)` | Preserve original bytes including gaps (S11.5.6) | `binary_bytes(row)^` | Bounded binary or null |
| `binary_assemble(parts)` | Place records and bytes with alignment and fixed-width references (S11.5.7) | `binary_assemble([<bytes id:"x", value:b'\x01'>])^` | `b'\x01'` |

There is no `number(x)` conversion yet (the registry row is a stub): convert
with `int`, `float` or `decimal`. `symbol(name, url)` builds a namespaced
symbol (see [Lambda_Syntax.md](Lambda_Syntax.md#namespaces)).

The callable sized-integer conversions are `i8(x)`, `i16(x)`, `i32(x)`,
`i64(x)`, `u8(x)`, `u16(x)`, `u32(x)`, and `u64(x)` (S17.5.1); `f16(x)` and
`f32(x)` are the sized-float conversions.

`int(x)` truncates numeric fractions toward zero and saturates values outside
±(2^53−1) to `inf` or `-inf`; numeric `inf`/`nan` convert to the corresponding
`int` values. Strings and symbols accept signed decimal integer digits with
optional surrounding ASCII whitespace. Fractional or exponent text is an
error: `int("3.7")` and `int("1e3")` fail, while `int(3.7)` is `3` and
`int("9007199254740992")` is `inf`. Every successful result has type `int`
(S4.1.6).

### Return Type of Counts and Indices

System functions that yield a **count** or a **position** return Lambda `int`, the unsized
integer type — not `i64`:

| Function | Returns |
|----------|---------|
| `len(x)` | `int` |
| `count(x)` | `int` |
| `index_of(s, sub)` | `int \| null` (`null` when not found) |
| `last_index_of(s, sub)` | `int \| null` (`null` when not found) |
| `ord(ch)` | `int \| null` (`null` when no first character) |
| `ndim(x)` | `int` |

`int` covers the IEEE-754 float64 safe-integer band, ±(2^53 − 1) — 8 PiB expressed as a byte
count, which is beyond any collection that can exist in a single address space. Keeping these in
`int` means ordinary arithmetic on a length (`9 - len(s)`) stays in the unsized integer lane
instead of widening to another representation.

`i64(x)` is the one deliberate exception: it is the explicit widening constructor, so it
returns `i64` by definition. Use it when a value genuinely needs the wide lane.

> Planned change: `len()` will move to `integer` (arbitrary precision) in a future version, so
> lengths of virtual or computed sequences are representable without a fixed ceiling. Code that
> treats a length as `int` today stays correct — `int` is a subtype of `integer`.

### Type Inspection

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `type(x)` | Get type of value | `type(42)` | `'int'` |
| `name(x)` | Get name of element, function, or type | `name(<div>)` | `'div'` |
| `len(x)` | Get length of collection or string, as `int` | `len([1, 2, 3])` | `3` |
| `count(x)` | Size of the run `x` is: `0` for `null`, the length of a list, `1` for any other value | `count(page?<img>)` | `2` |

```lambda
// Type conversion examples
int("42")          // 42
float("3.14")      // 3.14
string(42)         // "42"
symbol("text")     // 'text'
binary("hello")    // b'\x68656C6C6F' (UTF-8 bytes)
string(b'\x00FF')  // "b'\x00FF'" (canonical, lossless text)

// Type inspection
type(42)           // 'int'
type("hello")      // 'string'
type([1, 2, 3])    // 'array'
name(<div>)        // 'div'
name(type(42))     // 'int'
len([1, 2, 3])     // 3
len("hello")       // 5
len(b'\x00FF00')   // 3 (byte count)
```

`binary(x)` preserves a binary input, encodes string and symbol inputs as UTF-8,
and encodes numeric inputs from their decimal text. An array of integers in
`[0,255]` becomes those exact bytes; invalid items raise a type error and an empty
array produces `null` (S2.2.2v2). A LambdaJS `Uint8Array`,
`Uint8ClampedArray`, Node `Buffer`, or `DataView` is copied into an immutable
binary. In the other direction, `new Uint8Array(binary_value)`,
`Uint8Array.from(binary_value)`, and `Buffer.from(binary_value)` copy the bytes;
mutating the JavaScript result cannot mutate the original Lambda value.

---

## Mathematical Functions

> **Import Styles:** The `math` module supports three import styles:
> - **No import** (default): `math.sqrt(x)`, `math.pi` — always available
> - **Global import** (`import math;`): `sqrt(x)`, `pi` — all functions available without prefix
> - **Aliased import** (`import m:math;`): `m.sqrt(x)`, `m.pi` — use custom prefix
>
> Standalone functions like `abs`, `round`, `floor`, `ceil`, `trunc`, `sign`, `min`, `max`, `sum`, `avg` are always available without any prefix or import, and so are the bare names `sqrt`, `exp`, `log`, `sin`, `cos` and `tan`. Every system function also has a fully qualified spelling — `lambda.sys.len(x)`, `lambda.math.sqrt(x)`, `lambda.io.copy(a, b)` — which reaches it even when a local binding shadows the short name (S17.2.1).

A `null` argument makes a numeric function's result `null`, as `null + 1` is:
`abs(null)`, `round(null)`, `math.sqrt(null)`, `math.pow(2, null)` and
`min(null, 3)` are all `null`, so `f(x) or default` rescues an absent input. A
non-numeric argument, such as a string, is still an `error`.

Numerical domain outcomes use `nan` or signed infinity where the result type
admits them; incompatible types or shapes and failed structured computations
remain errors (S4.2.5). For example, real `sqrt(-1)` is `nan`, while a singular
`math.solve` fails. Some NaN handling paths still need migration; the
[convention audit](../vibe/impl/Lambda_Impl_Numerical_Query_Conventions.md)
records the verified gaps.

### Rounding & Sign (global)

These functions work on both scalars and collections (element-wise).

| Function   | Description          | Scalar Example    | Result | Vector Example          | Result       |
| ---------- | -------------------- | ----------------- | ------ | ----------------------- | ------------ |
| `abs(x)`   | Absolute value       | `abs(-5)`         | `5`    | `abs([-1, 2, -3])`      | `[1, 2, 3]`  |
| `round(x)` | Round to nearest     | `round(3.7)`      | `4`    | `round([1.4, 1.6])`     | `[1, 2]`     |
| `floor(x)` | Round down           | `floor(3.7)`      | `3`    | `floor([1.7, 2.3])`     | `[1, 2]`     |
| `ceil(x)`  | Round up             | `ceil(3.2)`       | `4`    | `ceil([1.2, 2.8])`      | `[2, 3]`     |
| `trunc(x)` | Truncate toward zero | `trunc(3.7)`      | `3`    | `trunc([-3.7, 3.7])`    | `[-3, 3]`    |
| `sign(x)`  | Sign (-1, 0, 1)      | `sign(-5)`        | `-1`   | `sign([-5, 0, 3])`      | `[-1, 0, 1]` |

### Aggregation (global)

| Function      | Description           | Example             | Result |
| ------------- | --------------------- | ------------------- | ------ |
| `min(a, b)`   | Minimum of two values | `min(3, 5)`         | `3`    |
| `min(vec)`    | Minimum in collection | `min([3, 1, 2])`    | `1`    |
| `max(a, b)`   | Maximum of two values | `max(3, 5)`         | `5`    |
| `max(vec)`    | Maximum in collection | `max([3, 1, 2])`    | `3`    |
| `argmin(vec)` | Index of minimum      | `argmin([5, 2, 8, 1])` | `3` |
| `argmax(vec)` | Index of maximum      | `argmax([5, 2, 8, 1])` | `2` |
| `sum(vec)`    | Sum of elements       | `sum([1, 2, 3])`    | `6`    |
| `sum(matrix, axis)` | Sum along an axis of a nested array | `sum([[1, 2], [3, 4]], 0)` | `[4, 6]` |
| `avg(vec)`    | Arithmetic mean       | `avg([1, 2, 3])`    | `2.0`  |
| `avg(vec, true)` | Mean skipping `null` items | `avg([1, null, 3], true)` | `2` |

Over sized integers, reductions widen instead of wrapping: `sum`, `math.prod`, `math.cumsum` and `math.cumprod` accumulate `i8`…`u32` elements in `int` (an `i64`/`u64` lane stays in its lane), and `avg` and `math.mean` accumulate in `float`. So `sum([200u8, 100u8])` is `300` and `avg([200u8, 100u8])` is `150.0`, while element-wise `[200u8] + [100u8]` wraps to `[44u8]`; `min` and `max` keep the element type. `math.dot` and `matmul` follow NumPy and compute in the operands' common lane, so `math.dot([200u8, 1u8], [2u8, 1u8])` wraps to `145u8` (**S10.2.4**).

```lambda
abs(-5)                 // 5
round(3.7)              // 4
floor(3.7)              // 3
ceil(3.2)               // 4
trunc(-3.7)             // -3
sign(-5)                // -1

min(3, 5)               // 3
min([3, 1, 2])          // 1
max(3, 5)               // 5
max([3, 1, 2])          // 3
argmin([5, 2, 8, 1])    // 3 (index of 1)
argmax([5, 2, 8, 1])    // 2 (index of 8)
argmin([])              // null (no minimum)
argmax([])              // null (no maximum)

sum([1, 2, 3, 4])       // 10
avg([1, 2, 3, 4])       // 2.5
```

### math Module

#### Constants

| Constant | Description | Value |
|----------|-------------|-------|
| `math.pi` | Pi (π) | `3.1415926536` |
| `math.e` | Euler's number (e) | `2.7182818285` |
| `math.max_int` | Largest compact `int` with exact float64 round-trip | `9007199254740991` |

Compact `int` is bounded to ±(2^53 - 1). Use `n` (integer) or `m` (decimal)
literals for exact arithmetic beyond this compact boundary. After
`import math;` the bare names `pi` and `e` are available; `max_int` still
needs its `math.` prefix.

#### Special Float Checks

Lambda does not provide `isnan()` or `isinf()` built-ins. Use `is` with the
special float values instead:

```lambda
let x = 1.0 / 0.0;
x is inf         // positive infinity only
x == -inf        // negative infinity: a signed infinity is one value (S4.2.3)
x is nan         // NaN check — `nan == nan` is false, so `==` cannot test it
```

#### Trigonometric

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `math.sin(x)` | Sine | `math.sin([0, 1.57...])` | `[0, 1]` |
| `math.cos(x)` | Cosine | `math.cos([0, 1.57...])` | `[1, 0]` |
| `math.tan(x)` | Tangent | `math.tan([0, 0.785...])` | `[0, 1]` |

#### Inverse Trigonometric

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `math.asin(x)` | Inverse sine (arcsin) | `math.asin(1)` | `1.5707963268` |
| `math.acos(x)` | Inverse cosine (arccos) | `math.acos(1)` | `0` |
| `math.atan(x)` | Inverse tangent (arctan) | `math.atan(1)` | `0.7853981634` |
| `math.atan2(y, x)` | Two-argument arctan | `math.atan2(1, 1)` | `0.7853981634` |

#### Hyperbolic

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `math.sinh(x)` | Hyperbolic sine | `math.sinh(1)` | `1.1752011936` |
| `math.cosh(x)` | Hyperbolic cosine | `math.cosh(0)` | `1` |
| `math.tanh(x)` | Hyperbolic tangent | `math.tanh(1)` | `0.761594156` |

#### Inverse Hyperbolic

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `math.asinh(x)` | Inverse hyperbolic sine | `math.asinh(1)` | `0.881373587` |
| `math.acosh(x)` | Inverse hyperbolic cosine | `math.acosh(2)` | `1.3169578969` |
| `math.atanh(x)` | Inverse hyperbolic tangent | `math.atanh(0.5)` | `0.5493061443` |

#### Exponential / Logarithmic

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `math.exp(x)` | Exponential (e^x) | `math.exp([0, 1, 2])` | `[1, e, e²]` |
| `math.exp2(x)` | Base-2 exponential (2^x) | `math.exp2(3)` | `8` |
| `math.expm1(x)` | exp(x) - 1 (precise for small x) | `math.expm1(0)` | `0` |
| `math.log(x)` | Natural logarithm | `math.log([1, 2.718...])` | `[0, 1]` |
| `math.log2(x)` | Base-2 logarithm | `math.log2(8)` | `3` |
| `math.log10(x)` | Base-10 logarithm | `math.log10([1, 10, 100])` | `[0, 1, 2]` |
| `math.log1p(x)` | log(1 + x) (precise for small x) | `math.log1p(0)` | `0` |

#### Power / Root

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `math.pow(b, e)` | Power (b^e) | `math.pow(2, 10)` | `1024` |
| `math.sqrt(x)` | Square root | `math.sqrt([1, 4, 9])` | `[1, 2, 3]` |
| `math.cbrt(x)` | Cube root | `math.cbrt(27)` | `3` |
| `math.hypot(x, y)` | Hypotenuse √(x²+y²) | `math.hypot(3, 4)` | `5` |

#### Error Functions

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `math.erf(x)` | Gaussian error function | `math.erf(1)` | `0.8427007929497149` |
| `math.erfc(x)` | Complementary error function, evaluated directly for accurate tails | `math.erfc(8)` | `1.1224297172982928e-29` |

Both accept real scalars or numeric sequences and follow the existing
element-wise math conventions, including typed empty float arrays and `null`
propagation (S7.10.5v3). Complex arguments are unsupported.

#### Fourier Transforms

| Function | Input | Result |
|----------|-------|--------|
| `math.fft(x)` | One-dimensional real or complex sequence of length `n` | Complex array of length `n` |
| `math.ifft(x)` | One-dimensional real or complex spectrum of length `n` | Complex array of length `n` |
| `math.rfft(x)` | One-dimensional real sequence of length `n` | Nonnegative-frequency complex bins, length `floor(n/2)+1` for `n > 0` |
| `math.irfft(x, n)` | Nonnegative-frequency bins and original sample count | Real float array of length `n` |

The forward convention is `X[k] = sum(x[j] * exp(-2*pi*i*j*k/n))`;
the inverse uses the positive sign and divides by `n`. Bins start with DC,
then positive frequencies; the full complex transform ends with negative
frequencies. No window, padding, frequency shift, or sample-rate scaling is
applied. All lengths, including primes, are supported. Real scalar inputs
are converted to binary64; complex values retain their binary64 components.

`irfft` requires `n` explicitly because the half spectrum does not distinguish
odd from even original lengths. It must contain exactly `floor(n/2)+1` bins
for positive `n`; DC and the even-length Nyquist bin must be real. `rfft`
sets those imaginary components to zero. An empty transform returns `[]`;
`irfft([], 0)` returns an empty float array. Singletons remain arrays
(S7.10.1v3).

These functions accept arrays, one-dimensional views, and numeric ranges.
Non-finite samples, null lanes, nested arrays, incompatible spectrum lengths,
or a negative/non-integral `n` produce `error` (S7.10.2). A whole `null`
argument propagates `null`; an error operand takes precedence. Floating-point
overflow during the transform follows IEEE arithmetic.

```lambda
let signal = [1, 2, 3, 4, 5];
let spectrum = math.rfft(signal);
math.irfft(spectrum, len(signal))  // approximately [1, 2, 3, 4, 5]
```

#### Linear Systems and Least Squares

| Function | Contract |
|----------|----------|
| `math.solve(a, b)` | Solve `a*x = b`, with square real matrix `a` |
| `math.lstsq(a, b)` | Minimize `norm(a*x-b)` for a real matrix with rows ≥ columns and full column rank |

`a` has shape `[m,n]`. `b` may be a vector `[m]` or a matrix `[m,k]`;
the result is respectively a float vector `[n]` or float matrix `[n,k]`.
Nested rectangular arrays and strided numeric views are supported; inputs
are preserved. Values are converted to finite binary64 before solving.
`solve` uses LU with partial row pivoting. `lstsq` uses Householder QR with
column pivoting; it rejects a remaining column norm at or below
`epsilon * m * largest_initial_column_norm`, where `epsilon` is binary64
machine epsilon. It returns the solution only, without residual/rank metadata.

Incompatible shapes, ragged/non-real/non-finite inputs, singular systems,
numerically rank-deficient least-squares problems, and non-finite solutions
return `error`. Underdetermined and rank-deficient minimum-norm solutions
are not supported in this version. As with other floating-point solvers,
ill-conditioned matrices can produce inaccurate results; inspect residuals
when accuracy matters. A whole `null` argument propagates `null`.
`solve([], [])` and `lstsq([], [])` represent an empty system and return an
empty float vector. Arrays never collapse to scalars (S7.10.1v3, S7.10.2).

```lambda
math.solve([[0, 2], [1, 3]], [4, 7])  // [1, 2]
math.lstsq([[1, 0], [1, 1], [1, 2], [1, 3]], [1, 2, 2, 4])
// approximately [0.9, 0.9]: intercept and slope
```

#### Exact Geometric Predicate Signs

| Function | Positive result means |
|----------|-----------------------|
| `math.orient2d(a, b, c)` | Points `a,b,c` are counterclockwise |
| `math.orient3d(a, b, c, d)` | `det(a-d, b-d, c-d) > 0` |
| `math.incircle(a, b, c, d)` | `d` lies inside the circle through counterclockwise `a,b,c` |

The result is `-1`, `0`, or `1`, representing the exact determinant sign,
not its magnitude. Zero means the determinant is exactly zero. Reversing
the orientation of `a,b,c` reverses `incircle`'s sign; the inside/outside
interpretation requires a non-collinear defining triangle.

Points must contain exactly two or three finite real coordinates as required
by the function. Coordinates are first converted to binary64, then the
determinant is evaluated exactly for those converted values. Decimal and
wide-integer precision lost during conversion is not recovered. Exact integer
arithmetic prevents cancellation, overflow, or underflow in the determinant
from changing its sign. Malformed points produce `error`; whole-point `null`
propagates `null` (S7.10.2, S7.10.5v3).

#### Seeded and Geometry Batches

These pure batches retain float64 geometry and the keyed reference algorithms
(**S1.6**, **S4.1.5**, **S12.1.1v3**). They use the boxed `Item` ABI and owned
numeric results (**D7.6.1–D7.6.2**); input arrays are preserved. Whole nulls
propagate null, and error operands propagate before validation.

| Function | Inputs and result |
|----------|-------------------|
| `math.rng_keys(key, paths)` | A `u64` seed and paths of string/int/i64/u64 parts; returns `u64[]`. Strings use FNV-1a over Unicode code points, then positional SplitMix64 folds. At most 1,000,000 paths and total parts; rectangular packed paths are accepted. Empty paths return the seed; no paths gives typed empty u64. |
| `math.rng_uniform(keys, counters)` | Flat u64 keys and int counters; returns flat row-major float64 draws `rng.unit(rng.at(key,counter))`, at most 1,000,000 draws. Either empty input gives typed empty float64. |
| `math.transform_buffer(matrix, positions, normals)` | A 16-lane affine/invertible matrix and matching flat xyz buffers, at most 1,000,000 vertices. Returns `[positions, normals]`, both float64; normals use the inverse transpose and are normalized. Empty buffers return two typed empty float64 buffers. |
| `math.polygon_distances(points, outline)` | N × 2 points and a nonempty M × 2 closed outline; returns float64 distance to the nearest edge. N ≤ 1,000,000, M ≤ 4,096, N × M ≤ 100,000,000. Repeated vertices are allowed; empty points give typed empty float64. |

Geometry operands must be finite; coordinates, matrix and normal lanes stay
within ±3.4028234e38. `transform_buffer` requires the exact affine last row
`[0,0,0,1]` and determinant magnitude at least 1e-10. Invalid shapes, types,
singular matrices and exceeded bounds return errors. Higher-level callers retain
their own topology, material and budget admission. Prefer `lambda.math.rng`,
Homer Procart’s scene generator and `lambda.chart.geometry`; their scalar references remain
available for comparison and unsupported batch domains (**PG7**).

#### Wave Function Collapse Batch Solver

`math.wfc(key, weights, masks, [width, height, periodic, retries])` runs the
exact counting kernel used by Homer Procart’s WFC generator. The generator handles
model construction and named options. This primitive accepts numeric buffers.
It is pure (S12.1.1v3) and returns an owned flat `int[]` in row-major order
through the boxed system-function ABI (D7.6.1–D7.6.2).

`key` is `u64`. There must be 1–1,000 positive finite `int`/`float` weights,
with a sum at most 2^53. `masks` has shape `[4, patterns, patterns]`, with
integer entries 0 or 1: `masks[d][p][q]` allows pattern `q` next to `p` in
direction right, down, left or up. Nested arrays and packed N-D arrays are
accepted. Dimensions and retries are positive ints, with at most 10,000
cells; `periodic` is bool. Malformed inputs and contradictions after all
retries return `error`. A whole `null` operand propagates `null`, and error
operands take precedence (S7.1.1v3). Inputs are preserved.

The solver uses smallest-domain observation with row-major ties, keyed draws
and sequential weighted prefixes. It reproduces `wfc.run_reference` exactly
for its supported weight domain (PG2, PG7.3). The package keeps other numeric
weight domains on its Lambda reference implementation.

#### Delaunay Batch Kernel

`math.delaunay(points, ids, seed)` is the numeric insertion kernel behind
Homer Procart’s geometry library. Prefer its `geom.delaunay` for the public mesh, duplicate
removal and hull handling. `points` is a finite numeric N × 2 matrix (N ≤
20,000). `ids` lists distinct point indices in insertion order, with duplicate
coordinates already removed; `seed` contains three indices from `ids` in
counterclockwise order. It returns an owned flat `int[]` of triangle triples,
including ghost faces `[u,v,-1]`, in the Lambda reference's creation order.
The package constructs public triangles, halfedges and hull from that result.
Three empty arrays return a typed empty int array; other inputs need a
noncollinear seed. Invalid indices, malformed inputs and kernel failures
return `error`.

Orientation and incircle share the existing exact-predicate filter and
arbitrary-precision fallback, so degeneracy never depends on a floating-point
epsilon. The local-cavity search preserves exact reference choices and
ordering (PG2, PG7.3).

#### Hydraulic Erosion Batch Kernel

`math.hydraulic(key, values, control, settings)` runs the snapshot-batched
kernel behind Homer Procart’s terrain generator. `key` is `u64`; `values` is a finite
flat numeric vector of width × height entries. `control` is the int vector
`[width, height, droplets, batch, steps]`: dimensions at least 2, at most
250,000 cells, 0–1,000,000 droplets, batch 1–1,000,000 and steps 0–1,000.
`settings` is the finite vector `[inertia, capacity, min_capacity, erode,
deposit, evaporate, gravity]`. Rates are in [0,1]; capacities and gravity are
nonnegative. The result is an owned flat float array. Invalid arguments,
allocation failure or nonfinite arithmetic return `error`.

Every droplet in a batch reads one snapshot. Changes accumulate in reference
order, then each cell is clamped to the previous snapshot's local range.
Zero droplets or steps preserve the field. Both new batch functions preserve
inputs, are pure (S12.1.1v3), use the boxed ABI (D7.6.1–D7.6.2) and retain
sources through precise roots (D6.3.3). Whole-null operands propagate null;
error operands take precedence (S7.1.1v3).

#### Statistical

| Function                | Description         | Example                         | Result      |
| ----------------------- | ------------------- | ------------------------------- | ----------- |
| `math.mean(vec)`        | Alias for avg       | `math.mean([1, 2, 3])`          | `2.0`       |
| `math.median(vec)`      | Median value        | `math.median([1, 3, 2])`        | `2`         |
| `math.variance(vec)`    | Population variance | `math.variance([1, 2, 3])`      | `0.666...`  |
| `math.deviation(vec)`   | Standard deviation  | `math.deviation([1, 2, 3])`     | `0.816...`  |
| `math.quantile(vec, p)` | p-th quantile       | `math.quantile([1,2,3,4], 0.5)` | `2.5`       |
| `math.prod(vec)`        | Product of elements | `math.prod([2, 3, 4])`          | `24`        |
| `math.cumsum(vec)`      | Cumulative sum      | `math.cumsum([1, 2, 3])`        | `[1, 3, 6]` |
| `math.cumprod(vec)`     | Cumulative product  | `math.cumprod([1, 2, 3])`       | `[1, 2, 6]` |
| `math.dot(a, b)`        | Dot product         | `math.dot([1,2,3], [4,5,6])`    | `32`        |
| `math.norm(vec)`        | Euclidean norm      | `math.norm([3, 4])`             | `5`         |

#### Random

Pure functional pseudo-random number generator using the SplitMix64 algorithm. Takes an integer seed and returns a list `[value, new_seed]` where `value` is a float in [0.0, 1.0).

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `math.random(seed)` | Generate random float and new seed | `let x, s = math.random(42)` | `[0.7415..., -7046...]` |

```lambda
// math module examples
math.pi                         // 3.1415926536
math.e                          // 2.7182818285
math.sin([0, 3.14159/2])        // [0, 1]
math.cos([0, 3.14159/2])        // [1, 0]
math.asin(1)                    // 1.5707963268 (π/2)
math.atan2(1, 1)                // 0.7853981634 (π/4)
math.sinh(1)                    // 1.1752011936
math.exp2(3)                    // 8
math.log2(8)                    // 3
math.pow(2, 10)                 // 1024
math.cbrt(27)                   // 3
math.hypot(3, 4)                // 5

// statistical
math.mean([1, 2, 3, 4])         // 2.5
math.median([1, 3, 2, 4, 5])    // 3
math.variance([1, 2, 3])        // 0.666...
math.deviation([1, 2, 3])       // 0.816...
math.quantile([1, 2, 3, 4], 0.5) // 2.5
math.prod([2, 3, 4])            // 24
math.cumsum([1, 2, 3, 4])       // [1, 3, 6, 10]
math.cumprod([1, 2, 3, 4])      // [1, 2, 6, 24]
math.dot([1, 2, 3], [4, 5, 6])  // 32
math.norm([3, 4])               // 5

// random
let x, seed1 = math.random(42)
x                                // 0.7415648788 (float in [0.0, 1.0))
let x2, seed2 = math.random(seed1)
let dice = floor(x * 6) + 1     // random 1-6
```

---

## Physics Functions

These pure functions evaluate `scene3d` physics descriptions under
**S12.1.1v2**, returning boxed data or an error (**D7.6.1**).

| Function | Result |
|----------|--------|
| `physics_validate(scene)` | `true` when the scene and mass properties are valid |
| `physics_simulate(scene, options)` | `{engine, timestep, ticks, frames, events}` |
| `physics_query(scene, requests)` | Initial-scene ray, point or AABB query results |

The initial native engine supports 3D sphere/box bodies. See [Physics](Lambda_Physics.md)
for scene tags, bounded simulation options, command records, queries and the
`lambda.physics` wrappers. Live scene controls are procedures supplied by
`lambda.physics.scene` through the Radiant host boundary (**D9.5.6**).

---

## Bitwise Functions

Bitwise functions **preserve their operand's integer type**: `i8 -> i8`,
`int -> int`, `i64 -> i64`. `band`, `bor`, and `bxor` use the sized-integer
promotion rules; `bnot` and shifts operate in the left operand's width. The
implementation may compute in `int64`/`uint64` internally, but the result is
boxed in the operand's own lane rather than widened to `int64`.

Because no single static type describes them, all seven are declared `any`; the
concrete type is resolved per operand. A shift whose result leaves the operand's
lane follows that lane's overflow rule — for `int` that is saturation to `inf`
(S4.1.3), so `shl(1, 54)` is `inf`, not an error. A negative
shift count is an error; a count of 64 or more yields `0`.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `band(a, b)` | Bitwise AND | `band(12u8, 10u8)` | `8u8` |
| `bor(a, b)` | Bitwise OR | `bor(12u8, 3u8)` | `15u8` |
| `bxor(a, b)` | Bitwise XOR | `bxor(12u8, 10u8)` | `6u8` |
| `bnot(a)` | Invert within operand width | `bnot(0u8)` | `255u8` |
| `shl(a, n)` | Left shift and truncate to width | `shl(1i8, 7)` | `-128i8` |
| `shr(a, n)` | Signed arithmetic or unsigned logical right shift | `shr(-1i32, 1)` | `-1i32` |
| `ushr(a, n)` | Logical right shift; signed result becomes its unsigned counterpart | `ushr(-1i32, 1)` | `2147483647u32` |

`ushr` is the Lambda builtin equivalent of JavaScript's `>>>`, without adding
a new grammar token. For signed `i8`/`i16`/`i32`/`i64`, it reinterprets the
operand bits in the matching unsigned width and returns that unsigned type. It
leaves unsigned operands unsigned; for a plain `int`, it uses a `u32` result.
A negative count is an error, and a count at least the operand width returns
zero.

```lambda
ushr(-1i8, 1)                    // 127u8
ushr(-1i64, 1)                   // 9223372036854775807u64
ushr(8, 1)                       // 4u32
ushr(18446744073709551615u64, 64) // 0u64
```

---

## String Functions

Functions for string manipulation. `replace`, `split`, and `find` accept either a plain string or a **string pattern** as the match argument.

### String Pattern Recap

String patterns are defined in the type system (see [Lambda_String_Pattern.md](Lambda_String_Pattern.md)) and can be used as arguments to string functions, either named or written inline:

```lambda
type digits = \("\d"+)              // one or more digits
type ws = \("\s"+)                  // one or more whitespace chars
type word = \("\w"+)                // word characters

find("a1b22", digits)            // named
find("a1b22", \("\d"+))             // inline — same result
```

These functions operate on strings, so an incompatible **symbol-domain
pattern** (for example `\('\a'+)`) returns `null` under S7.10.7:

```lambda
find("abc", \('\a'+))         // null: incompatible pattern domain
```

String-valued system functions use `""` for a successful result with no
string content. This keeps the result a string instead of changing its type to
`null`; it applies to `chr` and to the string overload of `slice`. A `null`
source remains `null` when the function propagates an absent input, while an
empty result from an actual string is `""`. Collection overloads retain their
own convention and return `[]` for an empty collection result.

### slice(str, start, end?)

Extract a UTF-8 character slice from a string. `slice(str, start, end)` uses a
zero-based start index inclusive and end index exclusive (`[start, end)`);
`slice(str, start)` slices from `start` to the end. Out-of-range offsets are
clamped in both directions: a negative offset carries no meaning and clamps to
`0` rather than counting from the end, exactly as an over-length offset clamps
to the length. Use `str[last - 2 to last]` or an explicit `len(str) - n` to
reach from the end. A `null` offset makes the whole selection absent and
returns `null`. For a string input, an empty source or a clamped empty range
returns `""`.

Range subscript syntax is also supported: `str[a to b]` returns characters
`a` through `b`, inclusive. In other words, `str[a to b]` is equivalent to
`slice(str, a, b + 1)`.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `slice(str, i, j)` | Characters `[i, j)` | `slice("hello", 1, 4)` | `"ell"` |
| `slice(str, i)` | Characters `[i, end)` | `slice("hello", 2)` | `"llo"` |
| `str[i to j]` | Characters `i` through `j`, inclusive | `"hello"[1 to 3]` | `"ell"` |

```lambda
slice("hello", 0, 2)      // "he"
slice("hello", 2)         // "llo"
slice("café", 2, 4)       // "fé"  — UTF-8 character indices
slice("hello", 2, 2)      // ""   — empty string result
slice("hello", -2, 3)     // "hel" — negative clamps to 0; it does not wrap
slice(null, 0, 1)          // null — absent source propagates
slice("hello", null, 3)   // null — absent offset propagates
slice("hello", index_of("hello", "z"), 3)  // null — a missed search stays absent
"hello"[0 to 4]           // "hello"
"hello"[1 to 3]           // "ell"
```

### replace(str, pattern_or_string, replacement)

Replace all occurrences of a pattern or substring in a string. Returns a new string.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `replace(str, pattern, repl)` | Replace all pattern matches | `replace("a1b2", \("\d"), "X")` | `"aXbX"` |
| `replace(str, string, repl)` | Replace all substring matches | `replace("abc", "b", "X")` | `"aXc"` |

```lambda
type digit = \("\d")
type digits = \("\d"+)
type ws = \("\s"+)

replace("a1b2c3", digit, "X")         // "aXbXcX"
replace("a1b22c333", digits, "N")     // "aNbNcN"
replace("hello   world", ws, " ")     // "hello world"
replace("no-digits", digit, "X")      // "no-digits" (no match → unchanged)
replace("a1b2", digit, "")            // "ab" (delete matches)
replace("abc", "b", "")               // "ac" (plain string delete)
```

Matches are found the way ECMAScript `replaceAll` finds them (S17.6.1). A
pattern that can match the empty string replaces its empty matches too, and
the replacement is inserted as literal text: `$&` and `\0` are not
substitutions, since patterns have no captures.

```lambda
replace("aab", \("a"*), "-")          // "--b-": "aa", then the empty matches before and after "b"
replace("", \("\d"*), "-")               // "-": an empty string holds one empty match
replace("a1b", \("\d"), "[$&]")          // "a[$&]b": the replacement is literal
```

### split(str, pattern_or_string, keep_delimiters?)

Split a string by pattern or substring. Returns an array of substrings.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `split(str, pattern)` | Split by pattern | `split("a1b2", \("\d"))` | `["a", "b", ""]` |
| `split(str, string)` | Split by substring | `split("a,b,c", ",")` | `["a", "b", "c"]` |
| `split(str, sep, true)` | Split, keep delimiters | `split("a1b2", \("\d"), true)` | `["a","1","b","2",""]` |

```lambda
type digit = \("\d")
type digits = \("\d"+)
type ws = \("\s"+)

split("a1b2c3", digit)                // ["a", "b", "c", ""]
split("hello   world", ws)            // ["hello", "world"]
split("a1b22c333", digits)            // ["a", "b", "c", ""]
split("no-match", digit)              // ["no-match"]
split("a1b2c3", digit, true)          // ["a", "1", "b", "2", "c", "3", ""]  — keep delimiters
split("a,b,c", ",", true)             // ["a", ",", "b", ",", "c"]           — works with strings too
```

**Edge cases (S17.1.1).** `split` follows ECMAScript's `String.prototype.split`,
so string and pattern delimiters behave identically at the edges:

| Call | Result | |
|---|---|---|
| `split(",a,b", ",")` | `["", "a", "b"]` | leading delimiter → empty first segment |
| `split("a1b1", digit)` | `["a", "b", ""]` | trailing delimiter → empty last segment |
| `split("abc", ",")` | `["abc"]` | no match → whole subject, one element |
| `split("", ",")` | `[""]` | empty subject, delimiter does not match empty |
| `split("", \("\d"*))` | `[]` | empty subject, delimiter matches empty |
| `split("ab", "")` | `["a", "b"]` | empty delimiter → characters |
| `split("ab", \("\d"*))` | `["a", "b"]` | zero-width match → no leading/trailing empty |

The last row is where ECMAScript and Python differ: a match ending on the
current segment's start contributes no segment, so a zero-width delimiter
yields neither a leading nor a trailing empty. Python's `re.split` would give
`['', 'a', 'b', '']`. Zero-width advances step whole codepoints, so
`split("日本", \("\d"*))` is `["日", "本"]`.

`split(str, null)` splits on runs of whitespace with outer whitespace stripped
(a Python-shaped form with no ECMAScript analogue).

### join(strs, separator)

Join a list of strings with a separator. Returns a string.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `join(strs, sep)` | Join with separator | `join(["a", "b", "c"], ", ")` | `"a, b, c"` |
| `join(strs, "")` | Concatenate | `join(["hello", "world"], "")` | `"helloworld"` |

```lambda
join(["a", "b", "c"], ", ")           // "a, b, c"
join(["hello"], ", ")                 // "hello"
join(["x", "y"], "-")                // "x-y"
```

### find(str, pattern_or_string)

Find all occurrences of a pattern or substring. Returns an array of match maps `{value, index}`.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `find(str, pattern)` | Find all pattern matches | `find("a1b22", \("\d"+))` | `[{value:"1",index:1}, ...]` |
| `find(str, string)` | Find all substring matches | `find("abab", "ab")` | `[{value:"ab",index:0}, ...]` |

Each match is a map with:
- `value` — the matched substring
- `index` — the zero-based Unicode code-point position in the source string
  (S17.4.1), suitable for string indexing and `slice`.

For example, `find("éabc", "abc")[0].index` is `1`, so
`slice("éabc", 1, 4)` returns `"abc"`.

```lambda
type digits = \("\d"+)
type words = \("\w"+)

find("a1b22c333", digits)
// [{value: "1", index: 1}, {value: "22", index: 3}, {value: "333", index: 6}]

find("hello world", words)
// [{value: "hello", index: 0}, {value: "world", index: 6}]

find("hello world hello", "lo")
// [{value: "lo", index: 3}, {value: "lo", index: 14}]

find("no-match", digits)
// [] (empty array)

// Extract just matching values via pipe
find("a1b22", digits) |> ~.value     // ["1", "22"]
```

`find` and `replace` take an optional options map as their last argument:

| Option | Meaning |
|---|---|
| `limit: n` | only the first `n` matches |
| `last: n` | only the last `n` matches |
| `ignore_case: true` | match without regard to case |

`ignore_case` folds by Unicode simple case folding, the same way for a string
and for a pattern (S17.7.1): `É` matches `é` and `ẞ` matches `ß`, but `ß` does
not match `ss`, because each character folds to exactly one character.

```lambda
find("École", "é", {ignore_case: true}) |> ~.value   // ["É"]
replace("a1b2c3", \("\d"), "#", {limit: 2})              // "a#b#c3"
replace("aAa", "a", "-", {ignore_case: true})         // "---"
```

### contains(str, substring)

Check if a string contains a substring. Returns `true` or `false`. Also works on collections (see [Collection Functions](#collection-functions)).

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `contains(str, sub)` | Check substring presence | `contains("hello", "ell")` | `true` |

```lambda
contains("hello world", "world")   // true
contains("hello world", "xyz")     // false
contains("abcdef", "cd")           // true
contains("", "a")                  // false
```

### starts_with(str, prefix)

Check if a string starts with a given prefix. Returns `true` or `false`.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `starts_with(str, prefix)` | Check prefix | `starts_with("hello", "hel")` | `true` |

```lambda
starts_with("hello world", "hello")   // true
starts_with("hello world", "world")   // false
starts_with("abc", "")                // true
starts_with("abc", "abcd")            // false
```

### ends_with(str, suffix)

Check if a string ends with a given suffix. Returns `true` or `false`.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `ends_with(str, suffix)` | Check suffix | `ends_with("hello", "llo")` | `true` |

```lambda
ends_with("hello world", "world")   // true
ends_with("hello world", "hello")   // false
ends_with("abc", "")                // true
ends_with("abc", "abcd")            // false
```

### index_of(str, substring)

Return the index (`int`) of the first occurrence of a substring, or `null` if not found. Also works on collections (see [Collection Functions](#collection-functions)).

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `index_of(str, sub)` | First occurrence index | `index_of("hello", "ll")` | `2` |

```lambda
index_of("hello world", "world")   // 6
index_of("hello world", "xyz")     // null
index_of("abcabc", "bc")           // 1
```

When migrating code that tested the former `-1` sentinel, a non-negative check
remains valid: `index_of(text, needle) >= 0` is true exactly when a valid index
was found, because an ordered comparison against `null` evaluates to `null`,
which is falsy. Every old *miss* check is now dead code, and each fails toward
the found branch: `index_of(...) < 0` is likewise falsy `null`, while
`index_of(...) == -1` is always false and `!= -1` always true. Use
`index_of(...) is null` to test for absence. The same rule applies to
`last_index_of` and `ord`.

### last_index_of(str, substring)

Return the index (`int`) of the last occurrence of a substring, or `null` if not found. Also works on collections (see [Collection Functions](#collection-functions)).

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `last_index_of(str, sub)` | Last occurrence index | `last_index_of("abcabc", "bc")` | `4` |

```lambda
last_index_of("abcabc", "abc")    // 3
last_index_of("hello", "l")       // 3
last_index_of("hello", "xyz")     // null
```

### trim(str) / trim_start(str) / trim_end(str)

Remove whitespace from a string.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `trim(str)` | Remove leading and trailing whitespace | `trim("  hello  ")` | `"hello"` |
| `trim_start(str)` | Remove leading whitespace | `trim_start("  hello  ")` | `"hello  "` |
| `trim_end(str)` | Remove trailing whitespace | `trim_end("  hello  ")` | `"  hello"` |

```lambda
trim("  hello world  ")       // "hello world"
trim_start("  hello  ")       // "hello  "
trim_end("  hello  ")         // "  hello"
trim("\t\n hello \n")         // "hello"
```

### upper(str) / lower(str)

Convert string case by Unicode full case mapping, the same in every locale, as
JavaScript's `toUpperCase` and `toLowerCase` do (S17.7.2). A mapping may change
the length, and a symbol maps to a symbol. To compare text without regard to
case, use `ignore_case` (S17.7.1) rather than comparing `lower` results.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `upper(str)` | Convert to uppercase | `upper("hello")` | `"HELLO"` |
| `lower(str)` | Convert to lowercase | `lower("HELLO")` | `"hello"` |

```lambda
upper("hello")         // "HELLO"
lower("HELLO")         // "hello"
upper("café")          // "CAFÉ"
lower("Straße")        // "straße"
upper("straße")        // "STRASSE": ß has no one-letter capital
lower("ΣΑΣ")           // "σας": a final capital sigma becomes ς
```

### normalize(str, form?)

Unicode-normalize a string. The optional second argument names the form,
e.g. `'nfc'`; `normalize("e\u0301", 'nfc') == "é"` is `true`.

### url_resolve(base, relative)

Resolve a relative URL against a base URL.

```lambda
url_resolve("https://example.com/a/b", "../c")    // "https://example.com/c"
url_resolve("https://example.com/a/", "page.html") // "https://example.com/a/page.html"
```

### url_encode(text)

Percent-encode text for a URL query or a form body (RFC 3986): letters, digits and `- . _ ~` stay, and every other byte of the UTF-8 text becomes `%XX`.

```lambda
url_encode("a b&c=é")     // "a%20b%26c%3D%C3%A9"
"https://example.com/search?q=" ++ url_encode("lambda script")
```

### hash(value, algorithm)

The SHA-2 digest of binary, or of text's UTF-8 bytes, as binary. `algorithm` is `'sha256'`, `'sha384'` or `'sha512'`; `null` hashes as empty bytes.

```lambda
hash("abc", 'sha256')     // b'\xBA7816BF…F20015AD' (32 bytes)
len(hash(b'\x00FF', 'sha512'))   // 64
```

### verify_signature(public_key, message, signature, scheme)

Verify a public-key signature; return `true` for a valid signature and `false`
for a mismatched signature or malformed key. The pure function returns an
error for unsupported schemes, invalid argument types, or an unavailable
cryptographic provider. Keys, messages and signatures accept binary or UTF-8
text; `null` denotes empty bytes. Signatures are binary bytes, not hexadecimal.

Supported schemes are `'rsassa-pss-sha256'` (RSA 2048–8192 bits,
SHA-256/MGF1, 32-byte salt) and `'ecdsa-sha2-nistp256'` (P-256/SHA-256).
RSA and EC public keys use PEM or DER SubjectPublicKeyInfo; EC uses a named
P-256 curve and DER signatures. P-256 also accepts a 65-byte uncompressed SEC1
public key (`04 || x || y`), paired with a 64-byte P1363 `r || s` signature;
this raw profile requires canonical low-S. The encodings cannot be mixed.
The mbedCrypto provider rejects malformed keys, trailing bytes and extra PEM
blocks. Ed25519 is unsupported and raises an unsupported-scheme error.
The primitive reads no key files or ambient provider configuration and grants
no network, filesystem, installation or publisher authority
(**D11.1.2, D11.2.3–D11.2.4**).

### uuid()

A random version 4 UUID (RFC 4122) drawn from a cryptographically secure generator, such as `"3f2b8c1e-…-4…"`. It is a procedure, since each call returns a different value, so call it from a `pn`.

### ord(str)

Return the Unicode code point (`int`) of the first character. Works on both strings and symbols.

```lambda
ord("A")             // 65
ord("é")             // 233
ord("😀")            // 128512
ord('A')             // 65 (symbol input)
ord("hello")         // 104 (first character 'h')
ord("")              // null (empty string has no first character)
```

`index_of`, `last_index_of`, and `ord` use `null` for absence rather than the
older C-family `-1` sentinel. `null` gives all zero-or-one system functions one
uniform absence value and supports `value or default`; Lambda's nullable native
integer lane keeps `int | null` in the same native lane as `int`, so this does
not require the former boxing penalty. A private C/JavaScript adapter may keep
`-1` where the foreign API requires it, but it is normalized before returning
to Lambda.

### chr(int)

Return a 1-character string from a Unicode code point.

```lambda
chr(65)              // "A"
chr(233)             // "é"
chr(128512)          // "😀"
chr(null)            // "" (no code point)
chr(-1)              // "" (out of range)
chr(55296)           // "" (invalid Unicode surrogate)
```

`chr` always returns a string. A missing, out-of-range, or otherwise
non-encodable code point is represented by `""`; an error operand still
propagates as `error`.

**Round-trip:**
```lambda
chr(ord("Z"))        // "Z"
ord(chr(65))         // 65
```

---

## Collection Functions

Functions for working with arrays and other collections.

### Query & Test

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `len(x)` | Length of collection | `len([1, 2, 3])` | `3` |
| `content(e)` | An element's content items, as a read-only view | `content(<p a: 1, "x" >)` | `["x"]` |
| `contains(vec, val)` | Check if element exists | `contains([1, 2, 3], 2)` | `true` |
| `index_of(vec, val)` | Index of first match (`null` if none) | `index_of([1, 2, 3], 2)` | `1` |
| `last_index_of(vec, val)` | Index of last match (`null` if none) | `last_index_of([1, 2, 1], 1)` | `2` |
| `all(vec)` | All elements truthy? | `all([true, true, false])` | `false` |
| `any(vec)` | Any element truthy? | `any([false, false, true])` | `true` |

`contains`, `index_of`, and `last_index_of` work on lists, typed arrays (int, float), maps (key existence), and elements (children). They also work on strings (see [String Functions](#string-functions)).

```lambda
// List membership
contains([1, 2, 3], 2)              // true
contains(["a", "b", "c"], "d")      // false

// Index search
index_of([10, 20, 30, 20], 20)      // 1
last_index_of([10, 20, 30, 20], 20) // 3
index_of([1, 2, 3], 99)             // null

// Map key existence
contains({name: "Alice", age: 30}, 'name')   // true
contains({x: 1, y: 2}, 'z')                  // false
```

### Extraction

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `slice(vec, i, j)` | Extract slice [i, j) | `slice([1,2,3,4], 1, 3)` | `[2, 3]` |
| `slice(vec, i)` | Extract slice [i, end) | `slice([1,2,3,4], 2)` | `[3, 4]` |
| `take(vec, n)` | First n elements | `take([1, 2, 3], 2)` | `[1, 2]` |
| `drop(vec, n)` | Drop first n elements | `drop([1, 2, 3], 1)` | `[2, 3]` |

For a numeric array input, `slice`, `take`, and `drop` preserve the numeric
element type and return a numeric array, including when the selected range is
empty. Generic arrays and lists retain their ordinary collection behavior.

### Transformation

| Function             | Description                         | Example                                | Result             |
| -------------------- | ----------------------------------- | -------------------------------------- | ------------------ |
| `reverse(vec)`       | Reverse order                       | `reverse([1, 2, 3])`                   | `[3, 2, 1]`        |
| `sort(vec)`          | Sort ascending                      | `sort([3, 1, 2])`                      | `[1, 2, 3]`        |
| `sort(vec, 'desc')`   | Sort descending                     | `sort([1, 2, 3], 'desc')`               | `[3, 2, 1]`        |
| `sort(vec, fn)`      | Sort by key function                | `sort(users, (u) => u.age)`            | Sorted by age      |
| `sort(vec, options)` | Sort with options map               | `sort(users, {dir: 'desc', by: (u) => u.age})` | Sorted by age desc |
| `unique(vec)`        | Remove duplicates (preserves order) | `unique([1, 2, 2, 3])`                 | `[1, 2, 3]`        |
| `unique(a, b, ...)`  | Union: `unique(a ++ b ++ ...)`      | `unique([1, 2], [2, 3])`               | `[1, 2, 3]`        |
| `intersect(a, b, ...)` | Items of `a` held by every other  | `intersect([1, 2, 3], [2, 3, 4])`      | `[2, 3]`           |
| `except(a, b)`       | Items of `a` not held by `b`        | `except([1, 2, 3], [2])`               | `[1, 3]`           |
| `zip(v1, v2)`        | Pair elements                       | `zip([1, 2], [3, 4])`                  | `[[1, 3], [2, 4]]` |
| `clip(vec, lo, hi)`  | Clamp every item into `[lo, hi]`    | `clip([1, 5, 9], 2, 8)`                | `[2, 5, 8]`        |

`reverse`, `sort`, `unique`, `take`, `drop`, and collection `slice` preserve
the numeric-array carrier and element type when their input is numeric. This
also applies to `sort` with a direction, key function, or options map. Thus a
numeric empty result remains a typed numeric `[]`, rather than degrading to a
generic list.

```lambda
let nums = [3, 1, 3, 2]
sort(nums)             // numeric [1, 2, 3, 3]
unique(nums)           // numeric [3, 1, 2]
reverse(nums)          // numeric [2, 3, 1, 3]
take(nums, 0)          // typed numeric []
drop(nums, 4)          // typed numeric []
slice(nums, 1, 1)      // typed numeric []
```

### Construction

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `fill(n, value)` | Vector of n copies | `fill(3, 5)` | `[5, 5, 5]` |
| `range(start, end, step)` | Range with step | `range(0, 10, 2)` | `[0, 2, 4, 6, 8]` |

For static inference, `fill` has the conceptual relationship
`fn fill(n: int, value: as T) T[]`: the result's element contract comes from
`value`, not from the count. This describes result propagation only; it does
not expose a binder name or change `fill`'s native execution. [S11.4.9]

### Reduction

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `reduce(vec, fn)` | Reduce with binary function | `reduce([1,2,3], (a,b) => a+b)` | `6` |

Reduce a collection to a single value by applying a binary function cumulatively. Uses the first element as the initial accumulator.

```lambda
slice([1, 2, 3, 4], 1, 3)  // [2, 3]
slice([1, 2, 3, 4], 2)     // [3, 4]
take([1, 2, 3, 4], 2)      // [1, 2]
drop([1, 2, 3, 4], 2)      // [3, 4]

all([true, true, false])   // false
any([false, false, true])  // true

reverse([1, 2, 3])         // [3, 2, 1]
sort([3, 1, 2])            // [1, 2, 3]
sort([1, 2, 3], 'desc')     // [3, 2, 1]

// Sort by key function
let users = [{name: "Bob", age: 30}, {name: "Alice", age: 25}]
sort(users, (u) => u.age)  // sorted by age ascending
sort(users, {dir: 'desc', by: (u) => u.age})   // sorted by age descending
// the key is a function: `~` is bound only inside a pipe body (S10.1.3)

unique([1, 2, 2, 3, 3])    // [1, 2, 3]
zip([1, 2], ["a", "b"])    // [[1, "a"], [2, "b"]]

fill(3, 0)                 // [0, 0, 0]
range(0, 10, 2)            // [0, 2, 4, 6, 8]

reduce([1, 2, 3, 4], (a, b) => a + b)     // 10 (sum)
reduce([1, 2, 3, 4, 5], (a, b) => a * b)  // 120 (product)
```

> **Note**: `reduce` requires at least one element. If only one element, it is returned directly without calling the function.

---

## Date/Time Functions

Functions for date and time operations.

### Current Time

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `datetime()` | Current date and time | `datetime()` | `t'2025-01-23T14:30:00'` |
| `datetime(x)` | Parse a string, or a Unix timestamp in milliseconds | `datetime("2025-01-01")` | `t'2025-01-01'` |
| `date()` / `time()` | Current date / current time | `date()` | `t'2025-01-23'` |
| `date(y, m, d)` | Date from parts | `date(2025, 4, 26)` | `t'2025-04-26'` |
| `time(h, m, s)` | Time from parts | `time(10, 30, 45)` | `t'10:30:45'` |
| `today()` | Current date | `today()` | `t'2025-01-23'` |
| `now()` | Current timestamp (proc) | `now()` | `t'2025-01-23T14:30:00'` |
| `justnow()` | Time when current script evaluation started | `justnow()` | `t'14:30:00'` |

### Date/Time Extraction

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `date(dt)` | Extract date part | `date(t'2025-01-01T14:30')` | `t'2025-01-01'` |
| `time(dt)` | Extract time part | `time(t'2025-01-01T14:30')` | `t'14:30:00'` |

```lambda
pn main() {                    // today() reads the clock, so it is a pn
    datetime()                 // Current date and time
    today()                    // Current date
    justnow()                  // Current time

    date(t'2025-01-01T14:30')  // t'2025-01-01'
    time(t'2025-01-01T14:30')  // t'14:30:00'
}
```

---

## Variadic Argument Functions

Functions for accessing variable arguments inside variadic functions.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `varg()` | All variadic arguments | `varg()` | List of args |
| `varg(n)` | nth variadic argument (0-indexed) | `varg(0)` | First arg |

```lambda
// Define a variadic function
fn sum_all(...) => sum(varg())
fn first_arg(...) => varg(0)
fn count_args(...) => len(varg())

// Use the functions
sum_all(1, 2, 3, 4)        // 10
first_arg("a", "b", "c")   // "a"
count_args(1, 2, 3)        // 3
```

---

## Dynamic Application

`call(f, args)` applies `f` to the members of the array `args` as individual
arguments. It is the way to forward a collected argument list — including to
another variadic function, which nothing else expresses. Spread does **not**
expand into an argument list (S12.3.5): `f(*xs)` passes `xs` as one value.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `call(f, args)` | Apply `f` to the members of `args` | `call(add, [1, 2])` | `3` |

```lambda
fn add(a, b) => a + b
call(add, [1, 2])                 // 3
call((x) => x * 3, [4])           // 12

// forwarding a variadic argument list
fn sum_all(...) => sum(varg())
fn wrapper(...) => call(sum_all, varg())
wrapper(1, 2, 3)                  // 6
```

`call` is the built-in **effect-polymorphic** function (S12.1.4v3): its colour
follows `f`, so `call(f, …)` is a `fn` call when `f` is an `fn` and a `pn` call
when `f` is a `pn`. Calling a `pn` from `fn` context is therefore an error —
reported at compile time when `f` is statically known, at run time otherwise.

Because the call is dynamic by construction, three things follow (S12.3.4):
arity is checked at run time rather than statically, the result type is `any`,
and the call does not take a direct-call fast path.

---

## Input/Output Functions

Lambda Script provides comprehensive support for file I/O with unified path/URL handling and multiple document formats.

### Unified Path and URL Handling

Lambda uses `Path` literals with unified syntax for both local files and remote URLs:

```lambda
// Local paths
let local = /.data.'config.json'         // Relative path
let absolute = /.Users.name.project      // Absolute path

// Remote URLs
let api = https.'api.example.com'.data   // HTTPS URL
let file_url = /.path.to.file            // File URL

// input() raises on failure; propagate with ^
let data = input(local)^
let remote = input(api)^
```

### Input and Parsing Functions

These functions can be used in both `fn` and `pn` functions, but `input` is an
effectful `T^` operation: invalid targets, failed loads, and parse failures
raise an error. Propagate it with `^` or handle it with `^ { ... }`; a failed
`input` never returns successful `null`.

#### input(target) / input(target, format)

Parse content from a file path or URL.

| Function | Result | Description | Example |
|----------|--------|-------------|---------|
| `input(target)` | `data^E` | Parse target (auto-detect format) | `input(/.'data.json')^` |
| `input(target, format)` | `data^E` | Parse target with specified format | `input("data.json", 'json')^` |

`p#` is the same read spelled as an operator: `p#` is `input(p)`, and
`p#a.b` forces and then navigates. `input(p, format)` stays the
explicit-format spelling, and `exists(p)` the probe that forces nothing.

**Supported Input Formats**: `json`, `xml`, `html`, `xhtml`, `yaml`, `toml`, `ini`, `properties`, `csv`, `markdown`, `rst`, `asciidoc`, `wiki`, `org`, `textile`, `man`, `latex`, `typst`, `mark`, `pdf`, `eml`, `ics`, `vcf`, `css`, `math`, `graph`, `text`, `binary`, `zip`, `7z`, `tar`, `rar`, `rar5` — see [Markup_Formats_Support.md](Markup_Formats_Support.md) for the tree each one produces and the `{type, flavor}` option form.

RTF uses the script package `lambda.doc.rtf`: `rtf.parse_file(path)^` or `rtf.parse(source)^`.

Wiki dialects use `"wiki:<flavor>"` or `{type:"wiki", flavor:"zimwiki"}`.
Unqualified `wiki` and `.wiki` input default to MediaWiki; other dialects
require explicit selection. See the [ten wiki profiles](Markup_Formats_Support.md#15-wiki-dialect-coverage)
for supported syntax, task/tag mappings, and current limits.

**Archive input** returns a captured `fs` tree. Supported native formats are
ZIP32/ZIP64 (including ZIP-backed `.docx`/JAR packages), 7z, tar, legacy RAR,
and RAR 5.0. `input()` captures and closes the source, then validates its
index (**S12.4.1v3**). Ordinary directory input still returns child Paths.

ZIP, 7z and non-solid legacy-RAR member bytes decode on first content access;
listing children never decodes their bodies. Solid 7z access can also decode
predecessors, charged to the same expansion budget. Compressed tar and RAR5
capture/check their payloads eagerly; member parsing stays lazy for every
format (**S14.3.1v3**). Bytes, parse results and failures are cached.

7z admits Copy/LZMA/LZMA2 with supported BCJ/Delta filters. Tar admits
V7/ustar/pax/GNU files/directories and gzip/bzip2/xz/zstd wrappers (`.tgz`,
`.tbz2`, `.txz`, `.tzst` aliases included). `'rar'` accepts either RAR signature;
`'rar5'` requires RAR 5.0. Legacy solid RAR, encryption, split volumes,
self-extracting archives, links/special entries and unadmitted methods are
rejected. Native tar/RAR/7z input is unavailable in the browser WASM build.
Archive writing remains ZIP-only; captured trees can be converted to ZIP.

Use `input(path, 'binary')^` or `input(member, 'binary')^` for exact bytes.
Explicit formats override auto-detection. An empty binary source returns
`null` (**S2.2.2v2**). Nested archive members remain binary by default; open
one explicitly with `'zip'`, `'7z'`, `'tar'`, `'rar'` or `'rar5'`.

Input maps accept the bounded quota options listed in
[ZIP I/O §9.1](../vibe/Lambda_IO_Zip.md#91-limits-and-output-options).
Unknown options follow **S17.8.1**. Navigate through `content(node)^`, since
direct element iteration also visits attributes (**S8.1.2v2**).

```lambda
pn inspect_archive(source) {
    let archive = input(source)^
    let parts = content(archive)^;
    {name: parts[0].name, entry_path: parts[0].entry_path}
}
```

Mark auto-detection uses only `.mark` (D10.1.1); `input(target, 'mark')`
accepts any filename regardless of its extension (D10.1.2).

| Format | Description | Example |
|--------|-------------|---------|
| JSON | JavaScript Object Notation | `input(/.'data.json', 'json')` |
| XML | Extensible Markup Language | `input(/.'config.xml', 'xml')` |
| HTML | HyperText Markup Language | `input(/.'page.html', 'html')` |
| XHTML | XML syntax producing an HTML tree (D10.1.4) | `input("page.xhtml", 'xhtml')^` |
| YAML | YAML Ain't Markup Language | `input(/.'config.yaml', 'yaml')` |
| TOML | Tom's Obvious Minimal Language | `input(/.'config.toml', 'toml')` |
| Markdown | Markdown markup | `input(/.'doc.md', 'markdown')` |
| CSV | Comma-Separated Values | `input(/.'data.csv', 'csv')` |
| LaTeX | LaTeX markup | `input(/.'doc.tex', 'latex')` |
| PDF | Portable Document Format | `input(/.'doc.pdf', 'pdf')` |
| CSS | Cascading Style Sheets | `input(/.'style.css', 'css')` |
| INI | Configuration files | `input(/.'config.ini', 'ini')` |
| Math | Mathematical expressions | `input(/.'formula.txt', 'math')` |
| OBJ | Wavefront geometry as ordered Lambda elements | `input("model.obj", 'obj')` |
| MTL | Wavefront material library as ordered Lambda elements | `input("model.mtl", 'mtl')` |
| glTF | JSON model, skin, and animation document as maps/arrays | `input("scene.gltf", 'gltf')` |
| A3D | ASCII Model3D geometry, skeletons, actions, and voxels | `input("character.a3d", 'a3d')` |
| STL | ASCII or binary facets as typed `normals`/`positions` arrays | `input("part.stl", 'stl')` |
| PLY | ASCII or binary elements, one typed column or list per property | `input("scan.ply", 'ply')` |

These model formats map to existing Lambda values (D5.1.3). External
buffers, textures, and procedural scripts remain references; parsing does not
load dependencies or start playback. To resolve supported model assets into
renderable scene elements and shared animation clips, use `lambda.scene.load()`
([asset-loading API and profiles](../vibe/radiant/Radiant_Design_WebGL.md#15-asset-loading-into-native-scenes), D9.3.4/S12.1.1v2).
See the [3D input mappings and limits](../vibe/radiant/Radiant_Design_WebGL.md#14-textual-3d-asset-input).

**Input Function Usage:**

```lambda
// Basic input parsing with Path literals
let data = input(/.'file.json', 'json')^
let config = input(/.'settings.yaml', 'yaml')^

// Input from URLs
let api_data = input(https.'api.example.com'.'users.json')^

// Input with options map
let math_expr = input(/.'formula.txt', {type: 'math', flavor: 'latex'})^
let csv_data = input(/.'data.csv', {type: 'csv'})^
// Strict CSV requires an explicit header and rejects malformed or lossy rows.
let strict_csv = input(/.'data.csv', 'csv-strict')^

// Auto-detection (based on file extension)
let auto_data = input(/.'document.md')^  // Automatically detects Markdown
```

#### parse(str) / parse(str, format)

Parse captured content into Lambda data structures. Strings and immutable
binary values are accepted by format parsers. Captured ZIP members can also be
parsed directly; this decodes only retained bytes and performs no live file or
network acquisition (S12.1.1v3, S12.4.1v2, S14.3.1v2).

| Function | Description | Example |
|----------|-------------|--------|
| `parse(str)` | Parse string (auto-detect format) | `parse("{\"x\": 1}")` |
| `parse(str, format)` | Parse string with specified format | `parse(str, 'json')` |
| `parse(bytes, format)` | Parse immutable binary bytes | `parse(bytes, 'zip')` |
| `parse(member, format)` | Parse a captured ZIP member | `parse(member, 'xml')` |
| `parse(str, g)` | Parse with grammar `g` from its first rule | `parse("1 + 2", calc)` |
| `parse(str, g, 'rule')` | Parse with grammar `g` from the named rule | `parse("(1)", calc, 'primary')` |
| `parse(str, g.rule)` | Parse from a rule given as a type | `parse("42", calc.number)` |
| `parse(str, g, options)` | Options map: `rule` (a symbol) and `spans` (bool: `start`/`end` byte offsets on every element) | `parse(s, calc, {rule: 'expr', spans: true})` |

**Supported Formats**: Same as `input()` — `json`, `xml`, `html`, `xhtml`, `yaml`, `toml`, `markdown`, `csv`, `latex`, `css`, `ini`, `math`, `obj`, `mtl`, `gltf`, `a3d`, `stl`, `ply`

`parse(css, {type:"css", flavor:"tokens"})^` returns an ordered array of
`{kind, raw, value}` CSS tokens. Values decode CSS escapes; raw slices retain
authored spelling. Malformed strings/URLs and the 4 MiB / 262,144-token limits
raise parse errors. This projection supports publication resource rewriting.

`parse(text, 'xhtml')^` selects strict XML syntax and returns an HTML-compatible
`<#document>` tree (**D10.1.4**). The root must be XHTML `html`; namespace
identity, XML case sensitivity, whitespace and CDATA are preserved. For file
input, `.xhtml`/`.xht` select this format automatically. See
[XHTML input and limits](Markup_Formats_Support.md#xhtml-input--html-document-tree)
for examples, Radiant commands and the feature gallery. Format the result
with `'html'`; `'xhtml'` is an input format, not an output formatter.

For XML, `{type:'xml', flavor:'strict', preserve_whitespace:true}` retains
leading/trailing spaces and whitespace-only text nodes. The default remains
`false`, which trims text-only elements and omits whitespace-only children.
The option must be a boolean; strict validation still applies (S7.4.2).

```lambda
// Parse JSON string
let data = parse("{\"name\": \"Alice\", \"age\": 30}", 'json')^
data.name     // "Alice"

// Auto-detect JSON from content
let data2 = parse("{\"x\": 1}")^
data2.x       // 1

// Parse with options map
let expr = parse("x^2 + y", {type: 'math', flavor: 'latex'})^

// Parse CSV, falling back to an empty list on failure
let csv = parse("name,age\nAlice,30\nBob,25", 'csv') ^ { [] }
```

**Grammars**: a `grammar Name { ... }` declaration defines a language — `:=`
rules are string-pattern tokens, `=` rules are PEG rules with ordered choice
`|`, comma sequences, repetition, lookahead and `prec`/`prec.left`/`prec.right`
for left-recursive operators — and `parse` turns text in that language into
an element per rule. Literal tokens and `"..."` token rules appear as
strings, `'...'` token rules as symbols; a `space := ...` rule is skipped
between tokens. A failed parse raises E407 with the furthest position
reached and what was expected there.

```lambda
grammar calc {
    expr   = prec.left(1, expr, "+", expr) | prec.left(2, expr, "*", expr) | number
    number := "\d"+
    space  := " "*
}
parse("1 + 2 * 3", calc)^       // <expr <expr "1"> "+" <expr <expr "2"> "*" <expr "3">>>
"1 +" is calc                   // false: the first rule must parse the whole text
let e = calc.expr               // a rule is a type; bind it to test membership
"2 * 3" is e                    // true
```

A grammar can `import` another grammar's rules (local rules of the same name
override them), and a quoted name such as `'word'` in a rule refers to the
rule `word`. Bundled grammars live in the `grammar` package
([Lambda_Packages.md](Lambda_Packages.md) §12).

Design: `vibe/Lambda_Design_Grammar_Parser.md`.

`parse(bytes, g[, rule_or_options])` also accepts binary input. Lexical patterns
match over the byte alphabet; ordinary token values are binary, while symbol
tokens retain their symbol domain. Spans remain byte offsets. An empty binary
token is `null` (S2.2.2v2). Text input retains Unicode/string behavior. Grammar
results are GC-owned and temporary parse storage is released after each call
(GM14, D6.3.3); captured bytes need no text decoding before parsing.

**Source positions** (`parse()` only): with `sourcepos: true` in the options
map, each top-level block of a markup document (Markdown and the other
lightweight markup formats) carries a `sourcepos` attribute naming the source
lines it spans, as cmark writes it: `"startline:startcol-endline:endcol"`,
1-based, trailing blank lines excluded. Nested blocks carry none, and lines no
block claims (such as link reference definitions) are reported by no block.
The option must be a bool.

```lambda
let doc = parse("# Title\n\nSome\ntext.\n", {type: 'markdown', sourcepos: true})^
// <body <h1 sourcepos: "1:1-1:7", ...> <p sourcepos: "3:1-4:5", ...>>
```

> **Note**: `parse()` can raise errors. Propagate with `parse(...)^`, or handle
> locally with `parse(...) ^ { … ~ … }` where `~` is the error.
> Malformed input and unsupported formats return an error with a parser
> diagnostic; a successfully parsed value such as JSON `null` remains `null`.

`parse_html_fragment(str)` parses an HTML fragment into an element. A wrong
argument type or parser/allocation failure returns an error rather than a
successful `null`.

#### exists(target)

Check if a file, directory, or URL target exists. Returns `true` or `false`.

```lambda
let file_exists = exists(/.'config.json')
let dir_exists = exists(/.data)

if exists(/.'cache.json') {
    let cached = input(/.'cache.json')^
}
```

#### format(data) / format(data, type)

Format data as a string in various formats. This is a pure function that returns a string.

| Function | Description | Example |
|----------|-------------|---------|
| `format(data)` | Format data as Lambda representation | `format(obj)` |
| `format(data, type)` | Format data as specified type | `format(obj, 'json')` |

```lambda
// Format data as different types
let json_str = format(data, 'json')
let yaml_str = format(data, 'yaml')
let xml_str = format(data, 'xml')

// Format with options
let pretty_json = format(data, {type: 'json', indent: 2})
let compact_json = format(data, {type: 'json', compact: true})
```

JSON defaults to two spaces per level. `compact: true` or `indent: 0`
suppresses insignificant whitespace; a positive integer `indent` sets spaces
per level. `compact` must be bool and `indent` must be a non-negative integer.
Compact output takes precedence when both options are supplied. The broader
unknown-option policy is S17.8.1 in [formal semantics](Lambda_Formal_Semantics.md).

Wiki targets accept `"wiki:<flavor>"` or
`{type:"wiki", flavor:"jira", loss:"error"}` and invoke the shipped
`lambda.doc.wiki` Lambda Script writers (D9.3.4). The default flavor is
`mediawiki`; the default loss policy is `error`. `loss:"allow"` permits
diagnosed losses. Use `wiki.format_report` to inspect `{text, diagnostics}`
before allowing them. See [wiki output](Markup_Formats_Support.md#51-wiki-output).

```lambda
let document = parse("= Title =\n\n**Text**", "wiki:creole")^
format(document, {type:"wiki", flavor:"jira"})^
```

`format(layer, 'usdc')^` emits a static binary USD layer. Pass a Scene3D
element to author a layer or a retained USD layer to preserve declarations
(D10.1.11v2). `output(layer, "scene.usdc")^` selects the same writer.
See [static USD interchange](Lambda_Packages.md#static-usd-interchange)
for layer selection and USDZ member encoding.

`format(scene, 'gltf')` serializes a `lambda.scene` element tree, such as a `scene()` or a `load()` result, as a glTF 2.0 JSON string with an embedded geometry buffer; `format(scene, 'glb')` returns GLB bytes as a binary value. GLB embeds PNG/JPEG data-URI images; external image URIs remain references. Groups, meshes, materials, textures, cameras, punctual lights, skinning, morph targets and supported animation tracks are exported. Missing inverse binds are inferred from the authored bone and mesh world transforms; unsupported or singular constructs raise an error. See the [export mapping](../vibe/radiant/Radiant_Design_GLB_VRM.md#gltf-and-glb-export).

`asciidoc`/`adoc`, `man`/`troff`, `typst`, `eml`, `vcf`/`vcard`, and
`ics`/`ical`/`icalendar` use the shipped `lambda.doc.misc` package (D9.3.4).
They accept `{type, loss}` options with strict `loss:"error"` defaults.
`format_report` in that package exposes losses before serialization is
accepted. See [source formatters](Script_Formats_Support.md) for record
precedence, man title options, and MIME support.

### Procedural I/O Functions

Functions that have side effects (I/O, state changes). These are only available in procedural functions (`pn`).

#### Overview

| Function | Description | Example |
|----------|-------------|---------|
| `print(args...)` | Print values to console | `print("x =", x)` |
| `output(data, target)` | Write data to file/URL | `output(data, /.'out.json')` |
| `output(data, target, {mode: "append"})` | Append data to file/URL | `output(line, /.'log.txt', {mode: "append"})` |
| `io.copy(src, dst)` | Copy a file (directory copy not yet implemented) | `io.copy(/.'a.txt', /.'b.txt')` |
| `io.move(src, dst)` | Move/rename file or directory | `io.move(/.old, /.new)` |
| `io.delete(target)` | Delete file or directory | `io.delete(/.'temp.txt')` |
| `io.mkdir(path)` | Create directory | `io.mkdir(/.data)` |
| `io.create_file(path, content)` | Publish a new file without replacing an existing destination | `io.create_file(/.'invoice.txt', text)` |
| `io.touch(path)` | Create empty file or update timestamp | `io.touch(/.'flag.txt')` |
| `io.symlink(target, link)` | Create symbolic link | `io.symlink(/.src, /.link)` |
| `io.chmod(path, mode)` | Change file permissions | `io.chmod(/.'script.sh', "755")` |
| `io.rename(src, dst)` | Rename file or directory | `io.rename(/.'a.txt', /.'b.txt')` |
| `io.fetch(url, options?)` | HTTP request to a response map `{status, ok, url, headers, body, bytes}`; `to` streams to disk, `progress` is a callback; `fetch(url, options)` is the bare spelling | `io.fetch(https.'api.example.com', {method: 'POST'})` |
| `io.grep(source, pattern, options?)` | Search files line by line, like grep | `io.grep(/.src, "TODO", {line: true})` |
| `io.cell_width(codepoint)` | Terminal cell width from Unicode metadata; `null` for an invalid scalar | `io.cell_width(ord("界"))` |
| `io.unicode_category(codepoint)` | Two-letter Unicode general category; `null` for an invalid scalar | `io.unicode_category(ord("界"))` |
| `io.text_search(source, query, options?)` | Ranked full-text search over files | `io.text_search(/.doc, "memory -draft", {limit: 10})` |
| `io.exec(program, args, options?)` | Cancellable process capture with an argument array | `io.exec("git", ["status", "--porcelain=v1", "-z"])` |
| `cmd(command, args?)` | Execute a shell command; `args` is one array (or string) | `cmd("ls", ["-la"])` |
| `clock()` | Monotonic clock in seconds | `clock()` |

`io.cell_width` returns `-1` for a control scalar and uses the runtime's
utf8proc width table for printable scalars. These are metadata queries; callers
decide wrapping and word boundaries in Lambda. String offsets remain Unicode
code-point offsets (S2.5.8), while `lambda.io.terminal` is a shipped package
under the module path rules of D9.3.4.

#### print(args...)

Prints values to the console (stdout). Arguments are stringified and joined with a single space separator. **No newline is added**: end a line with `"\n"` yourself. Output is line-buffered wherever stdout goes: each newline makes the line visible at once, so a parent process reading a Lambda child's output (`io.exec` with `progress`) sees each line as it is printed.

```lambda
pn main() {                  // print is a pn: only a pn may call it
    print("Hello, world!\n")
    print(42, "\n")          // "42 " then a newline: arguments are space-joined
    print("x =", 42, "\n")
}
```

#### output(data, target) / output(data, target, format)

Writes data to a file or URL. The format can be auto-detected from the target extension or explicitly specified.

```lambda
pn save_data() {
    let data = {name: "Alice", age: 30, scores: [95, 87, 92]}

    // Using Path literals
    output(data, /.'result.json')^     // Writes JSON
    output(data, /.'result.yaml')^     // Writes YAML
    output(data, /.'result.xml')^      // Writes XML

    // Explicit format specification
    output(data, /.'data.txt', 'json')^    // Force JSON format
    output(data, /.'data.out', 'yaml')^    // Force YAML format

    // With options
    output(data, /.'pretty.json', {format: 'json'})^
}
```

ZIP output consumes an archive node, a directory node, its child view, or a
constructed `fs` tree. A `.zip` target selects ZIP automatically; package
extensions such as `.docx` require explicit `'zip'`. Original archive-member
bytes round-trip independently of parsed content. Constructed files carry
text/binary children, or one structured value with an explicit `format`
attribute. Empty files and directories are preserved.

ZIP options are `format: 'zip'`, `compression: 'deflate' | 'stored'`,
`compression_level: -1..9`, `zip64: bool`, and `deterministic: bool`, plus
shared quota options. ZIP64 is automatic when required; `zip64: true` forces
it for small archives. Output encodes completely before atomic replacement,
returns the byte count, and rejects append mode (**S10.1.4/S12.1.1v2**).
See [ZIP I/O §9.1](../vibe/Lambda_IO_Zip.md#91-limits-and-output-options)
for defaults and constructed-tree examples.

**Supported output formats:**

| Format | Extension | Description |
|--------|-----------|-------------|
| `json` | `.json` | JSON format |
| `yaml` | `.yaml`, `.yml` | YAML format |
| `xml` | `.xml` | XML format |
| `html` | `.html`, `.htm` | HTML format |
| `markdown` | `.md` | Markdown format |
| `wiki` / `wiki:<flavor>` | `.wiki`, `.mediawiki` default to MediaWiki | Lambda Script wiki writers; explicit selector for other dialects |
| `asciidoc`, `man`, `typst` | `.adoc`, `.asciidoc`, `.asc`; `.man`, `.1`–`.9`; `.typ`, `.typst` | Mark Doc source writers in `lambda.doc.misc` |
| `eml`, `vcf`, `ics` | `.eml`; `.vcf`, `.vcard`; `.ics`, `.ical` | Email, vCard, and iCalendar source writers |
| `mark` | `.mark` | Mark Notation (D10.1.1) |
| `text` | `.txt` | Plain text |
| `toml` | `.toml` | TOML format |
| `zip` | `.zip` | ZIP32/ZIP64 filesystem tree; Stored or DEFLATE |
| `ini` | `.ini` | INI configuration format |

#### Output Function

Lambda uses `output(...)` for file writing in procedural functions.

##### Write/Truncate

`output(data, target)` writes data to a target, truncating existing content:

```lambda
pn generate_report() {
    let report = {title: "Monthly Report", date: today(), items: [...]}
    output(report, /.reports.'monthly.json')^
}
```

##### Append

Pass `{mode: "append"}` as the third argument to append:

```lambda
pn log_event(event) {
    let entry = format({time: now(), event: event}, 'json')
    output(entry, /.logs.'events.jsonl', {mode: "append"})^
}

pn process_items(items) {
    for item in items {
        output(process(item), /.'output.txt', {mode: "append"})^
    }
}
```

#### io Module Functions

The `io` module provides procedural functions for file system operations.

> **Import Styles:** The `io` module supports three import styles:
> - **No import** (default): `io.copy(/.a, /.b)` — always available
> - **Global import** (`import io;`): `copy(/.a, /.b)` — all functions without prefix
> - **Aliased import** (`import f:io;`): `f.copy(/.a, /.b)` — use custom prefix

##### io.copy(source, destination)

Copy a file to a new location. A remote `source` (`http`, `https`) is downloaded
straight to `destination` through `io.fetch` with `to`, parking the task while
the bytes arrive.

```lambda
pn backup_config() {
    io.copy(/.'config.json', /.backup.'config.json')^
}
```

> **Not yet implemented.** Copying a directory: `io.copy` on a folder reports success but writes an empty file instead of a recursive copy. Copy the files one by one. `io.delete` on a folder does delete it recursively.

##### io.move(source, destination)

Move or rename a file or directory.

```lambda
pn archive_logs() {
    io.move(/.logs.'current.log', /.logs.archive.'2024-01.log')^
}
```

##### io.delete(target)

Delete a file or directory.

```lambda
pn cleanup() {
    io.delete(/.'temp.txt')^
    io.delete(/.cache)^  // Delete directory recursively
}
```

##### io.mkdir(path)

Create a directory (and parent directories if needed).

```lambda
pn setup_project() {
    io.mkdir(/.src)^
    io.mkdir(/.tests)^
    io.mkdir(/.docs.api)^  // Creates parent dirs too
}
```

##### io.touch(path)

Create an empty file or update its modification timestamp.

```lambda
pn mark_complete() {
    io.touch(/.build.'.done')^
}
```

##### io.create_file(path, content)

Publish a string or binary payload as a new local file and return its byte
count. The parent directory must already exist. The operation stages and syncs
the complete payload before an exclusive publication, requiring macOS
`F_FULLFSYNC` in addition to `fsync`; an existing destination,
including a symbolic link, causes an error. If the directory sync fails after
publication, the error says the file was published but its durability is
uncertain: inspect the destination before retrying. This immediate I/O effect
is not undone by a later SQLite rollback (S12.4.4v4). It is unavailable when a
security I/O client is bound until the broker supports exclusive creation
(D11.1.2, D11.2.2), and on platforms without the anchored writer, including the
current Windows implementation. An older Lambda runtime rejects this distinct
operation; `output` with an unknown mode does not provide the same guarantee.

##### io.symlink(target, link_path)

Create a symbolic link.

```lambda
pn setup_links() {
    io.symlink(/.config.'production.json', /.'config.json')^
}
```

##### io.chmod(path, mode)

Change file permissions (Unix-style).

```lambda
pn make_executable() {
    io.chmod(/.scripts.'deploy.sh', "755")^
    io.chmod(/.'secrets.env', "600")^
}
```

##### io.rename(source, destination)

Rename a file or directory (alias for move within same directory).

```lambda
pn rename_file() {
    io.rename(/.'draft.txt', /.'final.txt')^
}
```

##### io.fetch(url, options?)

Performs an HTTP request, or reads a local file through the same path, and returns one response map, like a JavaScript `Response` that has already been read. The transfer runs off the loop thread while the calling task parks, so other tasks and a window keep running (S13.1.1v3, D6.3.3). The result is `{status, ok, url, headers, body, bytes}`: `status` is the HTTP status (200 for a local file; 206 or 416 when a local read carries a single `Range: bytes=a-b` header, which it honours as a server would), `ok` is true for a 2xx status, `url` is the final URL after redirects (a `file:` URL for a local source), `headers` maps lowercased header names to values (a repeated name keeps its last value), `body` is a string for text content types (`text/*`, JSON, XML, YAML, CSV, JavaScript, HLS playlists and the like) and `binary` otherwise (`null` when the body is empty bytes or was written to disk), and `bytes` is the body's size. A 4xx or 5xx response is a result, not an error; a connection, TLS or timeout failure raises one (405 *network error*, 406 *network timeout*), and a missing local file raises 401.

Options: `method` (default "GET"), `body` (text or binary), `headers` (a map of text values), `timeout` (seconds, default 30), `user_agent`, `follow_redirects` (default true), `verify_tls` (default true), `max_bytes` (the body may not exceed it), `to` (a local path: the body streams into `<path>.part` and is renamed to `path` on success, and `body` is `null`), `resume` (with `to`: continue an existing `.part` with a Range request), `progress` (a function, `fn` or `pn`) and `progress_ms` (default 250).

The `progress` callback receives `{url, received, total, rate}` — `total` is `null` while unknown, `rate` is bytes per second — on the calling task's own stack, between parks: at most once per `progress_ms`, with the latest level (ticks inside the window are not queued), and once more with the final counters. What it does with the level is its business: `send` it to another task, print it, or update a view. If it raises, the transfer is aborted and `io.fetch` raises that error; cancelling the task aborts the transfer the same way, and the `.part` file is removed unless `resume` is set. A local file as the source is read, or with `to` copied in chunks, with the same progress calls, which is how offline tests exercise the path.

```lambda
pn api_operations() {
    // GET request
    let data = io.fetch(https.'api.example.com'.users, {
        headers: {Authorization: "Bearer token123"}
    })^
    if (data.ok) print(data.headers.'content-type', " ", len(data.body))

    // POST request
    let result = io.fetch(https.'api.example.com'.users, {
        method: 'POST',
        headers: {'Content-Type': "application/json"},
        body: format({name: "Alice", email: "alice@example.com"}, 'json')
    })^
    print(result.status)
}

pn download(url, logger) {
    // bytes go straight to disk; the callback forwards each level to a logging task
    let saved = io.fetch(url, {to: "temp/talk.mp4",
        progress: pn (p) => { send(logger, {received: p.received, total: p.total}) ^ { null } }})^
    saved.bytes
}
```

##### io.grep(source, pattern, options?)

Search files for a pattern, line by line, like grep. `source` is a path to a file or a directory, a path ending in `*` (the directory's own files) or `**` (everything below), a string naming a local path, or an array of these. `pattern` is a string (literal text) or a string pattern, or an array of either; a match of any of them counts. The result is an array of match maps in a stable order: sources as given, files in path order, matches in position order.

Each match map has `value` (the matched text) and `index` (its offset in code points from the start of the file, the unit in-memory `find` uses). A search over a directory, a wildcard or an array adds `file` (a path when the source was a path, otherwise text). Options add more fields:

| Option | Type | Default | Effect |
|--------|------|---------|--------|
| `line` | bool | false | adds `line`, the 1-based line number |
| `byte_offset` | bool | false | adds `byte_offset`, the match's 0-based offset in bytes |
| `text` | bool | false | adds `text`, the whole line without its terminator |
| `line_ending` | bool | false | adds `line_ending`, how the line ended: `"\n"`, `"\r\n"`, or `null` for a last line with no terminator |
| `context`, `before`, `after` | int | 0 | adds `before`/`after`, arrays of the neighbouring lines' text |
| `ignore_case` | bool | false | Unicode simple case folding, as `find` |
| `word` | bool | false | a match may not touch a letter, digit or `_` on either side |
| `whole_line` | bool | false | the pattern must match a whole line |
| `invert` | bool | false | report the lines with no match (`value` is the line) |
| `limit` | int | none | at most this many matches in total, the first in path order |
| `limit_per_file` | int | none | at most this many matches per file |
| `files` | bool | false | return the paths of files with a match instead of match maps |
| `count` | bool | false | return one `{file, count}` per file instead of match maps: how many of its lines have a match, as `grep -c` |
| `include`, `exclude` | string or array | none | gitignore-style globs a file must match / may not match |
| `max_depth` | int | none | how far below a directory to look (its own entries are at depth 1) |
| `max_size` | int | none | skip files larger than this many bytes |
| `hidden` | bool | false | also search names starting with `.` |
| `ignore` | bool | true | honour `.gitignore`/`.ignore` files and skip `node_modules`, `bower_components`, `__pycache__`, `venv`, `site-packages` |
| `binary` | bool | false | search files with a NUL byte in their first 8 KiB instead of skipping them |

```lambda
pn todo_report() {
    // every TODO under src, with line numbers and the line itself
    let todos = io.grep(/.src, \("TODO" ":" "\s"* "\w"+), {line: true, text: true})^
    for (t in todos) {
        print(t.file, t.line, t.text, "\n")
    }

    // which Lambda files mention a name, ignoring case
    let users = io.grep(/.src.**, "parse_options", {files: true, include: "*.ls", ignore_case: true})^
    print(len(users), "files\n")

    // how many lines of each file have a TODO, and how many lines each file
    // has at all (an empty pattern matches every line)
    let todo_lines = io.grep(/.src, "TODO", {count: true})^
    let all_lines = io.grep(/.src, "", {count: true})^

    // the TODOs that sit on Windows-style lines
    for (t in io.grep(/.src, "TODO", {line_ending: true})^) {
        if (t.line_ending == "\r\n") { print(t.file, "\n") }
    }
}
```

Matching is **line-oriented**: a match never spans a line terminator, so a pattern's `...` and a literal newline stop at the end of the line. A line ends at `"\n"` or `"\r\n"`; the `"\r"` of a pair is never part of a match or of `text`, and `line_ending` reports which terminator a line had. With `count: true` the result is one `{file, count}` per file, in path order, for the files with at least one such line, and `limit` and `limit_per_file` count lines; `count` cannot be combined with `files`, and the options that add fields to match maps do not apply to it. In a directory, files listed in ignore files, hidden entries, the dependency directories above, symbolic links and binary files are skipped, but a path given as the source is always searched. A source that does not exist raises an error (E401). An option name `io.grep` does not define is a compile-time error in a map literal at the call, and is ignored with a warning when the options arrive as a value (S17.8.1).

`io.grep` is a procedure: its result depends on the file system. It runs on `lib/grep`, a line-oriented search library on RE2 (`vibe/lib/Lib_Grep.md`).

`io.grep` only searches. Like `grep` and ripgrep, it never changes a file and has no replace option (ripgrep's `--replace` changes only what ripgrep prints). To change text in a file, read it with `input()`, apply `replace()`, and write the result back with `output()`.

##### io.exec(program, args, options?)

Runs a local program without a shell and parks the calling task while capturing
both streams (S12.1.1v3, S13.1.1v2). `program` and arguments are text or binary,
with no embedded NUL. The result is `{stdout, stderr, exit_code, timed_out,
cancelled, truncated}`. Streams are exact binary, including NUL and trailing
newlines; empty streams are `null` (S2.2.2v2). A nonzero exit is a result, not a
Lambda error. Invalid arguments/options raise errors.

Options are `cwd` (local path or raw path bytes), `env` (map of string/byte values,
with `null` removing a variable), `timeout_ms` (default 30000; zero disables the
deadline), positive `max_output_bytes` (default 16777216 per stream), and
`progress` with `progress_ms` (default 250): the callback receives `{line}`, the
most recent complete stdout line, on the calling task's own stack under the same
rate limit as `io.fetch`, and the trailing unterminated line when the process
ends; the full output is still captured in the result. If the callback raises,
the process is terminated and `io.exec` raises that error. The
child receives closed/empty standard input. Output exceeding the capture bound
is drained and marked `truncated`; it does not become a partial success silently.
Timeout terminates the process group and returns `timed_out: true`. Task
cancellation terminates it, waits for capture cleanup, then raises error 319,
`task cancelled`. No worker thread receives managed Lambda values (D6.3.3).

##### io.text_search(source, query, options?)

Full-text search over files: find the documents that contain the query's words, best first, as a database's full-text search does, but with no index to build — every call reads the files, so results are always current. `source` is what `io.grep` takes: a file, a directory, a path ending in `*` or `**`, a string naming a local path, or an array of these. A document is a file by default, or each paragraph or line of a file with `unit`.

`query` is a string in web-search syntax, and it is never an error:

| Query | Matches documents with |
|-------|------------------------|
| `full text search` | all three words |
| `"full text"` | the phrase: the words next to each other |
| `lambda or scheme` | either word |
| `-draft`, `-"to do"` | not the word or phrase |
| `pars*`, `*port`, `*port*` | a word starting with, ending with, or containing the text |
| `(lambda or scheme) jit` | grouping |

A word is a run of letters, digits and combining marks; every other character separates words, and each Chinese or Japanese character and each Hangul syllable is a word of its own, so `"检索"` and `학교` find words without spaces. Query words are split the same way, so `full-text` is the phrase `full text`. Words are compared ignoring case, by the same folding as `find` (Unicode simple case folding).

The result is an array of document maps, best first by BM25 relevance. Each has `file` (a path when the source was a path, otherwise text) and `score`; a paragraph or line adds `index` (its offset in code points from the start of the file) and `text`. Scores compare documents within one call: they depend on all the documents the call searched.

`io.text_search` takes `io.grep`'s options where they apply, with the same meaning — `line`, `byte_offset`, `line_ending`, `context`/`before`/`after`, `limit`, `limit_per_file`, `files`, `count`, `include`, `exclude`, `max_depth`, `max_size`, `hidden`, `ignore`, `binary` — except that three default to true: `ignore_case`, `word` and `text`. `limit` keeps the best documents; `files` returns the paths of files with a matching document, and `count` one `{file, count}` per such file, both in path order. Its own options:

| Option | Type | Default | Effect |
|--------|------|---------|--------|
| `unit` | `"file"`, `"paragraph"`, `"line"` | `"file"` | what a document is; a paragraph is a run of lines that are not blank |
| `rank` | `"bm25"`, `"tf"`, `false` | `"bm25"` | the order; `"tf"` ignores how rare a word is; `false` gives path order and no `score` |
| `word` | bool | true | `false` lets a plain word match any part of a word, as `*word*` |
| `unaccent` | bool | false | ignore accents: `cafe` finds `café` |
| `stopwords` | array of strings | none | words dropped from documents and queries; in a phrase they still take their place |
| `matches` | bool | false | adds `matches`, `[{value, index}]` for each word occurrence that matched (`line` and `byte_offset` added by those options) |
| `snippet` | int | 0 | adds `snippet`, the text of about this many words around the most query words, with `…` where it is cut |
| `language` | string | none | stemming; not available yet |

```lambda
pn find_docs() {
    // the ten files most about memory ownership, without drafts
    for (h in io.text_search(/.doc, "memory ownership -draft", {limit: 10})^) {
        print(h.file, " ", h.score, "\n")
    }

    // paragraphs of the design docs, with a short excerpt
    let paras = io.text_search(/.vibe, "\"line delimiter\" or \"line join\"",
                          {unit: "paragraph", line: true, snippet: 24, include: "*.md"})^
    for (p in paras) print(p.file, ":", p.line, "  ", p.snippet, "\n")
}
```

In a directory, files are selected as `io.grep` selects them. A source that does not exist raises an error (E401). `io.text_search` is a procedure: its result depends on the file system. It runs on `lib/fts`, which reuses `lib/grep`'s walk and its literal search to skip files that hold none of the query's words (`vibe/Lambda_IO_Fulltext_Search.md`). Files are searched as plain text; extracting the text of HTML, Markdown or PDF is planned.

#### lambda.io.websocket

Task-owned WebSocket IO, imported as `import ws: lambda.io.websocket`
(**D9.3.4**). These are procedures (**S12.1.1v3**); network waits park the
calling task (**S13.1.2v2**) while other tasks and windows continue running.

| Procedure | Returns | Description |
|-----------|---------|-------------|
| `ws.open(url, options?)` | connection | Connect to `ws://` or verified `wss://` and perform the HTTP Upgrade handshake |
| `ws.send(connection, data)` | `null` | Write one text or binary message; `null` sends empty text |
| `ws.receive(connection, timeout_ms?)` | `{type, data, code, was_clean}` | Wait for a complete message or peer close; timeout defaults to zero (unlimited) |
| `ws.close(handle, code?, reason?)` | `null` | Close with status 1000 by default, or close a listener; repeated close is harmless |
| `ws.listen(port, options?)` | listener | Listen on IPv4 loopback by default; explicit `bind` selects an interface; zero selects a free port, available as `listener.port` |
| `ws.accept(listener, timeout_ms?)` | connection | Accept a native or permitted browser client and complete its Upgrade handshake |

`open` options: `timeout_ms` (default 30000, range 1–3600000),
`max_message_bytes` (default 1048576, range 1–16777216), `ca_file`
(an optional certificate authority file), `protocols` (one subprotocol or an
array of distinct HTTP tokens), and `origin` (optional Origin header).
HTTP/HTTPS URL schemes are accepted as WS/WSS aliases; fragments are rejected.
An offered subprotocol requires the server to select one of the offers.
Read the selection as `connection.protocol` while the connection is open.
WSS always verifies the certificate
chain and hostname, using the host trust store unless `ca_file` is supplied.
Credentials embedded in URLs are rejected. There is no insecure TLS option.

`receive` returns `type: "text"`, `"binary"`, or `"close"`. `data` is the
message/reason; `code` is zero for messages and the peer's close status for a
close (1005 when no status was supplied). A timeout raises 406 and retains
partial input for a subsequent receive. An abnormal disconnect or invalid
frame raises 405 and closes the connection. One reader and one writer may run
concurrently; another operation in the same direction fails explicitly.
Send completion means bytes were written, not that an application persisted,
delivered or read them. Application acknowledgments remain separate.

Connections/listeners close when their acquiring task ends, matching the
current `lambda.io.mail` lifetime; block-scoped resources (**S12.4.2**) are
not implemented by this API. Explicit close finishes queued frame writes and
waits for the peer's closing handshake, bounded to five seconds. If another
task is receiving, that task completes the handshake and receives the close
event. Close reasons must be valid UTF-8 of at most 123 bytes. Cancellation wakes waits and closes
an interrupted connection. Buffers are bounded; text and close reasons are
UTF-8 validated, client frames are randomly masked, fragmented messages are
reassembled, and ping/pong is handled automatically.

Listener options are `bind` (numeric IPv4 address; default `127.0.0.1`),
`origins` (one exact Origin or an array), `protocols`
(server preference order), and `max_message_bytes` (the same default/range as
`open`, inherited by accepted connections for receiving and sending).
By default requests carrying Origin are refused;
allow a browser explicitly, for example
`ws.listen(0, {origins: ["http://localhost:8080"], protocols: ["chat.v1"]})`.
No-Origin native clients remain permitted. TLS listeners, general `serve`
Upgrade routes, application credentials and compression/extensions remain
outside this milestone. See `lambda demo chat` and
[the chat plan](../vibe/impl/Lambda_Impl_Chat.md) for the application layer.
Binding to a LAN interface or `0.0.0.0` is explicit. Bound security clients
without a broker operation cannot acquire this unbrokered listener (D11.1.2).
The [native sync peer](../lmd/package/sync/PEER.md) adds application authentication
and encrypted records for its LAN profile.

Browser document realms also expose the [WHATWG `WebSocket` API](https://websockets.spec.whatwg.org/):
`new WebSocket(url, protocols?)`, the four state constants, `url`, `readyState`,
`bufferedAmount`, `protocol`, `extensions`, `binaryType`, `send`, `close`, and
the open/message/error/close EventTarget events and handler properties.
Binary messages use Blob by default or ArrayBuffer when selected; sending
supports strings, Blob, ArrayBuffer and views with byte offsets. `close()`
queues after earlier sends and uses an empty close body when no arguments
are given. `CloseEvent` exposes readonly `wasClean`, `code`, and `reason`.
The browser adapter uses the same transport and browser-profile cookies;
native tasks perform IO, so a JavaScript entry never parks a host frame
(**D9.5.2**). This is a document API, outside the core-global allowlist
(**D9.4.1**). See the implementation plan for qualification and remaining
Fetch-policy/standards coverage; this is not a claim of full WPT conformance.

#### lambda.io.mail

IMAP and POP3 sessions and SMTP sending, as a built-in module at `lambda.io.mail` (D9.3.4). Import it with an alias: `import mail: lambda.io.mail`. An unaliased import is refused, because its `open` and `send` would shadow the built-in ones; the fully qualified spelling `lambda.io.mail.open(…)` needs no import. All four functions are procedures and park the calling task. curl connects, secures and logs in; after login the runtime speaks IMAP itself, waiting on the event loop rather than a worker thread (`vibe/Lambda_Demo_Mail.md` §2.5, §5.3).

| Function | Returns | Description |
|----------|---------|-------------|
| `mail.open(url, options)` | session | Connect, secure and log in. `imaps://` and `pop3s://` use implicit TLS; `imap://` and `pop3://` require STARTTLS |
| `mail.command(session, command, args?, options?)` | `{status, code, text, responses}` | Send one command and wait for its completion |
| `mail.idle(session, seconds)` | array | IMAP IDLE: wait up to `seconds` (1–1740) for the server to report a change |
| `mail.send(url, options, message)` | array | Send an RFC 5322 message over `smtps://` or `smtp://` (STARTTLS); returns the rejected recipients |

**Options of `open` and `send`.** `user` (required); `password` or `token` (an OAuth access token, sent as OAUTHBEARER or XOAUTH2); `pin` (a `sha256//…` public-key pin, which replaces certificate-chain checks for a self-signed local server such as Proton Mail Bridge); `timeout` in seconds (default 60, an inactivity limit); `tls` (default `true`; `false` is allowed only for a loopback server). `send` also takes `from` and `to`, the envelope sender and every recipient including Cc and Bcc. The URL names a server only (`scheme://host[:port]`); credentials never go in it.

**Commands.** `command` is the command name and any fixed atoms, such as `"UID FETCH 1:* (UID FLAGS)"`; it may not hold a line break. Each value in `args` is appended in its protocol encoding, so scripts never quote by hand: a string becomes a quoted string, or a literal when it cannot be quoted; binary becomes a literal (APPEND sends a message this way); an array becomes a parenthesised list, a symbol an atom, an int a number, and `null` becomes `NIL`. For POP3, arguments are ints or text without spaces. `options.to` names a writable directory: a literal (IMAP) or payload (POP3) over 64 KiB is streamed into a new file there, and the result holds the file's path as a string.

**Responses.** For IMAP, each untagged response is an array of tokens: atoms are symbols, numbers ints (int64 past 2^53), quoted strings strings, literals binary, `NIL` null, and lists arrays. A status response is `[status, code, text]`. `* 12 FETCH (UID 48213 RFC822.SIZE 48210)` arrives as `[12, 'FETCH', ['UID', 48213, 'RFC822.SIZE', 48210]]`. Untagged responses the server sends unprompted during a command are included in its `responses`. For POP3, `text` is the `+OK` line and `responses` holds the multi-line payload as one binary, dot-unstuffed. An empty literal or payload is `null` (S2.2.2v2).

**Errors.** A server refusal (IMAP `NO` or `BAD`, POP3 `-ERR`) raises an error whose message holds the reply, such as `io.mail.command: NO [TRYCREATE] Mailbox doesn't exist`. A failed login raises `login denied`, followed by the server's refusal when it gave one, such as `io.mail.open: login denied: NO [AUTHENTICATIONFAILED] Invalid credentials`. The refusal is the server's own text; nothing the client sent appears in it. A lost connection or timeout raises and marks the session unusable; open a new one. A session runs one command at a time; a second task calling into a busy session gets an error.

**Lifetime.** A session belongs to the task that opened it and closes when that task ends; there is no close function. Closing ends an IDLE with `DONE` and logs out on a worker thread.

```lambda
import mail: lambda.io.mail

pn unread_count(password) {
    let s = mail.open("imaps://imap.example.com", {user: "ada@example.com", password: password})^
    mail.command(s, "SELECT", ["INBOX"])^
    let found = mail.command(s, "UID SEARCH UNSEEN")^
    len(found.responses[0]) - 1
}
```

#### lambda.io.crypto and lambda.io.disk

The native local sync repository also uses two narrow modules under D9.3.4 /
D11.1.2. They expose mechanisms; repository policy remains Lambda Script.

- `lambda.io.crypto`: `key()` generates 32 random bytes; `seal(key, bytes, context)`
  returns a versioned AES-256-GCM envelope. These are procedures. Pure
  `open(key, envelope, context)` authenticates/decrypts and returns bytes or null
  for empty plaintext (S2.2.2v2); `mac(key, bytes)` returns HMAC-SHA256. Keys must
  be 32-byte binaries; payloads are bounded to 8 MiB and context to 64 KiB.
  Pure `public(seed, scheme)` derives a 65-byte uncompressed SEC1 P-256 key for
  `'ecdsa-sha2-nistp256'` or a 32-byte key for `'x25519'`.
  `sign(seed, bytes)` hashes with SHA-256 and returns deterministic RFC 6979
  P-256 signatures as 64-byte low-S `r || s`. Its 32-byte big-endian private scalar
  must satisfy `1 <= d < n`; generic `key()` output may need rejection sampling.
  `agree(seed, peer_key)` performs X25519 and rejects low-order/all-zero shared
  secrets. X25519 private/public/shared bytes follow RFC 7748. Signing uses the
  existing 8 MiB message bound. All primitives use mbedCrypto.
- `lambda.io.disk`: procedures `resolve(root)`, `inspect(root, relative)`,
  `entries(root, relative, limit)`, `capture(root, relative, limit)`,
  `install(root, relative, bytes, expected_token)`, `erase(root, relative, token)`,
  and `directory(root, relative)` reuse held-directory file anchors. Capture
  accepts a byte limit up to 64 MiB and returns bytes and observed metadata;
  null byte content represents an empty
  existing file (S2.2.4). Null install token means create-only. Existing-file
  replacement/removal requires a current token. Tokens detect substitution,
  not exclusion of all external writers. Unsupported entries/platforms and
  unbrokered use under a bound security client fail closed.

See [local repository API, formats and limits](../lmd/package/sync/LOCAL_REPOSITORY.md).
Streaming procedures keep policy in scripts (S12.1.1v3) and use the same native
IO/grant boundary (D11.1.2, D11.2.1–D11.2.4):

| Procedure | Contract |
|---|---|
| `disk.read_stream(root, relative, options, consumer)` | Calls `pn(state, bytes)` for positive binary blocks; returns `{source, state, hash}` with observed metadata and SHA256. Options: `state`, optional `token`, `block_bytes` (default 65,536, maximum 8 MiB), `max_bytes` (default 256 MiB), `offset` (default 0) and `length` (default remaining bytes). Ranges retain held-file/revision checks; SHA256 covers the selected bytes, while source metadata describes the full file. |
| `disk.write_stream(root, relative, options, producer)` | Options require `size`, 32-byte SHA256 `hash`, initial `state`, and optional `expected` observation token. Producer returns `{bytes, state, done}`; final `done:true` requires `bytes:null`. Exact length/hash precede atomic publication. Null expected token is create-only. |
| `crypto.hash_stream(options, producer)` | Same producer contract, `size` and `state`; returns `{source:null, state, hash}` without file publication. |
| `disk.spool(root, max_bytes, action)` | Calls `action(handle)` with a task-owned, scoped buffered scratch file. Returns the action result; errors discard unpublished bytes and escaped handles fail. Each published segment may contain at most `max_bytes` (1–64 GiB). |
| `disk.spool_write(handle, bytes)` | Append a positive binary block up to 16 MiB; return its byte offset. A failed write invalidates the spool. |
| `disk.spool_read(handle, offset, length)` | Read an already written range up to 16 MiB. Reads do not change append offsets or the incremental digest. |
| `disk.spool_publish(handle, suffix)` | Finalize SHA256, copy to an anchored create-only file named by its lowercase hash plus a suffix of at most 16 lowercase letters/dots, and reset the spool. Publication checks a second digest and durable file/directory barriers. Failed publication invalidates the spool; an error can report uncertain durability. |

Native streaming size bounds are 0–64 GiB. Each producer block is 1 byte–8 MiB.
Consumer/producer procedures can suspend. The native scope roots callback state,
checks cancellation, closes held files, and aborts unpublished stages on error.
Reads revalidate held and named source revisions after callbacks. Writes preserve
the existing uncertain-durability result if publication succeeds but its barrier
fails; callers must inspect before retrying. These APIs do not grant exclusive
access against external writers. Repository capture limits are separate from the
native mechanism's upper bound.

#### lambda.io.rtc and lambda.io.discovery

These trusted-host modules expose task-owned native connectivity mechanisms
(D9.3.4, D11.1.2, S12.4.4v4). Bound security clients cannot acquire unbrokered
channels or discovery resources (D11.2.1–D11.2.4).

| Procedure | Contract |
|---|---|
| `rtc.capabilities()` | `{rtc,bonjour}` build/host availability. |
| `rtc.create(options)` | Reliable ordered negotiated stream 0; options `stun` (up to four URLs), `bind` (optional native address). |
| `rtc.description(channel,role,timeout_ms)` | One local `offer` or `answer`, including gathered candidates, at most 60,000 bytes. |
| `rtc.remote(channel,sdp,role)` | Apply an explicit remote description. Authentication remains script policy. |
| `rtc.send(channel,binary)`, `rtc.receive(channel,timeout_ms)` | Bounded binary messages; receive returns `{type:"binary",data}`. |
| `rtc.status(channel)` | Open/closed/failure, queued/buffered bytes and binary-message byte counters. |
| `rtc.close(channel)` | Idempotent release; no delivery acknowledgment is implied. |
| `discovery.advertise(name,port)` | Confirm a Bonjour `_lambda-sync._tcp.local.` advertisement; return a task-owned handle. |
| `discovery.browse(timeout_ms)` | At most 64 bounded `{name,host,port}` hints. |
| `discovery.close(handle)` | Release an advertisement. |

Timeouts are 1–60,000 ms. Frames are at most 256 KiB; received queues hold at most
2 MiB / 64 messages. Native waits park tasks. Library callbacks use native data,
and task cleanup joins them before releasing state. The initial native host is
macOS, with optional pinned libdatachannel and native DNS-SD. See [setup, protocol
and qualification](../lmd/package/sync/CONNECTIVITY.md).

#### lambda.io.sqlite

Import `lambda.io.sqlite` with an alias to execute one parameterized SQLite
statement against a local database file. Outside an `open` transaction each
statement commits on success or rolls back on failure (S12.4.4v4); these calls
park while SQLite executes (D9.3.4).

| Function | Result | Behavior |
|----------|--------|----------|
| `database(path)` | target or error | Create a target for an `open` block; acquisition occurs when entering the block. |
| `existing(path)` | target or error | Create an `open` target that requires an existing file and does not create a missing database. |
| `create(path)` | target or error | Create an `open` target that publishes a new file only after a successful transaction, and never replaces an existing path. |
| `clone(source, path)` | target or error | Open a consistent, validated SQLite snapshot for a scoped transaction and publish it to a new path only on success. |
| `preimage(tx, path)` | `null` or error | Publish the unchanged image from an active clone scope to a new path before its first modifying statement. |
| `snapshot_digest(tx)` | binary or error | Hash a bounded SQLite image from an active scope before any modifying statement. |
| `execute(path_or_tx, sql, params?)` | `null` or error | Execute one statement that returns no rows. |
| `query(path_or_tx, sql, params?)` | array of rows or error | Execute one statement and return each row as an array in column order. |

`path` and `sql` are strings; `params` is an array and defaults to `[]`.
Placeholders are bound separately from SQL text. Values may be null, boolean,
finite numeric values representable by SQLite, UTF-8 text or binary; booleans
are stored as SQLite integers. Results use Lambda `int` for integers within
its exact range and `int64` for larger signed values. SQLite text must be valid
UTF-8. Positional rows preserve duplicate column names and nulls. Decimal and
datetime values need an explicit application conversion.

SQL is limited to one statement per call. Transaction-control statements,
`ATTACH`, `DETACH`, pragmas other than argument-free `foreign_key_check` and
`integrity_check`, virtual-table creation and extension loading are rejected.
The read-only `PRAGMA main.foreign_key_check` and `PRAGMA main.integrity_check`
check the transaction's database snapshot, including its own pending writes
(S12.4.4v4). Their results are subject to the same row and byte limits as other
queries.
`execute` accepts statements that expose result metadata but return
no rows, as SQLite can do for a strict-table alteration; a returned row fails
the statement and rolls it back. Input SQL is limited to 1 MiB, paths to 1,023 UTF-8 bytes, and parameters to
1,024 and 16 MiB of text/binary data. A query returns at most 100,000 rows,
1,024 columns, 1,000,000 cells and 16 MiB of text/binary data; exceeding a
limit fails and rolls back the statement. Cancellation interrupts execution
and joins the worker before rollback. Opening the database and the final
commit currently run on the caller's thread.

To execute several statements atomically, create a target and pass the handle
bound by `open` to each call. Reads see prior writes in that block. A clean
exit commits, including `return`, `break` and `continue` leaving the block;
errors, cancellation and failed return-type admission roll back. A failed SQL
call makes the transaction rollback-only even if its error is caught; the
block then rolls back and raises an error on exit (S12.4.4v4). A transaction
handle belongs to its task and becomes invalid on leaving the block. SQL calls
inside the block must use that handle, not a path. Nested `open` blocks,
document updates and explicit `commit` or `rollback` are currently rejected
within a SQLite block; SQL inside a document update block is rejected.
SQLite `file:` URIs are rejected because globally enabled URI parsing could
otherwise open a different target from the path authorized by the host. Prefix
a literal filename beginning with `file:` with `./`. `existing` also rejects
`:memory:` and opens read/write without SQLite's create flag. It is suitable
when a missing file must remain missing;
`database` and standalone calls may create a database file.
File-backed scoped transactions and standalone statements configure SQLite
with `synchronous=EXTRA`, `fullfsync=ON` and `checkpoint_fullfsync=ON` before
beginning. On macOS this asks SQLite to use `F_FULLFSYNC` for commit and
checkpoint syncs; rollback-journal mode also requests a directory sync after
journal removal. SQLite's current macOS VFS falls back to ordinary `fsync` if
`F_FULLFSYNC` fails and ignores some journal-creation directory-sync failures.
The create-only publication barrier below therefore does not apply to
subsequent edits, and power-loss durability remains unqualified. If a
file-backed commit fails and rollback cannot be confirmed, the outcome is
uncertain: reopen and inspect the database before retrying. In particular, a
journal-removal directory sync can fail after the change has committed.

When the SQLite VFS supports `SQLITE_FCNTL_HAS_MOVED`, file-backed scopes
check the open database and its original path around SQL statements, snapshots
and commit; a detected move or symlink retarget makes the scope rollback-only
and reports an error (S12.4.4v4). If rollback cannot be confirmed, inspect
both paths before retrying. Clone checks its source during capture and before
releasing the source connection. These checks are not atomic with external renames and do
not bind separate transactions to the same file. VFS implementations without
the file control retain their previous behavior. Do not move or replace a
database while it is in use.

`create` runs the transaction on a private in-memory database, then publishes
its committed image atomically through an authorized parent directory. An
error or cancellation in the block body publishes nothing. An existing destination, even
an empty file or symlink, is never replaced. A checked SQLite backup is copied
into a contiguous image before publication; the image is limited to 64 MiB.
The final backup, image copy and file publication run on the caller. On macOS,
publication requires `F_FULLFSYNC` as well as `fsync` for
the staged file and its parent; a failed barrier is not treated as success.
If publication succeeds but directory synchronization fails, the
error reports an uncertain durability outcome; inspect the destination before
retrying. Creation uses the anchored-file implementation and currently fails
closed on Windows. macOS is tested; Linux remains to be qualified. A crash or
an error that prevents verifying a stage can leave a private staging file, so
recovery and cleanup remain open work.

`clone` reads an existing SQLite database into a bounded, consistent snapshot,
including committed WAL data, then opens that snapshot as a transaction. The
snapshot is checked with SQLite integrity and foreign-key checks before the
block runs. A successful block publishes it using the same create-only rules as
`create`; errors and cancellation publish nothing. The source is opened
read-only, while the snapshot may be changed within the block. The 64 MiB limit
applies to the database image, and attachments are not included. It is the
application's responsibility to validate its own data and check uncertain
publication outcomes. The same platform and staging limitations apply.

`preimage` publishes a checked backup of the original snapshot from an active
`clone` scope to a second new path. SQLite may change physical header bytes
while making the backup. It may be called once, after read-only validation and
before any modifying statement. A failed or uncertain publication makes the scope
rollback-only. The preimage is an independent file effect: after it has been
published, it remains even if the enclosing transaction later rolls back
(S12.4.4v4, D11.2.2). A later upgrade-destination publication can also fail or
be uncertain, so inspect both paths before retrying. The snapshot size,
authorization, platform and staging limits of `create` apply.

`snapshot_digest` returns the SHA-256 digest of a bounded SQLite backup image
of `main` in the active transaction before any modifying statement. The 64 MiB
limit applies to the image. It does not consume a clone's `preimage` opportunity.
A failed call poisons the scope. Backup and hashing run on the caller thread,
with cancellation checked before and after. The checked backup propagates page
read failures and includes unrecognized tables and their data. It is a physical
image, not a canonical logical database hash: SQLite's backup API can change
header bytes, so compare a captured clone with its published, reopened image.
A match says nothing about changes after the second snapshot or about power-loss
durability (S12.4.4v4).

The initial confined-app profile has no database broker and denies acquisition
before opening a file (D11.1.2). macOS has been exercised; Windows and Linux
remain to be qualified. These primitives do not by themselves provide the
accounting app's migrations, recovery or business controls.

```lambda
import sqlite: lambda.io.sqlite

pn transfer(db, from_id, to_id, cents) {
    let target = sqlite.database(db)^
    open tx = target {
        sqlite.execute(tx, "UPDATE balance SET cents = cents - ? WHERE id = ?", [cents, from_id])^
        sqlite.execute(tx, "UPDATE balance SET cents = cents + ? WHERE id = ?", [cents, to_id])^
    }
}
```

```lambda
import sqlite: lambda.io.sqlite

pn main() {
    let db = "temp/example.sqlite"
    sqlite.execute(db, "CREATE TABLE IF NOT EXISTS notes (message TEXT NOT NULL)")^
    sqlite.execute(db, "INSERT INTO notes VALUES (?1)", ["hello"])^
    sqlite.query(db, "SELECT message FROM notes")^
}
```

#### lambda.io.rdb

`lambda.io.rdb` is an initial, read-only session surface for database explorers.
The target and its native connection are scoped to the owning task: acquisition
occurs on entry to `open`, and the connection closes on exit or cancellation
(S12.4.1v3–S12.4.3, D11.1.2). A session handle cannot be used by a child task
or after its scope exits. Nested `open` blocks and document updates inside the
session scope are currently rejected. This scope is a connection lifetime,
not a SQLite transaction under S12.4.4v4.

| Procedure | Result | Behavior |
|----------|--------|----------|
| `database(uri, driver)` | target or error | Make a target for `sqlite`, `mysql`, or `postgresql`; opening requests a read-only connection. |
| `schema(session)` | array of rows or error | Describe tables, views and their ordered columns. |
| `details(session)` | array of rows or error | Describe indexes and outgoing foreign keys. |
| `execute(session, sql, params?)` | `null` or error | Prepare one statement with positional parameters; finish the previous result first. |
| `fetch(session, count)` | `[columns, rows, done]` or error | Fetch at most `count` rows, where `count` is 1–256. |
| `finish(session)` | `null` or error | Release the current result; safe when no result is active. |
| `spool_begin(session, directory)` | `null` or error | Start a private result spool before the first fetch. |
| `spool_read(session, first, count)` | rows or error | Read a retained window by zero-based index; `count` is 0–256. |
| `spool_seal(session)` | `null` or error | Stop recording future batches while retaining the current prefix. |
| `spool_close(session)` | `null` or error | Discard the spool; safe when none exists. |
| `export_begin(session, path)` | `null` or error | Stage a new local file while a result or spool is retained; never replace an existing destination. |
| `export_write(session, content)` | `null` or error | Append one text or binary chunk of at most 16 MiB to the staged file. |
| `export_commit(session)` | `null` or error | Publish the staged file; an error can report that publication succeeded but directory sync failed. |
| `export_abort(session)` | `null` or error | Discard a staged file; safe when none exists. |

An optional spool records fetched batches before returning them. It preserves
positional values and permits backward reads after `finish`; preparing the
next statement or leaving the task-owned session closes it (S12.4.2–S12.4.3).
The supplied path names a private directory whose parent must exist. Spool files
are created and unlinked there before any rows are written. The POSIX-only
implementation limits each result to 1,000,000 rows and 256 MiB on disk, plus
an in-memory row-offset index. A failed append leaves the retained prefix
readable, reports an incomplete result, and prevents further fetching while
that spool remains open. Sealing retains the prefix while allowing a caller to
drain the rest of a cursor without growing the spool. File access requires host
authorization and is unavailable in dry-run and confined profiles without a
broker (D11.1.2). Spool reads and writes run on the owning task and can block
on storage.

Export staging is owned by the same task and scope as the session. Scope exit,
cancellation or explicit abort removes an unpublished stage. Publication
rechecks the destination and task authorization and is create-only; the file
operations currently run on the owning task and can block on storage. Export
does not itself consume or rerun a query. It is a separate host file write,
not a database write, and is unavailable in dry-run or confined profiles
without an appropriate broker (D11.1.2).

Each schema row is `[table, is_view, column, declared_type, nullable,
primary_key_position]`. The key position is zero for a non-key column and
starts at one for a key column. A table without columns has one row with a
null column and declared type. Each `details` row is either
`[table, "index", index_name, column, unique]` (one per indexed column, or a
null column when unavailable) or `[table, "foreign_key", column, referenced_table,
referenced_column]`. These reflect the metadata supplied by the driver, which
may not describe expression indexes or all composite-key relationships. Each
call reloads schema metadata. The network drivers enumerate the current MySQL
database or PostgreSQL schema.

`fetch` returns ordered `[name, type]` column descriptors and positional rows,
so duplicate names and zero-row result metadata survive. Type names are
`null`, `integer`, `float`, `string`, `decimal`, `datetime`, `json`, `boolean`,
`binary`, or `unknown`; a backend may report `unknown` for an expression.
`done` is false when another fetch may be needed, including a batch exactly at
the requested limit. Finish a result before preparing another statement or
loading schema. Closing a scope also releases its current result. PostgreSQL
executes when the first batch is fetched, so a statement error can first
appear in `fetch`. No statement is automatically retried.

Parameters are bound separately from SQL. The current common driver ABI
accepts null, boolean, signed integer, finite float, and UTF-8 text without
embedded NUL; binary parameters and embedded-NUL text are rejected rather
than truncated. MySQL sends integer, float and Boolean parameters with their
native numeric types; text parameters remain text. This distinction matters
when MySQL compares a text column with a numeric parameter. MySQL ordinarily
reports `TINYINT(1)` as a Boolean; the URI option `tinyint-as-integer=true`
instead exposes its physical integer value and integer descriptor, including
negative values. `false` selects the default behavior; other values are
rejected (RDB6). The MySQL URI option
`unsigned-bigint-as-decimal=true` similarly exposes unsigned BIGINT values as
exact decimal text and a decimal descriptor, avoiding the default signed
64-bit conversion's saturation. `false` retains the default; other values are
rejected (RDB6). Decimal, datetime and JSON result values arrive as text;
binary values remain binary. Individual batches are capped at 1,024 columns
and 16 MiB of copied text/binary values. The PostgreSQL client may allocate a
large individual value before this application-side limit is checked.

SQLite opens an existing file read-only, rejects `file:` URIs and prevents
attachment of additional databases and state-changing PRAGMAs. The network
drivers require the `rdb-drivers` Jube module; the existing host TLS bridge's
platform limitations and connection options apply (RDB11/RDB12). Use
read-only database credentials for remote connections. The initial confined
app profile has no database broker and denies acquisition (D11.1.2).
MySQL URI components use percent encoding; bracket IPv6 hosts. Invalid escapes,
embedded NULs, oversized bounded fields and invalid ports are rejected rather than
silently changing the target.
Acquisition, statement work, fetching and schema loading park the task while
native work runs. Task cancellation asks a supporting driver to interrupt a
running statement, then joins the statement and interrupt before cleanup. A
cancelled connection attempt waits for the driver call or its connection
timeout to finish. Closing the connection or unwinding an unfinished result
can still block the caller. Schema results are capped at 100,000 rows and 16 MiB of text after
loading; driver-side metadata allocation is not yet bounded by those limits.

```lambda
import rdb: lambda.io.rdb

pn main() {
    open session = (rdb.database("catalog.sqlite", "sqlite")^) {
        let columns = rdb.schema(session)^
        print(columns)
    }
}
```

#### lambda.io.secret

Passwords and tokens in the OS secret store, as a built-in module at `lambda.io.secret` (D9.3.4). Import it with an alias: `import secret: lambda.io.secret`. A value is a generic password named by a `service` and an `account`, both non-empty text. On macOS the store is the user's login Keychain. Other platforms raise `no secret store on this platform` until they gain a backend. All three functions are procedures: the OS may wait on an unlock or access prompt, so each call runs on a worker thread while the calling task parks. Values are never logged (`vibe/Lambda_Demo_Mail.md` ML6).

| Function | Returns | Description |
|----------|---------|-------------|
| `secret.get(service, account)` | string or `null` | The stored text, or `null` when there is none |
| `secret.set(service, account, value)` | `null` | Store `value` (text), replacing an earlier one |
| `secret.delete(service, account)` | bool | `true` when a value was removed, `false` when there was none |

A refused prompt or a locked store raises `access denied` with the OS's reason. A value written by an earlier build of `lambda.exe` may make macOS ask again, since the Keychain grants access per program.

```lambda
import secret: lambda.io.secret

pn password_for(user) {
    let saved = secret.get("Lambda Mail", user)^
    if (saved == null) { raise error("no password saved for " ++ user) }
    saved
}
```

#### lambda.io.loopback

One HTTP request on 127.0.0.1, as a native app receives the redirect that ends a sign-in in the system browser (RFC 8252 §7.3), as a built-in module at `lambda.io.loopback` (D9.3.4). Import it with an alias: `import loopback: lambda.io.loopback`. [`lambda.oauth`](Lambda_Packages.md) is built on it.

| Function | Returns | Description |
|----------|---------|-------------|
| `loopback.listen()` | listener | Listen on an ephemeral port of 127.0.0.1 only; `listener.port` is the port |
| `loopback.accept(listener, seconds, page)` | `{method, path, query}` | Wait up to `seconds` (1–3600) for the browser's request, answer it with `page` (HTML; `null` gives a short "you can close this window" page), and close the listener |

`query` is the request's query items in order, as `[{name, value}]`, percent-decoded. The wait parks the calling task on the event loop, so a window keeps running while a person signs in. A connection that sends no request, or asks for `/favicon.ico`, is answered or dropped and the wait goes on. A timeout raises and leaves the listener open for another `accept`. A listener closes when the task that opened it ends.

```lambda
import loopback: lambda.io.loopback

pn wait_for_redirect() {
    let listener = loopback.listen()^
    io.exec("open", ["https://auth.example/authorize?redirect_uri=http://127.0.0.1:" ++ string(listener.port)])^
    let request = loopback.accept(listener, 300, null)^
    [for (q in request.query where q.name == "code") q.value][0]
}
```

#### cmd(command, args?)

Execute a shell command and return its output as a string. The optional
second argument is **one** value: an array of arguments, or a single string.

```lambda
pn run_commands() {
    let files = cmd("ls", ["-la"])^
    let today_str = cmd("date", ["+%Y-%m-%d"])^
    cmd("git", ["commit", "-m", "Update files"])^
}
```

#### clock()

Returns the current value of a monotonic clock as a `float` in seconds. Useful for measuring elapsed time in benchmarks and performance profiling. The returned value has nanosecond precision and is not related to wall-clock time.

```lambda
pn benchmark() {
    var t0 = clock()
    // ... work to measure ...
    var t1 = clock()
    var elapsed_ms = (t1 - t0) * 1000.0
    print("Elapsed: " + string(elapsed_ms) + " ms")
}
```

---

## Concurrency Functions

The task built-ins — `start`, `wait`, `select`, `send`, `receive`, `sleep`, `self`, `cancel`, `io.read` and `toPromise` — are available only inside a `pn`. Their signatures, results and error codes are listed in [Lambda_Concurrency.md § Function Reference](Lambda_Concurrency.md#function-reference), with the model they belong to.

---

## Error Handling

Functions for creating and handling errors.

| Function | Description | Example | Result |
|----------|-------------|---------|--------|
| `error(msg)` | Create error value (code 318) | `error("Invalid input")` | Error |
| `error(msg, source)` | Create an error wrapping another | `error("load failed", inner)` | Error |
| `error({code, message})` | Create an error from a parameter map | `error({code: 304, message: "dz"})` | Error |

```lambda
// Create an error value
let e = error("Something went wrong");
[e is error, e.code, e.message]     // [true, 318, "Something went wrong"]

// Error values flow as data
fn safe_div(x, y) => if (x == 0) error("Division by zero") else (y / x)

pn main() {                  // print is a pn: only a pn may call it
    let result = safe_div(0, 1)
    if (result is error) {
        print("Error occurred")
    }
}
```

---

## Also Available

These registered functions are callable today but have no detailed section
yet; their signatures come from the system-function registry
(`lambda/runtime/sys_func_registry.c`). Treat them as **experimental**.

| Area | Functions |
|------|-----------|
| Complex numbers | `complex(re, im)`, `real(z)`, `imag(z)`, `conj(z)` — `complex(1, 2) + 1` is `2+2j` |
| Array shape | `shape(a)`, `reshape(a, shape)`, `transpose(a)`, `flatten(a)`, `ravel(a)`, `matmul(a, b)`, `concat(a, b)`, `stack(a, b)`, `subview(a, start, end)`, `is_view(a)`, `ndim(a)` |
| In-place mutation (`pn`) | `push(arr, value)`, `splice(arr, start, count)` |
| Image processing | `load(path_or_bytes)`, `save(img, path)`, `image_process(img, options)`, `as_float`, `as_ubyte`, `invert`, `gamma`, `threshold`, `grayscale`, `flip`, `rot90`, `crop(img, rows, columns)`, `resize(img, height, width)`, `rotate`, `affine_warp`, `convolve`, `blur`, `erode`, `dilate`, `median_filter`, `maxpool`, `avgpool`, `histogram`, `otsu`, `label` |
| Reactive UI | `apply(target, options?)`, `emit(event, payload)` — see [Reactive_UI.md](Reactive_UI.md) |
| Editor bridge | `undo()`, `redo()`, `edit_commit(description?)` |
| HTTP server (`pn`, untested) | `io.http_create_server(config)`, `io.http_listen(server, port)`, `io.http_route(server, method, path, handler)`, `io.http_use(server, middleware)`, `io.http_static(server, url_path, dir)`, `io.http_stop(server)` |

---

### Image snapshots and native canvas upload

`image_process(image, options)^` is a pure, fused evaluator for `(H,W,4)` ubyte
RGBA images, returning a fresh array without modifying the source (**S1.4**).
It applies quarter turns/flips, straightening, normalized crop, RGB adjustments,
a color matrix, vignette/soft focus/sharpening, and optional bilinear resizing.
Resampling and neighborhood filtering use premultiplied color; the returned
array uses straight alpha. Quantization happens at the final RGBA8 boundary.

Options default to neutral processing. Supported fields are `turns` (0–3),
`flip_x`, `flip_y`, `angle` (−15–15 degrees), `crop` (`left,top,right,bottom`
fractions), `exposure`, `brightness`, `contrast`, `saturation`, `temperature`,
`gamma`, `black`, `white`, `output_black`, `output_white`, `curves`,
`shadows`, `highlights`, `intensity`, `vignette`,
`softness`, `sharpen`, and `output_width`/`output_height`. Both output dimensions
are zero or both positive. `matrix` is a flat array of 12 finite coefficients:
three `[R,G,B,offset]` rows, blended with adjusted RGB by `intensity`.
After the matrix, `curves` applies a master `rgb` curve followed by separate
`r`/`g`/`b` curves. Omitted channels are identity. Each channel is an array of
2–32 normalized `[input,output]` pairs: finite values in [0,1], strictly increasing
inputs starting at 0 and ending at 1. Evaluation uses exact linear segments,
including nonmonotone outputs. `output_black`/`output_white` then map RGB into
that output interval (defaults 0/1, finite ordered endpoints in [0,1]). These
tone operations preserve alpha. Input `black`/`white` precede gamma, with
black in [0,0.95], white in [0.05,1], black < white, and gamma in [0.2,3].
`compare:true` skips color/effects, and `uncropped:true` skips crop/output resize.
The Photo demo supplies preset matrices from one shared coefficient catalog.

Inputs and outputs are limited to 16 megapixels; requested dimensions are at
most 16384 each, and evaluator row storage has a 16 MiB per-row admission bound.
Invalid types, bounds, non-finite parameters or allocations return an error.
The existing `as_float()` conversion still produces float64.

`blur(image, kernel_size)` preserves its float64 output and edge replication.
Finite, safely summable inputs use running sums; non-finite/overflow-risk inputs
retain the local stencil evaluation so values do not contaminate distant windows.

`load(string_path)` and `load(binary_bytes)` decode PNG, JPEG, GIF, WebP,
AVIF, BMP, TIFF, and ICO into an `(H,W,4)` ubyte RGBA array. Plain calls retain
raw orientation. Content determines the format, including for paths with a
misleading extension. The request form accepts a path or binary in `data`:

```lambda
let bytes = input("photo.jpg", 'binary')^
let image = load({data:bytes, max_pixels:16000000, normalize_orientation:true})^
let preview = load({data:bytes, thumbnail:{width:256, height:256}})^
```

`thumbnail:256` abbreviates a square bounding box. Thumbnails preserve aspect
ratio, never enlarge, and normalize orientation by default. Explicit
`normalize_orientation:false` retains encoded orientation. `max_pixels` is a
positive **source** pixel limit, checked even when the output is small.
`page_index` selects a TIFF page and `frame_index` selects a composited GIF
frame; both are zero-based. Unknown options return errors (**S17.8.1**).

`allow_full_decode:false` requires a verified thumbnail path avoiding
source-size pixels or planes. JPEG baseline scaling, opaque lossy WebP scaling,
PNG row reduction, TIFF strips/tiles or compatible reduced SubIFDs, and ICO
resolution selection can provide such paths. AVIF, BMP, Adam7 PNG, progressive
JPEG, and lossless/alpha WebP can require full-size storage; these cases report
`fast_path_unavailable` when strict mode rules out their fallback. Native
statuses and codec messages appear in the rich image error (**S7.4.4**).
Allocation exhaustion remains a system fault (**S7.4.3**).

`save(image, path)` retains PNG output regardless of the filename suffix.
Use a destination map to choose PNG, JPEG, WebP, BMP, TIFF, or ICO:

```lambda
save(image, {path:"preview.webp", format:'webp', quality:85, lossless:false})^
save(image, {path:"preview.jpg", format:'jpeg', quality:90, background:[255,255,255]})^
```

`quality` is 0–100; `lossless` selects the WebP mode. PNG, BMP, TIFF,
and ICO use their declared lossless subsets; JPEG uses its quality setting.
JPEG/BMP output with nonopaque alpha requires an explicit RGB byte background.
AVIF is read-only; saving AVIF reports `codec_unavailable`. GIF encoding,
animated WebP/AVIF, HDR tone mapping, CMYK JPEG conversion, and
ICC color conversion are outside this implementation. Decoding preserves
supported SDR samples, with high-depth input reduced to RGBA8. TIFF writing is
single-page DEFLATE; ICO writing uses one PNG entry.
TIFF reading retains uncompressed, Deflate, LZW, PackBits, CCITT Fax, and
ordinary 8-bit JPEG compression. JPEG12-in-TIFF reports `unsupported_feature`;
PixarLog, LogLuv, NeXT, and ThunderScan compression are excluded from the
bundled build. JPEG12 is used by specialist GeoTIFF workflows; the current
RGBA8 image pipeline does not decode it.

File acquisition and atomic output publication remain in `lambda-io`
(**D9.1.2**, **D9.1.3**); the byte codec core has no Radiant dependency.

In a Radiant event handler, `dom.set_canvas_pixels(canvas,image)^` synchronously
copies a rank-three ubyte RGBA array into a document-owned retained canvas.
Strided arrays are accepted. The bitmap dimensions become the array width and
height; CSS controls its displayed size. Upload replaces the pixels, preserves
straight-alpha array data, and premultiplies the native surface. Uploads are
limited to 4096 pixels per dimension and 4,194,304 pixels, and reject an existing
WebGL context. No borrowed array pointer survives the call (**D5.5.2**).
The [Photo Studio demo](../test/demo/photo/README.md) uses this bridge.

`dom.set_canvas_pixels_rect(canvas,pixels,[x0,y0,x1,y1])^` writes an `(h, w, 4)`
ubyte array into the existing bitmap at that rectangle, whose width and height
must be the array's, and leaves every other pixel as it was. It does not resize
the bitmap, and it rejects a rectangle outside it. When the canvas is drawn
without a transform or a filter, only the area the rectangle covers is repainted;
otherwise the canvas repaints as after a whole upload. Painting uses it to present
only the pixels a stroke changed.

`dom.pointer_samples(evt)` returns the pen or mouse samples behind a pointer event
as one `f32` array of shape `(N, 7)`. Each row is `x, y, pressure, tilt_x, tilt_y,
twist, time`, the stroke sample layout of [`lambda.paint`](Lambda_Packages.md#30-paint--painting-with-brushes).
`x` and `y` are viewport CSS pixels like `clientX`, and `time` is seconds on the
clock of `evt.timeStamp`. A `pointermove` gives every sample since the previous
move, oldest first, with the event itself last; a press or release gives one row.
Another event with a pointer position gives its own point, and any other event
gives an empty `(0, 7)` array. Pointer events also carry the W3C fields
`pointerType`, `pressure`, `tangentialPressure`, `tiltX`, `tiltY` and `twist`.
On macOS a tablet pen reports them; a mouse reports pressure 0.5 while a button
is down and 0 otherwise.

`radiant.image_job(owner, request)^` also accepts `channel:"thumbnail"` for
asynchronous file decoding. Import `radiant`, then submit
`{action:"start", channel:"thumbnail", path:"photo.jpg", width:76, height:68}`.
Width and height are CSS bounds; the document's device scale converts them to
physical thumbnail bounds. Poll with `{action:"poll", channel:"thumbnail", token}`:
`null` means pending; a completion reports `success`, `cache_hit`, an
`error:{status,message}` record, and, on success, RGBA `pixels`, `width`, `height`
and cache metrics. Upload pixels with the canvas bridge above. Native jobs retain
copied paths and native buffers, never borrowed GC pointers (**D5.5.2**).

An optional nonnegative integer `canvas_bytes` reports the consumer's retained
canvas pixels. The cache's 32 MiB pixel budget reserves those bytes and the
pending output bounds before caching decoded pixels. This budget is separate
from the decoder's source/scratch admission limits and transient result arrays.

Each channel keeps only its latest request. `action:"cancel"` discards that
request; `action:"invalidate"` on the thumbnail channel also clears its
document-owned 32 MiB / 128-entry LRU cache. Cache revisions include subsecond
modification time and file identity. Thumbnail loading normalizes orientation,
uses GIF frame/TIFF page zero and permits budgeted full-decode fallback. Paths
use the shared IO adapter (**D9.1.2**). The existing `preview` and `export`
channels continue to process pixel-array input. See the
[Finder demo](../test/demo/finder/README.md) for a viewport-driven consumer.

## Quick Reference Table

### Type Functions
| Function | Args | Description |
|----------|------|-------------|
| `len` | 1 | Get length |
| `content` | 1 | Element content items (read-only view) |
| `type` | 1 | Get type |
| `int` | 1 | Convert to int |
| `i8` … `u64` | 1 | Convert to a sized integer (`i64` is the widening constructor) |
| `f16`, `f32` | 1 | Convert to a sized float |
| `float` | 1 | Convert to float |
| `decimal` | 1 | Convert to decimal |
| `string` | 1 | Convert to string |
| `symbol` | 1-2 | Convert to symbol; `symbol(name, url)` is namespaced |
| `binary` | 1 | Convert to binary |
| `binary_decode` | 2 | Read immutable bytes using a physical binary schema (S11.5) |
| `count` | 1 | Size of the run a query answered with |
| `name` | 1 | Name of an element, function or type |

### Math Functions
| Function | Args | Description |
|----------|------|-------------|
| `abs` | 1 | Absolute value |
| `round` | 1 | Round to nearest |
| `floor` | 1 | Round down |
| `ceil` | 1 | Round up |
| `sign` | 1 | Sign (-1, 0, 1) |
| `trunc` | 1 | Truncate toward zero |
| `math.sqrt` | 1 | Square root |
| `math.cbrt` | 1 | Cube root |
| `math.hypot` | 2 | Hypotenuse √(x²+y²) |
| `math.pow` | 2 | Power (b^e) |
| `math.log` | 1 | Natural log |
| `math.log2` | 1 | Base-2 log |
| `math.log10` | 1 | Base-10 log |
| `math.log1p` | 1 | log(1 + x) |
| `math.exp` | 1 | Exponential (e^x) |
| `math.exp2` | 1 | Base-2 exponential |
| `math.expm1` | 1 | exp(x) - 1 |
| `math.sin` | 1 | Sine |
| `math.cos` | 1 | Cosine |
| `math.tan` | 1 | Tangent |
| `math.asin` | 1 | Inverse sine |
| `math.acos` | 1 | Inverse cosine |
| `math.atan` | 1 | Inverse tangent |
| `math.atan2` | 2 | Two-arg arctan |
| `math.sinh` | 1 | Hyperbolic sine |
| `math.cosh` | 1 | Hyperbolic cosine |
| `math.tanh` | 1 | Hyperbolic tangent |
| `math.asinh` | 1 | Inverse hyp. sine |
| `math.acosh` | 1 | Inverse hyp. cosine |
| `math.atanh` | 1 | Inverse hyp. tangent |
| `math.erf` / `math.erfc` | 1 | Gaussian error function / accurate complementary tail |
| `math.fft` / `math.ifft` | 1 | Complex forward / normalized inverse Fourier transform |
| `math.rfft` | 1 | Real-input Fourier half spectrum |
| `math.irfft` | 2 | Real inverse transform with explicit original length |
| `math.solve` / `math.lstsq` | 2 | Square solve / full-column-rank least squares |
| `math.orient2d` | 3 | Exact 2D orientation sign after binary64 conversion |
| `math.orient3d` / `math.incircle` | 4 | Exact 3D orientation / oriented incircle sign |
| `math.wfc` | 4 | Exact WFC batch solver over numeric weights and adjacency masks |
| `math.pi` | - | Pi (π) constant |
| `math.e` | - | Euler's number constant |
| `math.max_int` | - | Maximum compact `int` constant |

### Aggregation Functions (Global)
| Function | Args | Description |
|----------|------|-------------|
| `min` | 1-2 | Minimum |
| `max` | 1-2 | Maximum |
| `argmin` | 1 | Index of min |
| `argmax` | 1 | Index of max |
| `sum` | 1-2 | Sum (optional axis for nested arrays) |
| `avg` | 1-2 | Average (optional axis, or `true` to skip nulls) |

### Statistical Functions (math Module)
| Function | Args | Description |
|----------|------|-------------|
| `math.mean` | 1 | Mean |
| `math.median` | 1 | Median |
| `math.variance` | 1 | Variance |
| `math.deviation` | 1 | Std deviation |
| `math.quantile` | 2 | Quantile |
| `math.prod` | 1 | Product |
| `math.cumsum` | 1 | Cumulative sum |
| `math.cumprod` | 1 | Cumulative product |
| `math.dot` | 2 | Dot product |
| `math.norm` | 1 | Euclidean norm |
| `math.random` | 1 | `[value, new_seed]` from an integer seed |

### String Functions
| Function | Args | Description |
|----------|------|-------------|
| `contains` | 2 | Check if string contains substring |
| `starts_with` | 2 | Check if string starts with prefix |
| `ends_with` | 2 | Check if string ends with suffix |
| `index_of` | 2 | Index of first substring occurrence (`null` if absent) |
| `last_index_of` | 2 | Index of last substring occurrence (`null` if absent) |
| `trim` | 1 | Remove leading/trailing whitespace |
| `trim_start` | 1 | Remove leading whitespace |
| `trim_end` | 1 | Remove trailing whitespace |
| `upper` | 1 | Convert to uppercase |
| `lower` | 1 | Convert to lowercase |
| `replace` | 3 | Replace pattern/substring in string |
| `split` | 2-3 | Split string by pattern/substring |
| `join` | 2 | Join list of strings with separator |
| `find` | 2 | Find all pattern/substring matches |
| `ord` | 1 | Unicode code point of first character (`null` if absent) |
| `chr` | 1 | Character from Unicode code point (`""` if absent/invalid) |
| `normalize` | 1-2 | Unicode-normalize a string (optional form) |
| `url_resolve` | 2 | Resolve relative URL against base |
| `url_encode` | 1 | Percent-encode text (RFC 3986) |
| `hash` | 2 | SHA-256/384/512 digest as binary |
| `verify_signature` | 4 | RSA-PSS/SHA-256 or P-256/SHA-256 public-key signature verification |
| `uuid` | 0 | Random version 4 UUID (proc) |

### Collection Functions
| Function | Args | Description |
|----------|------|-------------|
| `contains` | 2 | Check element membership |
| `index_of` | 2 | Index of first matching element (`null` if absent) |
| `last_index_of` | 2 | Index of last matching element (`null` if absent) |
| `slice` | 2 or 3 | Extract slice; 2-arg form slices to end |
| `all` | 1 | All truthy |
| `any` | 1 | Any truthy |
| `reverse` | 1 | Reverse order |
| `sort` | 1-2 | Sort (dir, key fn, or options map) |
| `unique` | 1+ | Unique elements; with several operands, their union |
| `intersect` | 2+ | Items of the first held by every other |
| `except` | 2 | Items of the first not held by the second |
| `take` | 2 | Take first n |
| `drop` | 2 | Drop first n |
| `zip` | 2 | Zip vectors |
| `fill` | 2 | Fill vector |
| `range` | 3 | Range with step |
| `reduce` | 2 | Reduce with binary fn |
| `clip` | 3 | Clamp items into a range |

### Date/Time Functions
| Function | Args | Description |
|----------|------|-------------|
| `datetime` | 0-1 | Date and time (string or Unix milliseconds) |
| `date` | 0, 1 or 3 | Today, extract date, or `date(y, m, d)` |
| `time` | 0, 1 or 3 | Now, extract time, or `time(h, m, s)` |
| `today` | 0 | Current date (proc) |
| `now` | 0 | Current time (proc) |
| `justnow` | 0 | Time only |

### I/O Functions (Input/Parsing)
| Function | Args | Description |
|----------|------|-------------|
| `input` | 1-2 | Parse file/URL; raises `T^` on failure |
| `parse` | 1-3 | Parse string content (a format, or a grammar and rule) |
| `exists` | 1 | Check if target exists |
| `format` | 1-2 | Format data as string |

### I/O Functions (Procedural)
| Function | Args | Description |
|----------|------|-------------|
| `print` | 0+ | Print values to console |
| `output` | 2-3 | Write to file/URL |
| `io.create_file` | 2 | Atomically publish a new local file without replacement |
| `io.copy` | 2 | Copy a file |
| `io.move` | 2 | Move file/directory |
| `io.delete` | 1 | Delete file/directory |
| `io.mkdir` | 1 | Create directory |
| `io.touch` | 1 | Create/update file |
| `io.symlink` | 2 | Create symbolic link |
| `io.chmod` | 2 | Change permissions |
| `io.rename` | 2 | Rename file/directory |
| `io.read` | 1 | Asynchronously read a local file (proc) |
| `io.exec` | 2-3 | Capture a local process with argument arrays (proc) |
| `io.fetch` | 1-2 | HTTP request or local read, parking the task; response map (`fetch` is the bare spelling) |
| `cmd` | 1-2 | Shell command; arguments as one array |
| `clock` | 0 | Monotonic clock (seconds) |

### Concurrency Functions
| Function | Args | Description |
|----------|------|-------------|
| `start` | pn call | Start a scoped child task |
| `send` | 2 | Send to a bounded FIFO mailbox |
| `receive` | 0 | Receive the oldest mailbox item |
| `wait` | 1-2 | Wait for a task or JS Promise |
| `select` | 1+ | Wait for the first completed handle |
| `sleep` | 1 | Park for milliseconds |
| `self` | 0 | Current task handle |
| `cancel` | 1 | Request task cancellation |
| `toPromise` | 1 | Convert a handle to a JS Promise |

### Other Functions
| Function | Args | Description |
|----------|------|-------------|
| `error` | 1-2 | Create error, optionally wrapping a source error |
| `varg` | 0-1 | Variadic args |
| `call` | 2 | Apply `f` to an array of arguments |
