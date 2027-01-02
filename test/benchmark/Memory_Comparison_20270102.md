# Lambda time and peak memory vs Node.js and C2MIR

## Geometric means

Each workload has equal weight. The geometric mean of peak resident set size (RSS) uses one peak per workload, taking the median across successful repetitions. Each peak includes startup, compilation, execution and verification.

This run used one process per workload and mode. Small differences may vary across runs.

Peak RSS is compared with Node.js and C2MIR. Each baseline is **1.00x** in its own column. Ratios are geometric means of engine / baseline on workloads measured by both. Lower / matched counts peaks strictly below that baseline.

Execution and wall times use Node.js as the baseline. Lambda and LambdaJS report execution time for compiled runs and wall time for default runs. A fraction after a time ratio shows partial coverage. Only positive timings contribute.

| Engine | Exec / Node.js | Wall / Node.js | RSS rows | Peak RSS geo mean | RSS / Node.js | Δ vs Node.js | Lower / matched (Node.js) | RSS / C2MIR | Δ vs C2MIR | Lower / matched (C2MIR) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Lambda untyped JIT | 0.55x | — | 72 | 28.6 MiB | 0.56x | -43.9% | 58/72 | 1.13x | +12.5% | 33/72 |
| Lambda typed JIT | 0.39x (71/72) | — | 72 | 23.1 MiB | 0.45x | -54.7% | 66/72 | 0.91x | -9.1% | 45/72 |
| Lambda untyped AUTO | — | 0.94x | 72 | 30.1 MiB | 0.59x | -41.0% | 55/72 | 1.18x | +18.3% | 37/72 |
| Lambda typed AUTO | — | 0.75x | 72 | 26.9 MiB | 0.53x | -47.3% | 62/72 | 1.06x | +5.8% | 41/72 |
| C2MIR | 0.21x | 1.10x | 72 | 25.4 MiB | 0.50x | -50.2% | 70/72 | 1.00x | — | — |
| LambdaJS MIR | 3.86x | — | 72 | 43.7 MiB | 0.86x | -14.4% | 46/72 | 1.72x | +71.8% | 30/72 |
| LambdaJS default (AUTO) | — | 4.46x | 72 | 52.1 MiB | 1.02x | +2.1% | 41/72 | 2.05x | +104.8% | 11/72 |
| Node.js | 1.00x | 1.00x | 72 | 51.0 MiB | 1.00x | — | — | 2.01x | +100.6% | 2/72 |

## Run details

- **Date:** 2027-01-02
- **Platform:** Darwin arm64
- **Lambda commit:** `2ef74872b8ee6fee25f09aa746007d2edce5d566`
- **Lambda binary** `./lambda.exe` (SHA-256 `6fa66d49684dd280b77052cc969f5211cbb409bea0ba2826bdc2c6b84ead9e61`)
- **Instrumentation check:** passed
- **Node.js:** v22.13.0
- **Julia microbenchmark suite:** every language uses one complete warmup, then one measured workload; formatted-output timing includes synchronous null-sink writes.
- **QuickJS:** 2026-06-04
- **Original measurements:** 1 run(s) per benchmark, median of self-reported `__TIMING__` milliseconds, timeout 120s per run
- **Added measurements:** The release includes the working-tree changes to generator layouts, MIR generation and macOS stack reclamation on top of the recorded commit. Each jq row has a 600 s timeout. C2MIR includes text/spelling. It times checking the document after dictionary setup. The release retains recently reused generator stacks under a bounded budget.
- **Added measurements:** Typed Lambda JIT reported zero elapsed time for `r7rs/sumfp`. Time ratios for that mode use 71 positive pairs. The memory ratios use all 72 pairs.
- **Added measurements:** The four auxiliary λ-VM launches failed before execution with the [known jq_vm.ls diagnostics](../../vibe/impl/Lambda_Benchmark_Result56_Prettier_Jq.md#validation-and-separate-coverage-issue). The C ports and regular typed Lambda queries run independently.
- **Range notation:** repeated-run timing cells are `median [minimum–maximum]`; single-run cells show the one measured value; the complete ordered sample set is retained in the result JSON's status detail.
- **Engines in this report:** MIR (untyped), MIR (typed), C2MIR, LambdaJS, Node.js
- **Results source:** `test/benchmark/memory_comparison_20270102.json`
- **MIR columns:** untyped and typed; `*` means the typed column reuses the untyped result because no typed source exists

JetStream JavaScript-engine wrappers run each benchmark's own `Benchmark.runIteration()` workload — the loop count is read from the file itself (nbody/cube3d/raytrace3d 8, richards/splay 50, crypto_sha1 25, deltablue 20, navier_stokes 15, hashmap 1). Each Lambda `.ls` port implements exactly one `runIteration()`, so every engine times the same work. A previous revision hard-coded 8 repeats for every file, which made the JS engines run 8/50 of Lambda's work on richards and splay, and 8x too much on the former single-frame Navier workload and hashmap. Navier now times all 15 frames and checks checksum 77; older snapshots that timed one JS frame require a fresh measurement for comparison.

C2MIR and Go are native statically typed ports of the same workloads, present as a reference bound rather than as Lambda execution paths. The C2MIR column is **not** the retired `lambda --c2mir` transpiler: it is the C port run through MIR's own C frontend (`lambda/mir/c2m`), so its emitted MIR can be read side by side with Lambda's. Both native columns report workload-only `__TIMING__` milliseconds like every other engine — the C ports are compiled alongside `test/benchmark/c2mir/bench_timer_main.c` under `-Dmain=`, keeping c2m's own parse and JIT time outside the measurement, and the Go ports time the body inside `bench.Run`, excluding Go process startup. Each port asserts the same expected result as the `.ls` it mirrors. C2MIR coverage is partial by design (see `C2MIR_COVERAGE.md`); rows marked `not_recorded` are duplicate benchmark names whose canonical row lives in another suite.

---

## Part 1 — Execution time (self-reported)

Each engine's own `__TIMING__` figure: the timed workload only, with process startup and prior build steps excluded. Runtime compilation performed during the workload is included. This is the historical series, comparable back through Result18, the MIR columns pin `LAMBDA_EXEC_BACKEND=jit`, and LambdaJS pins `JS_EXEC_BACKEND=mir`.

### Summary

| Suite | Total | Timed MIR (untyped) | Timed MIR (typed) | Timed C2MIR | Timed LambdaJS | Timed Node.js | MIR (untyped)/Node geo | MIR (typed)/Node geo | C2MIR/Node geo | LambdaJS/Node geo |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| R7RS | 10 | 10 | 9 | 10 | 10 | 10 | 0.11x | 0.15x | 0.18x | 0.72x |
| AWFY | 14 | 14 | 14 | 14 | 14 | 14 | 0.80x | 0.40x | 0.13x | 24.8x |
| BENG | 8 | 8 | 8 | 8 | 8 | 8 | 0.16x | 0.13x | 0.10x | 3.18x |
| KOSTYA | 7 | 7 | 7 | 7 | 7 | 7 | 0.50x | 0.32x | 0.21x | 0.66x |
| LARCENY | 11 | 11 | 11 | 11 | 11 | 11 | 0.45x | 0.34x | 0.32x | 1.53x |
| Julia microbenchmarks | 4 | 4 | 4 | 4 | 4 | 4 | 1.39x | 0.81x | 0.32x | 2.03x |
| JetStream | 6 | 6 | 6 | 6 | 6 | 6 | 2.23x | 1.08x | 0.21x | 9.83x |
| Text | 12 | 12 | 12 | 12 | 12 | 12 | 1.39x | 0.91x | 0.43x | 10.3x |
| **Overall** | 72 | 72 | 71 | 72 | 72 | 72 | 0.55x | 0.39x | 0.21x | 3.86x |

### Population Accounting

The historical subset contains only suite/benchmark pairs recorded in `benchmark_results_v38.json`. Newer workloads appear only in the complete suite. Compare geomeans using the same row set and successful coverage.

| Population | Rows | MIR (typed)/Node geo | MIR (untyped)/Node geo | MIR (typed)/C2MIR geo | C2MIR matched rows |
|---|---:|---:|---:|---:|---:|
| shared with Result38 | 63 | 0.37x | 0.52x | 1.81x | 62 |
| complete current suite | 72 | 0.39x | 0.55x | 1.78x | 71 |

> The benchmark runner keeps one canonical row for each known duplicate workload, so no reporting deduplication is required.
> Ratio < 1.0 means the engine is faster than Node.js on matched timed rows; ratio > 1.0 means Node.js is faster.

---

## Historical Comparison

### LambdaJS jq peak memory

The first release used `5145dc5b01db` and the tuned release used `6fa66d49684d`. Both ran the full, unchanged queries with checksum validation. Each cell represents one launch. Timing differences are indicative.

Ratios compare the tuned peak with each reference in this run. Wall time includes startup and query compilation. See the [runtime analysis](../../vibe/impl/Lambda_Benchmark_Result56_JS_Analysis.md#jq-peak-memory-follow-up).

**LambdaJS MIR**

| Workload | Before MiB | After MiB | Peak Δ | RSS / Node.js | RSS / C2MIR | Before wall s | After wall s | Wall Δ |
|---|---|---|---|---|---|---|---|---|
| jq_mix | 9,384.3 | 3,035.2 | -67.7% | 3.53x | 20.12x | 141.08 | 120.71 | -14.4% |
| jq_records | 3,453.1 | 1,074.8 | -68.9% | 9.38x | 9.20x | 46.33 | 40.80 | -11.9% |
| jq_bf | 3,443.5 | 772.6 | -77.6% | 6.58x | 6.80x | 121.25 | 112.72 | -7.0% |
| jq_tree | 5,350.1 | 1,483.1 | -72.3% | 4.78x | 9.57x | 170.96 | 163.39 | -4.4% |
| **Geometric mean** | 4,943.0 | 1,390.5 | -71.9% | 5.68x | 10.48x | 107.89 | 97.59 | -9.5% |

**LambdaJS AUTO**

| Workload | Before MiB | After MiB | Peak Δ | RSS / Node.js | RSS / C2MIR | Before wall s | After wall s | Wall Δ |
|---|---|---|---|---|---|---|---|---|
| jq_mix | 9,457.0 | 3,298.5 | -65.1% | 3.84x | 21.86x | 164.56 | 129.99 | -21.0% |
| jq_records | 7,036.7 | 762.4 | -89.2% | 6.65x | 6.53x | 50.29 | 49.64 | -1.3% |
| jq_bf | 9,326.6 | 272.9 | -97.1% | 2.32x | 2.40x | 154.12 | 143.60 | -6.8% |
| jq_tree | 9,279.2 | 1,858.9 | -80.0% | 5.99x | 12.00x | 209.70 | 202.63 | -3.4% |
| **Geometric mean** | 8,711.4 | 1,062.8 | -87.8% | 4.34x | 8.01x | 127.88 | 117.06 | -8.5% |

### LambdaJS jq_mix execution time

The script timed all seven rounds and checked result `98172625`. Each release ran once per mode. The original release predates the memory changes. The intermediate release (`dec3d25c4f42`) reclaimed cold stack pages on macOS. The current release also retains a bounded set of stacks that resume and yield again.

The MIR peak increase varied across launches. In a separate reverse-order repeat, the intermediate release ran in 156.74 s at 2,186 MiB and the current release ran in 121.36 s at 2,124 MiB. Both passed. This repeat is excluded from the suite aggregates.

| Mode | Original s | Intermediate s | Current s | Δ vs intermediate | Δ vs original | Intermediate MiB | Current MiB |
|---|---|---|---|---|---|---|---|
| MIR | 134.47 | 156.87 | 119.12 | -24.1% | -11.4% | 2,163.4 | 3,035.2 |
| AUTO | 164.08 | 210.11 | 129.49 | -38.4% | -21.1% | 3,319.8 | 3,298.5 |

---

## Distance to the Static Ceiling

These ratios divide MIR (typed) execution time by the corresponding native port's execution time. C2MIR shares the MIR code generator with Lambda. Differences can also reflect data structures, runtime operations and workload implementations. Only positive timings on both sides enter the geometric mean.

- **MIR (typed) / C2MIR geomean:** 1.78x over 71 of 72 rows

**Widest gaps vs C2MIR**

| Benchmark | MIR (typed) | C2MIR | MIR (typed)/C2MIR |
|---|---:|---:|---:|
| text/spelling | 486.0 | 0.197 | 2466x |
| text/microdiff | 44.9 | 2.22 | 20.2x |
| awfy/deltablue | 15.5 | 1.08 | 14.4x |
| kostya/base64 | 6.03 | 0.474 | 12.7x |
| awfy/cd | 147.9 | 13.3 | 11.1x |
| jetstream/crypto_sha1 | 22.0 | 2.40 | 9.16x |
| jetstream/cube3d | 3.32 | 0.391 | 8.49x |
| jetstream/splay | 190.9 | 23.2 | 8.21x |
| beng/pidigits | 0.337 | 0.043 | 7.84x |
| awfy/havlak | 417.4 | 55.7 | 7.49x |
| text/prettier_ast | 231.5 | 34.4 | 6.74x |
| julia/parse_integers | 12.4 | 1.96 | 6.35x |

---

### Notable Results

- Missing timings: **0** cells

#### Largest LambdaJS / Node.js Ratios

| Benchmark | LambdaJS | Node.js | Ratio |
|---|---:|---:|---:|
| awfy/json | 225.4 | 2.64 | 85.5x |
| awfy/queens | 32.4 | 0.571 | 56.8x |
| awfy/list | 17.1 | 0.356 | 48.0x |
| awfy/richards | 307.5 | 7.03 | 43.7x |
| text/jq_bf | 111.27s | 2.55s | 43.6x |
| awfy/towers | 46.1 | 1.10 | 42.0x |
| awfy/deltablue | 370.5 | 10.4 | 35.5x |
| text/jq_tree | 161.34s | 4.58s | 35.2x |

#### LambdaJS Faster Than Node.js

| Benchmark | LambdaJS | Node.js | Ratio |
|---|---:|---:|---:|
| larceny/ray | 0.376 | 3.19 | 0.12x |
| kostya/collatz | 223.2 | 1.22s | 0.18x |
| r7rs/sumfp | 0.154 | 0.785 | 0.20x |
| larceny/array1 | 0.500 | 1.94 | 0.26x |
| r7rs/sum | 0.483 | 1.36 | 0.35x |
| r7rs/fib | 0.933 | 2.43 | 0.38x |
| r7rs/ack | 6.65 | 12.9 | 0.52x |
| r7rs/fibfp | 0.984 | 1.83 | 0.54x |

### R7RS

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| fib | recursive | 0.561 | 0.566 | 0.937 | 0.933 | 2.43 | 0.23x | 0.23x | 0.39x | 0.38x |
| fibfp | recursive | 0.719 | 0.523 | 0.983 | 0.984 | 1.83 | 0.39x | 0.29x | 0.54x | 0.54x |
| tak | recursive | 0.065 | 0.065 | 0.111 | 0.604 | 0.705 | 0.09x | 0.09x | 0.16x | 0.86x |
| cpstak | closure | 0.129 | 0.125 | 0.214 | 0.689 | 1.12 | 0.12x | 0.11x | 0.19x | 0.62x |
| sum | iterative | 0.084 | 0.084 | 0.250 | 0.483 | 1.36 | 0.06x | 0.06x | 0.18x | 0.35x |
| sumfp | iterative | 0.001 | 0.000 | 0.070 | 0.154 | 0.785 | 0.001x | --- | 0.09x | 0.20x |
| nqueens | backtrack | 0.826 | 0.678 | 0.453 | 9.04 | 2.60 | 0.32x | 0.26x | 0.17x | 3.47x |
| fft | numeric | 0.212 | 0.045 | 0.021 | 2.03 | 1.43 | 0.15x | 0.03x | 0.01x | 1.42x |
| mbrot | numeric | 0.433 | 0.408 | 0.364 | 3.57 | 1.84 | 0.24x | 0.22x | 0.20x | 1.95x |
| ack | recursive | 4.82 | 4.75 | 10.3 | 6.65 | 12.9 | 0.37x | 0.37x | 0.80x | 0.52x |

### AWFY

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| sieve | micro | 0.016 | 0.016 | 0.014 | 4.58 | 0.434 | 0.04x | 0.04x | 0.03x | 10.5x |
| permute | micro | 0.135 | 0.072 | 0.021 | 19.5 | 0.738 | 0.18x | 0.10x | 0.03x | 26.4x |
| queens | micro | 0.141 | 0.024 | 0.017 | 32.4 | 0.571 | 0.25x | 0.04x | 0.03x | 56.8x |
| towers | micro | 0.271 | 0.150 | 0.026 | 46.1 | 1.10 | 0.25x | 0.14x | 0.02x | 42.0x |
| bounce | micro | 0.056 | 0.034 | 0.022 | 21.0 | 1.43 | 0.04x | 0.02x | 0.02x | 14.7x |
| list | micro | 0.176 | 0.083 | 0.022 | 17.1 | 0.356 | 0.49x | 0.23x | 0.06x | 48.0x |
| storage | micro | 0.374 | 0.326 | 0.268 | 9.43 | 0.586 | 0.64x | 0.56x | 0.46x | 16.1x |
| mandelbrot | compute | 18.9 | 19.6 | 19.0 | 28.2 | 20.0 | 0.95x | 0.98x | 0.95x | 1.41x |
| nbody | compute | 2.23 | 1.42 | 1.31 | 187.1 | 5.89 | 0.38x | 0.24x | 0.22x | 31.8x |
| richards | macro | 227.5 | 84.1 | 21.1 | 307.5 | 7.03 | 32.4x | 12.0x | 3.00x | 43.7x |
| json | macro | 2.63 | 1.04 | 0.296 | 225.4 | 2.64 | 1.00x | 0.39x | 0.11x | 85.5x |
| deltablue | macro | 34.1 | 15.5 | 1.08 | 370.5 | 10.4 | 3.27x | 1.49x | 0.10x | 35.5x |
| havlak | macro | 2.25s | 417.4 | 55.7 | 2.90s | 86.9 | 25.9x | 4.80x | 0.64x | 33.4x |
| cd | macro | 286.2 | 147.9 | 13.3 | 697.0 | 31.5 | 9.08x | 4.69x | 0.42x | 22.1x |

### BENG

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| binarytrees | allocation | 2.95 | 1.91 | 4.53 | 8.31 | 3.70 | 0.80x | 0.52x | 1.23x | 2.25x |
| fannkuch | permutation | 0.306 | 0.261 | 0.133 | 24.9 | 3.50 | 0.09x | 0.07x | 0.04x | 7.11x |
| fasta | generation | 0.470 | 0.355 | 0.216 | 12.0 | 5.46 | 0.09x | 0.06x | 0.04x | 2.19x |
| knucleotide | hashing | 0.402 | 0.292 | 0.251 | 22.2 | 4.46 | 0.09x | 0.07x | 0.06x | 4.98x |
| pidigits | bignum | 0.310 | 0.337 | 0.043 | 1.11 | 1.65 | 0.19x | 0.20x | 0.03x | 0.67x |
| regexredux | regex | 0.703 | 0.675 | 1.08 | 2.71 | 2.98 | 0.24x | 0.23x | 0.36x | 0.91x |
| revcomp | string | 0.574 | 0.407 | 0.320 | 10.7 | 3.26 | 0.18x | 0.12x | 0.10x | 3.29x |
| spectralnorm | numeric | 0.266 | 0.242 | 0.315 | 74.7 | 2.49 | 0.11x | 0.10x | 0.13x | 30.0x |

### KOSTYA

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| brainfuck | interpreter | 75.1 | 59.5 | 21.7 | 44.7 | 36.1 | 2.08x | 1.65x | 0.60x | 1.24x |
| matmul | numeric | 4.15 | 4.19 | 5.42 | 8.15 | 13.8 | 0.30x | 0.30x | 0.39x | 0.59x |
| primes | numeric | 1.64 | 0.956 | 1.42 | 3.02 | 4.32 | 0.38x | 0.22x | 0.33x | 0.70x |
| base64 | string | 6.28 | 6.03 | 0.474 | 11.6 | 16.1 | 0.39x | 0.38x | 0.03x | 0.72x |
| levenshtein | string | 3.40 | 1.06 | 0.697 | 2.96 | 3.52 | 0.96x | 0.30x | 0.20x | 0.84x |
| json_gen | data | 3.70 | 1.29 | 1.29 | 4.88 | 5.20 | 0.71x | 0.25x | 0.25x | 0.94x |
| collatz | numeric | 146.1 | 145.4 | 186.1 | 223.2 | 1.22s | 0.12x | 0.12x | 0.15x | 0.18x |

### LARCENY

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| triangl | search | 416.5 | 286.3 | 50.4 | 119.0 | 63.7 | 6.54x | 4.49x | 0.79x | 1.87x |
| array1 | array | 0.101 | 0.105 | 0.251 | 0.500 | 1.94 | 0.05x | 0.05x | 0.13x | 0.26x |
| deriv | symbolic | 15.1 | 5.14 | 3.25 | 47.0 | 3.50 | 4.32x | 1.47x | 0.93x | 13.4x |
| diviter | iterative | 230.3 | 198.4 | 226.7 | 457.9 | 408.8 | 0.56x | 0.49x | 0.55x | 1.12x |
| divrec | recursive | 0.683 | 0.812 | 4.39 | 4.13 | 7.37 | 0.09x | 0.11x | 0.60x | 0.56x |
| gcbench | allocation | 99.2 | 60.9 | 105.5 | 86.0 | 21.6 | 4.59x | 2.81x | 4.88x | 3.98x |
| paraffins | combinat | 0.215 | 0.081 | 0.040 | 10.5 | 0.931 | 0.23x | 0.09x | 0.04x | 11.3x |
| pnpoly | numeric | 1.70 | 1.61 | 1.62 | 12.3 | 4.98 | 0.34x | 0.32x | 0.33x | 2.47x |
| puzzle | search | 3.97 | 3.96 | 1.06 | 5.19 | 3.29 | 1.21x | 1.20x | 0.32x | 1.58x |
| quicksort | sorting | 0.224 | 0.199 | 0.198 | 1.95 | 1.52 | 0.15x | 0.13x | 0.13x | 1.29x |
| ray | numeric | 0.108 | 0.102 | 0.138 | 0.376 | 3.19 | 0.03x | 0.03x | 0.04x | 0.12x |

### Julia microbenchmarks

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| parse_integers | conversion | 26.2 | 12.4 | 1.96 | 39.7 | 11.5 | 2.27x | 1.08x | 0.17x | 3.44x |
| matrix_statistics | numeric | 21.0 | 13.5 | 7.83 | 53.7 | 18.0 | 1.17x | 0.75x | 0.44x | 2.99x |
| iteration_pi_sum | numeric | 2.94 | 2.94 | 2.99 | 2.58 | 4.53 | 0.65x | 0.65x | 0.66x | 0.57x |
| formatted_output | io | 70.1 | 26.7 | 7.08 | 94.4 | 32.9 | 2.13x | 0.81x | 0.22x | 2.87x |

### JetStream

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| cube3d | 3d | 13.8 | 3.32 | 0.391 | 371.8 | 15.9 | 0.87x | 0.21x | 0.02x | 23.5x |
| navier_stokes | numeric | 83.5 | 67.3 | 30.3 | 633.3 | 43.3 | 1.93x | 1.55x | 0.70x | 14.6x |
| splay | data | 193.9 | 190.9 | 23.2 | 64.1 | 33.8 | 5.74x | 5.65x | 0.69x | 1.90x |
| hashmap | data | 42.1 | 12.5 | 2.56 | 350.1 | 13.6 | 3.10x | 0.92x | 0.19x | 25.8x |
| crypto_sha1 | crypto | 20.1 | 22.0 | 2.40 | 18.8 | 7.71 | 2.61x | 2.85x | 0.31x | 2.43x |
| raytrace3d | 3d | 24.9 | 5.35 | 1.81 | 349.3 | 15.8 | 1.57x | 0.34x | 0.11x | 22.1x |

### Text

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| fast_diff | text-diff | 36.6 | 39.1 | 10.7 | 640.0 | 34.4 | 1.06x | 1.14x | 0.31x | 18.6x |
| microdiff | data-diff | 30.9 | 44.9 | 2.22 | 145.4 | 14.8 | 2.09x | 3.03x | 0.15x | 9.83x |
| spelling | spelling | 475.8 | 486.0 | 0.197 | 6.95 | 3.52 | 135x | 138x | 0.06x | 1.97x |
| hyphen | hyphenation | 40.3 | 7.75 | 1.34 | 51.7 | 5.65 | 7.13x | 1.37x | 0.24x | 9.14x |
| prettier_ast | formatting | 448.5 | 231.5 | 34.4 | 704.8 | 86.3 | 5.20x | 2.68x | 0.40x | 8.17x |
| text_search | search | 1.55s | 1.47s | 436.2 | 4.09s | 708.3 | 2.18x | 2.07x | 0.62x | 5.78x |
| three_way_merge | merge | 2.07s | 1.38s | 2.33s | 1.36s | 844.4 | 2.45x | 1.64x | 2.76x | 1.61x |
| log_pipeline | log-processing | 2.51s | 519.6 | 526.2 | 3.96s | 815.6 | 3.08x | 0.64x | 0.65x | 4.86x |
| jq_mix | jq-breadth | 743.1 | 715.8 | 925.4 / λ-VM --- | 119.12s | 3.53s | 0.21x | 0.20x | 0.26x | 33.7x |
| jq_records | jq-data | 236.6 | 242.0 | 911.8 / λ-VM --- | 39.19s | 1.74s | 0.14x | 0.14x | 0.52x | 22.5x |
| jq_bf | jq-interpreter | 123.2 | 37.4 | 1.88s / λ-VM --- | 111.27s | 2.55s | 0.05x | 0.01x | 0.74x | 43.6x |
| jq_tree | jq-paths | 913.2 | 1.01s | 6.33s / λ-VM --- | 161.34s | 4.58s | 0.20x | 0.22x | 1.38x | 35.2x |

---

## Part 2 — End-to-end time (wall clock, auto tier)

Wall clock from process invocation to exit, including **startup and compilation performed inside that process**. Build steps completed before invocation are excluded. The run set `JS_EXEC_BACKEND=auto` for the LambdaJS wall measurement.

This set exists because the two questions are different. Part 1 asks how fast the compiled workload runs; part 2 asks how long it takes to run the script. Timing the auto tier under part 1's rules would charge Lambda for JIT compilation performed *inside* the measured region while crediting Node.js with a post-warmup figure -- comparing two different things. Process timing includes each engine's recorded warmup policy, workload and verification; separately added measurements are described above.

Same processes, where possible: the reference engines report their wall and `__TIMING__` figures from the *same* run, so parts 1 and 2 are two readings of one launch. The MIR and LambdaJS columns are re-run, because part 1 pins the compiled lane and part 2 must use the auto tier.

⚠ Short workloads are dominated by fixed process startup here, so a row whose part-1 time is a fraction of a millisecond says more about executable launch cost than about the language. Read part 2 by the longer rows.

### Summary

| Suite | Total | Timed MIR (untyped, auto) | Timed MIR (typed, auto) | Timed C2MIR | Timed LambdaJS (default) | Timed Node.js | MIR (untyped, auto)/Node geo | MIR (typed, auto)/Node geo | C2MIR/Node geo | LambdaJS (default)/Node geo |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| R7RS | 10 | 10 | 10 | 10 | 10 | 10 | 0.45x | 0.34x | 1.26x | 1.12x |
| AWFY | 14 | 14 | 14 | 14 | 14 | 14 | 1.43x | 1.08x | 1.23x | 3.77x |
| BENG | 8 | 8 | 8 | 8 | 8 | 8 | 0.42x | 0.37x | 1.33x | 1.09x |
| KOSTYA | 7 | 7 | 7 | 7 | 7 | 7 | 0.74x | 0.65x | 0.83x | 4.15x |
| LARCENY | 11 | 11 | 11 | 11 | 11 | 11 | 0.88x | 0.70x | 1.19x | 3.12x |
| Julia microbenchmarks | 4 | 4 | 4 | 4 | 4 | 4 | 1.24x | 0.91x | 1.43x | 11.7x |
| JetStream | 6 | 6 | 6 | 6 | 6 | 6 | 2.94x | 2.84x | 0.91x | 26.7x |
| Text | 12 | 12 | 12 | 12 | 12 | 12 | 1.15x | 0.86x | 0.86x | 18.7x |
| **Overall** | 72 | 72 | 72 | 72 | 72 | 72 | 0.94x | 0.75x | 1.10x | 4.46x |

> Ratio < 1.0 means the engine finished the whole run faster than Node.js.

### R7RS

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| fib | recursive | 12.0 | 11.0 | 41.9 | 56.1 | 38.4 | 0.31x | 0.29x | 1.09x | 1.46x |
| fibfp | recursive | 14.9 | 11.2 | 40.3 | 54.9 | 30.9 | 0.48x | 0.36x | 1.30x | 1.78x |
| tak | recursive | 10.1 | 8.33 | 38.9 | 19.2 | 31.3 | 0.32x | 0.27x | 1.24x | 0.61x |
| cpstak | closure | 9.98 | 8.19 | 44.2 | 23.2 | 31.8 | 0.31x | 0.26x | 1.39x | 0.73x |
| sum | iterative | 7.17 | 7.23 | 39.8 | 16.5 | 31.9 | 0.22x | 0.23x | 1.25x | 0.52x |
| sumfp | iterative | 6.97 | 6.85 | 42.2 | 12.6 | 31.3 | 0.22x | 0.22x | 1.35x | 0.40x |
| nqueens | backtrack | 47.1 | 16.0 | 40.5 | 65.9 | 32.9 | 1.43x | 0.49x | 1.23x | 2.00x |
| fft | numeric | 25.9 | 15.6 | 39.6 | 46.2 | 31.6 | 0.82x | 0.49x | 1.25x | 1.46x |
| mbrot | numeric | 17.7 | 10.1 | 39.6 | 25.5 | 30.9 | 0.57x | 0.33x | 1.28x | 0.83x |
| ack | recursive | 29.7 | 31.9 | 53.0 | 236.3 | 43.6 | 0.68x | 0.73x | 1.22x | 5.42x |

### AWFY

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| sieve | micro | 9.43 | 9.17 | 38.3 | 11.6 | 29.4 | 0.32x | 0.31x | 1.30x | 0.39x |
| permute | micro | 17.8 | 10.2 | 38.7 | 32.0 | 31.0 | 0.57x | 0.33x | 1.25x | 1.03x |
| queens | micro | 11.5 | 12.0 | 38.9 | 52.3 | 32.2 | 0.36x | 0.37x | 1.21x | 1.63x |
| towers | micro | 16.4 | 15.9 | 39.8 | 43.4 | 32.6 | 0.50x | 0.49x | 1.22x | 1.33x |
| bounce | micro | 11.5 | 9.87 | 41.1 | 39.3 | 33.0 | 0.35x | 0.30x | 1.24x | 1.19x |
| list | micro | 12.1 | 8.85 | 39.4 | 30.5 | 30.3 | 0.40x | 0.29x | 1.30x | 1.01x |
| storage | micro | 13.0 | 12.1 | 41.2 | 26.0 | 31.3 | 0.42x | 0.39x | 1.32x | 0.83x |
| mandelbrot | compute | 29.3 | 31.0 | 59.0 | 57.3 | 49.7 | 0.59x | 0.62x | 1.19x | 1.15x |
| nbody | compute | 125.4 | 53.4 | 42.1 | 398.1 | 35.6 | 3.52x | 1.50x | 1.18x | 11.2x |
| richards | macro | 402.3 | 243.6 | 67.7 | 735.7 | 37.8 | 10.7x | 6.45x | 1.79x | 19.5x |
| json | macro | 33.9 | 31.9 | 47.7 | 222.9 | 32.5 | 1.04x | 0.98x | 1.47x | 6.86x |
| deltablue | macro | 304.9 | 225.0 | 48.5 | 697.1 | 41.2 | 7.40x | 5.46x | 1.18x | 16.9x |
| havlak | macro | 5.21s | 2.68s | 105.0 | 10.29s | 122.2 | 42.6x | 21.9x | 0.86x | 84.2x |
| cd | macro | 642.7 | 437.1 | 60.4 | 3.37s | 62.2 | 10.3x | 7.02x | 0.97x | 54.2x |

### BENG

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| binarytrees | allocation | 19.5 | 15.8 | 44.4 | 49.3 | 32.0 | 0.61x | 0.49x | 1.39x | 1.54x |
| fannkuch | permutation | 24.0 | 16.8 | 42.8 | 57.3 | 31.5 | 0.76x | 0.53x | 1.36x | 1.82x |
| fasta | generation | 13.4 | 13.5 | 46.3 | 34.5 | 34.3 | 0.39x | 0.39x | 1.35x | 1.01x |
| knucleotide | hashing | 18.1 | 13.3 | 41.6 | 46.0 | 33.0 | 0.55x | 0.40x | 1.26x | 1.39x |
| pidigits | bignum | 7.25 | 7.33 | 42.8 | 13.2 | 29.9 | 0.24x | 0.25x | 1.43x | 0.44x |
| regexredux | regex | 7.06 | 6.67 | 43.7 | 12.9 | 30.9 | 0.23x | 0.22x | 1.41x | 0.42x |
| revcomp | string | 9.63 | 9.07 | 40.0 | 28.6 | 32.1 | 0.30x | 0.28x | 1.25x | 0.89x |
| spectralnorm | numeric | 17.8 | 16.8 | 39.8 | 104.5 | 33.2 | 0.54x | 0.51x | 1.20x | 3.15x |

### KOSTYA

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| brainfuck | interpreter | 72.6 | 78.4 | 60.6 | 911.1 | 66.7 | 1.09x | 1.17x | 0.91x | 13.7x |
| matmul | numeric | 32.9 | 32.1 | 46.6 | 327.9 | 44.0 | 0.75x | 0.73x | 1.06x | 7.45x |
| primes | numeric | 57.6 | 55.5 | 40.0 | 145.6 | 35.4 | 1.63x | 1.57x | 1.13x | 4.12x |
| base64 | string | 41.4 | 30.0 | 40.5 | 303.6 | 45.8 | 0.90x | 0.65x | 0.89x | 6.63x |
| levenshtein | string | 23.3 | 15.2 | 41.2 | 401.8 | 33.7 | 0.69x | 0.45x | 1.22x | 11.9x |
| json_gen | data | 41.5 | 37.9 | 42.6 | 68.7 | 35.9 | 1.16x | 1.05x | 1.19x | 1.91x |
| collatz | numeric | 157.2 | 153.4 | 235.4 | 419.9 | 1.25s | 0.13x | 0.12x | 0.19x | 0.34x |

### LARCENY

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| triangl | search | 677.9 | 569.6 | 91.2 | 1.87s | 94.7 | 7.16x | 6.01x | 0.96x | 19.7x |
| array1 | array | 106.9 | 96.5 | 38.8 | 40.9 | 31.1 | 3.44x | 3.10x | 1.25x | 1.31x |
| deriv | symbolic | 28.9 | 19.0 | 44.0 | 140.7 | 49.2 | 0.59x | 0.39x | 0.90x | 2.86x |
| diviter | iterative | 8.02 | 7.56 | 265.6 | 740.0 | 439.6 | 0.02x | 0.02x | 0.60x | 1.68x |
| divrec | recursive | 20.4 | 18.4 | 43.0 | 109.4 | 36.9 | 0.55x | 0.50x | 1.17x | 2.96x |
| gcbench | allocation | 131.6 | 86.1 | 145.5 | 700.5 | 50.8 | 2.59x | 1.69x | 2.86x | 13.8x |
| paraffins | combinat | 21.5 | 19.4 | 40.5 | 89.0 | 30.8 | 0.70x | 0.63x | 1.31x | 2.89x |
| pnpoly | numeric | 30.7 | 27.1 | 41.3 | 92.5 | 36.3 | 0.85x | 0.75x | 1.14x | 2.55x |
| puzzle | search | 34.7 | 25.9 | 43.9 | 46.4 | 33.3 | 1.04x | 0.78x | 1.32x | 1.39x |
| quicksort | sorting | 28.0 | 21.1 | 40.7 | 77.0 | 31.4 | 0.89x | 0.67x | 1.29x | 2.45x |
| ray | numeric | 38.7 | 25.3 | 39.9 | 71.8 | 33.4 | 1.16x | 0.76x | 1.19x | 2.15x |

### Julia microbenchmarks

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| parse_integers | conversion | 71.3 | 39.3 | 84.6 | 2.53s | 56.0 | 1.27x | 0.70x | 1.51x | 45.1x |
| matrix_statistics | numeric | 160.0 | 168.6 | 96.5 | 1.06s | 73.4 | 2.18x | 2.30x | 1.32x | 14.5x |
| iteration_pi_sum | numeric | 22.4 | 24.6 | 87.0 | 34.1 | 39.5 | 0.57x | 0.62x | 2.20x | 0.86x |
| formatted_output | io | 146.6 | 67.8 | 96.0 | 3.27s | 99.2 | 1.48x | 0.68x | 0.97x | 33.0x |

### JetStream

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| cube3d | 3d | 82.9 | 128.5 | 44.0 | 762.4 | 47.6 | 1.74x | 2.70x | 0.92x | 16.0x |
| navier_stokes | numeric | 382.3 | 376.4 | 73.1 | 6.39s | 77.0 | 4.97x | 4.89x | 0.95x | 83.1x |
| splay | data | 299.3 | 294.5 | 65.9 | 1.12s | 99.3 | 3.01x | 2.97x | 0.66x | 11.2x |
| hashmap | data | 135.3 | 94.0 | 43.3 | 3.52s | 44.8 | 3.02x | 2.10x | 0.97x | 78.7x |
| crypto_sha1 | crypto | 124.4 | 152.2 | 42.9 | 535.3 | 40.8 | 3.05x | 3.73x | 1.05x | 13.1x |
| raytrace3d | 3d | 132.6 | 83.5 | 47.2 | 1.15s | 48.9 | 2.71x | 1.71x | 0.96x | 23.5x |

### Text

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| fast_diff | text-diff | 91.8 | 63.3 | 55.0 | 1.35s | 65.1 | 1.41x | 0.97x | 0.85x | 20.8x |
| microdiff | data-diff | 72.3 | 124.0 | 47.5 | 484.6 | 45.3 | 1.60x | 2.74x | 1.05x | 10.7x |
| spelling | spelling | 694.8 | 702.5 | 59.3 | 1.10s | 85.4 | 8.14x | 8.23x | 0.69x | 12.9x |
| hyphen | hyphenation | 82.3 | 50.6 | 76.1 | 276.9 | 43.0 | 1.91x | 1.18x | 1.77x | 6.44x |
| prettier_ast | formatting | 739.0 | 456.7 | 91.0 | 2.34s | 117.8 | 6.28x | 3.88x | 0.77x | 19.9x |
| text_search | search | 1.95s | 1.57s | 478.9 | 14.68s | 740.6 | 2.64x | 2.12x | 0.65x | 19.8x |
| three_way_merge | merge | 2.02s | 1.54s | 2.37s | 7.02s | 876.7 | 2.31x | 1.76x | 2.71x | 8.01x |
| log_pipeline | log-processing | 4.16s | 1.07s | 569.7 | 10.74s | 854.7 | 4.87x | 1.25x | 0.67x | 12.6x |
| jq_mix | jq-breadth | 1.03s | 898.6 | 1.01s | 129.99s | 3.59s | 0.29x | 0.25x | 0.28x | 36.2x |
| jq_records | jq-data | 326.9 | 341.6 | 997.2 | 49.64s | 1.79s | 0.18x | 0.19x | 0.56x | 27.8x |
| jq_bf | jq-interpreter | 173.3 | 78.7 | 1.98s | 143.60s | 2.59s | 0.07x | 0.03x | 0.76x | 55.4x |
| jq_tree | jq-paths | 1.04s | 1.04s | 6.44s | 202.63s | 4.62s | 0.23x | 0.22x | 1.39x | 43.8x |


## Peak resident memory

Ratios in parentheses follow the order **Node.js / C2MIR**. A fraction after a ratio indicates partial coverage.

A dash marks an unavailable measurement, including a reused untyped result.

| Engine | Rows | Arithmetic mean | Median | Minimum | Maximum | Largest workload |
|---|---:|---:|---:|---:|---:|---|
| Lambda untyped JIT | 72 | 50.0 MiB | 23.5 MiB | 11.3 MiB | 665.4 MiB | text/jq_tree |
| Lambda typed JIT | 72 | 40.5 MiB | 19.1 MiB | 11.3 MiB | 669.6 MiB | text/jq_tree |
| Lambda untyped AUTO | 72 | 51.8 MiB | 22.9 MiB | 10.8 MiB | 669.0 MiB | text/jq_tree |
| Lambda typed AUTO | 72 | 47.6 MiB | 19.8 MiB | 10.8 MiB | 675.7 MiB | text/jq_tree |
| C2MIR | 72 | 30.2 MiB | 21.3 MiB | 18.7 MiB | 154.9 MiB | text/jq_tree |
| LambdaJS MIR | 72 | 155.1 MiB | 27.6 MiB | 12.8 MiB | 2.96 GiB | text/jq_mix |
| LambdaJS default (AUTO) | 72 | 143.2 MiB | 43.0 MiB | 15.1 MiB | 3.22 GiB | text/jq_mix |
| Node.js | 72 | 65.0 MiB | 43.0 MiB | 36.3 MiB | 859.5 MiB | text/jq_mix |

### Peak RSS geometric means by suite

| Suite | Lambda untyped JIT | Lambda typed JIT | Lambda untyped AUTO | Lambda typed AUTO | C2MIR | LambdaJS MIR | LambdaJS default (AUTO) | Node.js |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| r7rs | 13.6 MiB (0.33x / 0.66x) | 12.8 MiB (0.31x / 0.62x) | 15.8 MiB (0.39x / 0.77x) | 13.9 MiB (0.34x / 0.67x) | 20.6 MiB (0.50x / 1.00x) | 13.9 MiB (0.34x / 0.67x) | 21.9 MiB (0.54x / 1.06x) | 40.8 MiB (1.00x / 1.98x) |
| awfy | 31.0 MiB (0.68x / 1.39x) | 22.4 MiB (0.49x / 1.00x) | 26.8 MiB (0.59x / 1.20x) | 23.3 MiB (0.51x / 1.04x) | 22.4 MiB (0.49x / 1.00x) | 55.7 MiB (1.22x / 2.49x) | 50.9 MiB (1.11x / 2.27x) | 45.8 MiB (1.00x / 2.05x) |
| beng | 20.3 MiB (0.50x / 0.96x) | 15.3 MiB (0.38x / 0.72x) | 15.6 MiB (0.39x / 0.74x) | 14.6 MiB (0.36x / 0.69x) | 21.1 MiB (0.52x / 1.00x) | 27.0 MiB (0.67x / 1.28x) | 27.5 MiB (0.68x / 1.30x) | 40.4 MiB (1.00x / 1.91x) |
| kostya | 17.4 MiB (0.35x / 0.84x) | 15.7 MiB (0.32x / 0.75x) | 25.4 MiB (0.52x / 1.22x) | 26.0 MiB (0.53x / 1.25x) | 20.9 MiB (0.42x / 1.00x) | 16.7 MiB (0.34x / 0.80x) | 40.9 MiB (0.83x / 1.96x) | 49.2 MiB (1.00x / 2.36x) |
| larceny | 21.1 MiB (0.49x / 0.99x) | 19.5 MiB (0.46x / 0.92x) | 24.9 MiB (0.58x / 1.17x) | 22.9 MiB (0.53x / 1.08x) | 21.2 MiB (0.49x / 1.00x) | 19.2 MiB (0.45x / 0.91x) | 35.0 MiB (0.81x / 1.65x) | 42.9 MiB (1.00x / 2.02x) |
| julia | 31.8 MiB (0.72x / 0.92x) | 23.1 MiB (0.52x / 0.67x) | 34.4 MiB (0.78x / 0.99x) | 23.8 MiB (0.54x / 0.68x) | 34.7 MiB (0.78x / 1.00x) | 43.4 MiB (0.98x / 1.25x) | 45.6 MiB (1.03x / 1.32x) | 44.3 MiB (1.00x / 1.28x) |
| text | 67.1 MiB (0.72x / 1.48x) | 52.2 MiB (0.56x / 1.15x) | 69.6 MiB (0.75x / 1.53x) | 61.3 MiB (0.66x / 1.35x) | 45.4 MiB (0.49x / 1.00x) | 268.1 MiB (2.87x / 5.90x) | 210.4 MiB (2.26x / 4.63x) | 93.3 MiB (1.00x / 2.05x) |
| jetstream | 68.6 MiB (1.13x / 2.46x) | 48.1 MiB (0.79x / 1.72x) | 80.7 MiB (1.33x / 2.89x) | 73.8 MiB (1.21x / 2.64x) | 27.9 MiB (0.46x / 1.00x) | 116.8 MiB (1.92x / 4.19x) | 100.7 MiB (1.66x / 3.61x) | 60.8 MiB (1.00x / 2.18x) |

### Peak RSS by workload

| Benchmark | Lambda untyped JIT | Lambda typed JIT | Lambda untyped AUTO | Lambda typed AUTO | C2MIR | LambdaJS MIR | LambdaJS default (AUTO) | Node.js |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| r7rs/fib | 11.5 MiB (0.28x / 0.53x) | 11.5 MiB (0.29x / 0.53x) | 13.2 MiB (0.33x / 0.61x) | 12.6 MiB (0.31x / 0.58x) | 21.6 MiB (0.54x / 1.00x) | 13.1 MiB (0.33x / 0.61x) | 18.2 MiB (0.45x / 0.84x) | 40.4 MiB (1.00x / 1.87x) |
| r7rs/fibfp | 11.8 MiB (0.30x / 0.57x) | 11.3 MiB (0.29x / 0.55x) | 13.0 MiB (0.33x / 0.63x) | 12.7 MiB (0.32x / 0.61x) | 20.6 MiB (0.52x / 1.00x) | 12.9 MiB (0.32x / 0.62x) | 18.1 MiB (0.46x / 0.88x) | 39.7 MiB (1.00x / 1.93x) |
| r7rs/tak | 11.7 MiB (0.30x / 0.61x) | 11.5 MiB (0.29x / 0.60x) | 14.0 MiB (0.35x / 0.73x) | 13.2 MiB (0.33x / 0.69x) | 19.2 MiB (0.48x / 1.00x) | 13.2 MiB (0.33x / 0.69x) | 19.2 MiB (0.48x / 1.00x) | 39.7 MiB (1.00x / 2.07x) |
| r7rs/cpstak | 11.5 MiB (0.29x / 0.51x) | 11.6 MiB (0.29x / 0.52x) | 14.1 MiB (0.35x / 0.62x) | 13.1 MiB (0.33x / 0.58x) | 22.5 MiB (0.57x / 1.00x) | 13.6 MiB (0.34x / 0.60x) | 19.3 MiB (0.49x / 0.86x) | 39.8 MiB (1.00x / 1.77x) |
| r7rs/sum | 11.3 MiB (0.28x / 0.57x) | 11.3 MiB (0.28x / 0.57x) | 12.8 MiB (0.32x / 0.65x) | 12.4 MiB (0.31x / 0.63x) | 19.9 MiB (0.50x / 1.00x) | 12.9 MiB (0.32x / 0.65x) | 18.6 MiB (0.47x / 0.93x) | 39.8 MiB (1.00x / 2.00x) |
| r7rs/sumfp | 11.5 MiB (0.28x / 0.57x) | 11.5 MiB (0.28x / 0.57x) | 12.4 MiB (0.30x / 0.61x) | 12.5 MiB (0.30x / 0.62x) | 20.3 MiB (0.49x / 1.00x) | 12.8 MiB (0.31x / 0.63x) | 17.2 MiB (0.42x / 0.85x) | 41.5 MiB (1.00x / 2.05x) |
| r7rs/nqueens | 24.1 MiB (0.56x / 1.19x) | 17.7 MiB (0.41x / 0.87x) | 36.2 MiB (0.84x / 1.79x) | 18.4 MiB (0.43x / 0.91x) | 20.3 MiB (0.47x / 1.00x) | 18.4 MiB (0.43x / 0.91x) | 42.7 MiB (0.99x / 2.10x) | 43.0 MiB (1.00x / 2.12x) |
| r7rs/fft | 21.4 MiB (0.50x / 1.07x) | 15.8 MiB (0.37x / 0.79x) | 22.4 MiB (0.53x / 1.13x) | 16.9 MiB (0.40x / 0.85x) | 19.9 MiB (0.47x / 1.00x) | 13.7 MiB (0.32x / 0.69x) | 32.2 MiB (0.76x / 1.61x) | 42.5 MiB (1.00x / 2.14x) |
| r7rs/mbrot | 15.1 MiB (0.36x / 0.71x) | 16.1 MiB (0.38x / 0.76x) | 16.3 MiB (0.39x / 0.77x) | 15.5 MiB (0.37x / 0.73x) | 21.2 MiB (0.50x / 1.00x) | 15.8 MiB (0.38x / 0.75x) | 22.5 MiB (0.53x / 1.06x) | 42.0 MiB (1.00x / 1.98x) |
| r7rs/ack | 11.3 MiB (0.28x / 0.54x) | 11.4 MiB (0.28x / 0.55x) | 13.8 MiB (0.34x / 0.66x) | 13.1 MiB (0.33x / 0.63x) | 20.8 MiB (0.52x / 1.00x) | 13.0 MiB (0.33x / 0.63x) | 21.2 MiB (0.53x / 1.02x) | 40.0 MiB (1.00x / 1.93x) |
| awfy/sieve | 11.8 MiB (0.29x / 0.55x) | 11.6 MiB (0.29x / 0.54x) | 14.2 MiB (0.35x / 0.66x) | 13.9 MiB (0.34x / 0.65x) | 21.4 MiB (0.53x / 1.00x) | 14.9 MiB (0.37x / 0.70x) | 15.1 MiB (0.38x / 0.71x) | 40.3 MiB (1.00x / 1.88x) |
| awfy/permute | 22.4 MiB (0.55x / 1.10x) | 13.9 MiB (0.34x / 0.68x) | 17.2 MiB (0.42x / 0.84x) | 14.5 MiB (0.36x / 0.71x) | 20.5 MiB (0.50x / 1.00x) | 28.5 MiB (0.70x / 1.39x) | 25.3 MiB (0.62x / 1.24x) | 40.7 MiB (1.00x / 1.99x) |
| awfy/queens | 30.4 MiB (0.72x / 1.59x) | 15.7 MiB (0.37x / 0.82x) | 16.2 MiB (0.39x / 0.85x) | 16.1 MiB (0.38x / 0.84x) | 19.1 MiB (0.45x / 1.00x) | 40.9 MiB (0.97x / 2.14x) | 31.9 MiB (0.76x / 1.67x) | 42.0 MiB (1.00x / 2.20x) |
| awfy/towers | 30.5 MiB (0.73x / 1.59x) | 19.2 MiB (0.46x / 1.00x) | 18.0 MiB (0.43x / 0.94x) | 20.3 MiB (0.48x / 1.06x) | 19.2 MiB (0.46x / 1.00x) | 27.8 MiB (0.66x / 1.45x) | 28.4 MiB (0.68x / 1.48x) | 41.9 MiB (1.00x / 2.19x) |
| awfy/bounce | 33.6 MiB (0.83x / 1.56x) | 19.1 MiB (0.47x / 0.89x) | 15.5 MiB (0.39x / 0.72x) | 14.3 MiB (0.35x / 0.66x) | 21.5 MiB (0.53x / 1.00x) | 61.5 MiB (1.52x / 2.86x) | 33.4 MiB (0.83x / 1.56x) | 40.4 MiB (1.00x / 1.88x) |
| awfy/list | 21.6 MiB (0.54x / 1.07x) | 15.2 MiB (0.38x / 0.76x) | 15.4 MiB (0.38x / 0.76x) | 14.3 MiB (0.35x / 0.71x) | 20.1 MiB (0.50x / 1.00x) | 21.7 MiB (0.54x / 1.08x) | 23.8 MiB (0.59x / 1.18x) | 40.3 MiB (1.00x / 2.00x) |
| awfy/storage | 16.7 MiB (0.40x / 0.90x) | 14.5 MiB (0.35x / 0.78x) | 15.8 MiB (0.38x / 0.85x) | 16.3 MiB (0.39x / 0.88x) | 18.7 MiB (0.45x / 1.00x) | 55.8 MiB (1.34x / 2.99x) | 23.7 MiB (0.57x / 1.27x) | 41.6 MiB (1.00x / 2.23x) |
| awfy/mandelbrot | 11.9 MiB (0.28x / 0.56x) | 12.2 MiB (0.29x / 0.57x) | 13.4 MiB (0.32x / 0.63x) | 13.9 MiB (0.33x / 0.65x) | 21.3 MiB (0.50x / 1.00x) | 17.3 MiB (0.41x / 0.81x) | 27.7 MiB (0.65x / 1.30x) | 42.6 MiB (1.00x / 2.00x) |
| awfy/nbody | 46.0 MiB (1.04x / 2.03x) | 24.5 MiB (0.56x / 1.08x) | 49.1 MiB (1.12x / 2.17x) | 26.8 MiB (0.61x / 1.18x) | 22.6 MiB (0.51x / 1.00x) | 63.2 MiB (1.43x / 2.79x) | 57.5 MiB (1.31x / 2.54x) | 44.1 MiB (1.00x / 1.95x) |
| awfy/richards | 26.9 MiB (0.62x / 1.32x) | 27.4 MiB (0.63x / 1.35x) | 38.9 MiB (0.90x / 1.92x) | 35.8 MiB (0.82x / 1.76x) | 20.3 MiB (0.47x / 1.00x) | 58.5 MiB (1.35x / 2.88x) | 102.5 MiB (2.36x / 5.05x) | 43.5 MiB (1.00x / 2.14x) |
| awfy/json | 32.0 MiB (0.75x / 1.39x) | 30.0 MiB (0.70x / 1.30x) | 22.2 MiB (0.52x / 0.96x) | 24.6 MiB (0.57x / 1.07x) | 23.1 MiB (0.54x / 1.00x) | 124.1 MiB (2.90x / 5.38x) | 84.4 MiB (1.97x / 3.66x) | 42.8 MiB (1.00x / 1.86x) |
| awfy/deltablue | 58.6 MiB (1.19x / 2.40x) | 57.8 MiB (1.17x / 2.37x) | 55.7 MiB (1.13x / 2.28x) | 43.5 MiB (0.88x / 1.78x) | 24.4 MiB (0.49x / 1.00x) | 135.3 MiB (2.74x / 5.55x) | 193.1 MiB (3.92x / 7.92x) | 49.3 MiB (1.00x / 2.02x) |
| awfy/havlak | 102.8 MiB (1.09x / 2.32x) | 73.7 MiB (0.78x / 1.66x) | 119.3 MiB (1.26x / 2.69x) | 99.3 MiB (1.05x / 2.24x) | 44.4 MiB (0.47x / 1.00x) | 389.6 MiB (4.12x / 8.78x) | 244.1 MiB (2.58x / 5.50x) | 94.6 MiB (1.00x / 2.13x) |
| awfy/cd | 90.2 MiB (1.59x / 3.63x) | 38.5 MiB (0.68x / 1.55x) | 99.3 MiB (1.75x / 3.99x) | 46.5 MiB (0.82x / 1.87x) | 24.9 MiB (0.44x / 1.00x) | 184.1 MiB (3.24x / 7.40x) | 182.2 MiB (3.21x / 7.33x) | 56.7 MiB (1.00x / 2.28x) |
| beng/binarytrees | 26.1 MiB (0.61x / 1.24x) | 22.9 MiB (0.54x / 1.09x) | 26.2 MiB (0.61x / 1.25x) | 25.6 MiB (0.60x / 1.22x) | 21.0 MiB (0.49x / 1.00x) | 31.4 MiB (0.74x / 1.50x) | 29.7 MiB (0.70x / 1.42x) | 42.6 MiB (1.00x / 2.03x) |
| beng/fannkuch | 22.6 MiB (0.55x / 1.05x) | 15.5 MiB (0.38x / 0.73x) | 19.9 MiB (0.48x / 0.93x) | 16.5 MiB (0.40x / 0.77x) | 21.4 MiB (0.52x / 1.00x) | 22.0 MiB (0.54x / 1.03x) | 41.3 MiB (1.00x / 1.92x) | 41.1 MiB (1.00x / 1.92x) |
| beng/fasta | 18.3 MiB (0.42x / 0.81x) | 14.2 MiB (0.32x / 0.63x) | 11.2 MiB (0.25x / 0.50x) | 11.3 MiB (0.26x / 0.50x) | 22.5 MiB (0.51x / 1.00x) | 19.3 MiB (0.44x / 0.86x) | 32.8 MiB (0.75x / 1.46x) | 43.8 MiB (1.00x / 1.95x) |
| beng/knucleotide | 33.5 MiB (0.78x / 1.64x) | 17.2 MiB (0.40x / 0.84x) | 20.1 MiB (0.47x / 0.99x) | 16.8 MiB (0.39x / 0.83x) | 20.4 MiB (0.47x / 1.00x) | 27.5 MiB (0.64x / 1.35x) | 32.4 MiB (0.75x / 1.59x) | 43.0 MiB (1.00x / 2.11x) |
| beng/pidigits | 15.8 MiB (0.44x / 0.73x) | 12.8 MiB (0.35x / 0.59x) | 12.6 MiB (0.35x / 0.58x) | 13.0 MiB (0.36x / 0.60x) | 21.7 MiB (0.60x / 1.00x) | 18.6 MiB (0.51x / 0.86x) | 18.5 MiB (0.51x / 0.85x) | 36.3 MiB (1.00x / 1.68x) |
| beng/regexredux | 15.3 MiB (0.42x / 0.77x) | 12.8 MiB (0.35x / 0.64x) | 10.8 MiB (0.30x / 0.54x) | 10.8 MiB (0.30x / 0.54x) | 19.9 MiB (0.55x / 1.00x) | 23.9 MiB (0.66x / 1.20x) | 15.7 MiB (0.43x / 0.79x) | 36.4 MiB (1.00x / 1.83x) |
| beng/revcomp | 16.6 MiB (0.44x / 0.80x) | 13.9 MiB (0.37x / 0.67x) | 11.7 MiB (0.31x / 0.56x) | 11.7 MiB (0.31x / 0.56x) | 20.8 MiB (0.55x / 1.00x) | 42.0 MiB (1.11x / 2.01x) | 26.0 MiB (0.69x / 1.25x) | 37.7 MiB (1.00x / 1.81x) |
| beng/spectralnorm | 20.2 MiB (0.47x / 0.95x) | 15.0 MiB (0.35x / 0.71x) | 18.6 MiB (0.43x / 0.88x) | 15.7 MiB (0.37x / 0.74x) | 21.2 MiB (0.49x / 1.00x) | 40.9 MiB (0.95x / 1.93x) | 33.0 MiB (0.77x / 1.55x) | 42.9 MiB (1.00x / 2.02x) |
| kostya/brainfuck | 23.2 MiB (0.23x / 1.22x) | 19.5 MiB (0.19x / 1.02x) | 23.3 MiB (0.23x / 1.22x) | 24.7 MiB (0.24x / 1.30x) | 19.0 MiB (0.19x / 1.00x) | 24.2 MiB (0.24x / 1.27x) | 49.0 MiB (0.48x / 2.58x) | 101.5 MiB (1.00x / 5.33x) |
| kostya/matmul | 14.7 MiB (0.33x / 0.65x) | 15.0 MiB (0.34x / 0.67x) | 15.8 MiB (0.36x / 0.70x) | 17.0 MiB (0.39x / 0.76x) | 22.4 MiB (0.51x / 1.00x) | 14.5 MiB (0.33x / 0.65x) | 31.0 MiB (0.71x / 1.38x) | 43.9 MiB (1.00x / 1.96x) |
| kostya/primes | 13.8 MiB (0.33x / 0.66x) | 13.2 MiB (0.32x / 0.63x) | 15.1 MiB (0.37x / 0.72x) | 14.3 MiB (0.35x / 0.68x) | 21.0 MiB (0.51x / 1.00x) | 13.9 MiB (0.34x / 0.66x) | 19.0 MiB (0.46x / 0.90x) | 41.3 MiB (1.00x / 1.97x) |
| kostya/base64 | 19.5 MiB (0.40x / 0.92x) | 20.8 MiB (0.43x / 0.98x) | 54.5 MiB (1.13x / 2.56x) | 52.1 MiB (1.08x / 2.44x) | 21.3 MiB (0.44x / 1.00x) | 20.0 MiB (0.41x / 0.94x) | 64.1 MiB (1.32x / 3.01x) | 48.5 MiB (1.00x / 2.27x) |
| kostya/levenshtein | 22.4 MiB (0.54x / 0.99x) | 16.9 MiB (0.41x / 0.75x) | 19.7 MiB (0.48x / 0.88x) | 19.3 MiB (0.47x / 0.86x) | 22.5 MiB (0.54x / 1.00x) | 14.8 MiB (0.36x / 0.66x) | 101.3 MiB (2.44x / 4.50x) | 41.5 MiB (1.00x / 1.85x) |
| kostya/json_gen | 19.1 MiB (0.41x / 0.95x) | 14.4 MiB (0.31x / 0.72x) | 80.1 MiB (1.72x / 4.00x) | 95.5 MiB (2.05x / 4.77x) | 20.0 MiB (0.43x / 1.00x) | 19.4 MiB (0.42x / 0.97x) | 45.2 MiB (0.97x / 2.26x) | 46.6 MiB (1.00x / 2.33x) |
| kostya/collatz | 12.4 MiB (0.31x / 0.62x) | 12.1 MiB (0.30x / 0.60x) | 14.3 MiB (0.35x / 0.72x) | 14.1 MiB (0.35x / 0.70x) | 20.0 MiB (0.49x / 1.00x) | 13.0 MiB (0.32x / 0.65x) | 22.5 MiB (0.55x / 1.12x) | 40.7 MiB (1.00x / 2.03x) |
| larceny/triangl | 22.3 MiB (0.54x / 1.07x) | 19.2 MiB (0.47x / 0.92x) | 33.7 MiB (0.82x / 1.62x) | 36.0 MiB (0.88x / 1.73x) | 20.8 MiB (0.51x / 1.00x) | 23.7 MiB (0.58x / 1.14x) | 49.5 MiB (1.21x / 2.38x) | 41.0 MiB (1.00x / 1.97x) |
| larceny/array1 | 12.7 MiB (0.32x / 0.63x) | 12.2 MiB (0.30x / 0.60x) | 12.9 MiB (0.32x / 0.63x) | 13.6 MiB (0.34x / 0.67x) | 20.3 MiB (0.51x / 1.00x) | 13.1 MiB (0.33x / 0.64x) | 23.9 MiB (0.59x / 1.18x) | 40.2 MiB (1.00x / 1.98x) |
| larceny/deriv | 32.4 MiB (0.74x / 1.17x) | 30.9 MiB (0.70x / 1.11x) | 34.8 MiB (0.79x / 1.25x) | 31.8 MiB (0.72x / 1.14x) | 27.8 MiB (0.63x / 1.00x) | 40.3 MiB (0.92x / 1.45x) | 44.4 MiB (1.01x / 1.60x) | 43.9 MiB (1.00x / 1.58x) |
| larceny/diviter | 11.5 MiB (0.29x / 0.58x) | 11.5 MiB (0.29x / 0.58x) | 12.5 MiB (0.31x / 0.63x) | 12.5 MiB (0.31x / 0.63x) | 19.9 MiB (0.50x / 1.00x) | 13.0 MiB (0.32x / 0.65x) | 20.9 MiB (0.52x / 1.05x) | 40.1 MiB (1.00x / 2.01x) |
| larceny/divrec | 11.6 MiB (0.29x / 0.57x) | 11.5 MiB (0.29x / 0.56x) | 15.3 MiB (0.38x / 0.75x) | 13.8 MiB (0.34x / 0.68x) | 20.3 MiB (0.51x / 1.00x) | 13.0 MiB (0.33x / 0.64x) | 20.0 MiB (0.50x / 0.98x) | 40.1 MiB (1.00x / 1.97x) |
| larceny/gcbench | 89.8 MiB (1.49x / 4.41x) | 96.6 MiB (1.60x / 4.75x) | 127.1 MiB (2.11x / 6.24x) | 112.8 MiB (1.87x / 5.54x) | 20.4 MiB (0.34x / 1.00x) | 99.3 MiB (1.65x / 4.88x) | 51.3 MiB (0.85x / 2.52x) | 60.3 MiB (1.00x / 2.96x) |
| larceny/paraffins | 42.9 MiB (1.02x / 2.04x) | 24.4 MiB (0.58x / 1.16x) | 18.8 MiB (0.45x / 0.90x) | 17.0 MiB (0.40x / 0.81x) | 21.0 MiB (0.50x / 1.00x) | 15.5 MiB (0.37x / 0.74x) | 46.3 MiB (1.10x / 2.20x) | 42.1 MiB (1.00x / 2.00x) |
| larceny/pnpoly | 12.8 MiB (0.30x / 0.66x) | 14.2 MiB (0.33x / 0.74x) | 21.3 MiB (0.50x / 1.10x) | 18.1 MiB (0.43x / 0.94x) | 19.3 MiB (0.45x / 1.00x) | 15.0 MiB (0.35x / 0.78x) | 32.5 MiB (0.76x / 1.68x) | 42.5 MiB (1.00x / 2.20x) |
| larceny/puzzle | 24.0 MiB (0.59x / 1.07x) | 24.2 MiB (0.59x / 1.08x) | 33.6 MiB (0.83x / 1.49x) | 34.1 MiB (0.84x / 1.52x) | 22.5 MiB (0.55x / 1.00x) | 14.8 MiB (0.36x / 0.66x) | 31.3 MiB (0.77x / 1.39x) | 40.7 MiB (1.00x / 1.81x) |
| larceny/quicksort | 17.6 MiB (0.42x / 0.82x) | 15.0 MiB (0.36x / 0.70x) | 19.1 MiB (0.46x / 0.88x) | 18.0 MiB (0.43x / 0.83x) | 21.6 MiB (0.52x / 1.00x) | 13.2 MiB (0.32x / 0.61x) | 41.6 MiB (1.00x / 1.93x) | 41.5 MiB (1.00x / 1.92x) |
| larceny/ray | 14.1 MiB (0.33x / 0.69x) | 13.7 MiB (0.32x / 0.67x) | 24.2 MiB (0.56x / 1.19x) | 15.9 MiB (0.37x / 0.78x) | 20.4 MiB (0.47x / 1.00x) | 14.0 MiB (0.32x / 0.69x) | 43.4 MiB (1.00x / 2.12x) | 43.2 MiB (1.00x / 2.12x) |
| julia/parse_integers | 40.2 MiB (0.92x / 1.17x) | 25.3 MiB (0.58x / 0.73x) | 36.8 MiB (0.84x / 1.07x) | 25.1 MiB (0.57x / 0.73x) | 34.4 MiB (0.79x / 1.00x) | 46.9 MiB (1.07x / 1.36x) | 49.3 MiB (1.13x / 1.43x) | 43.8 MiB (1.00x / 1.27x) |
| julia/matrix_statistics | 21.3 MiB (0.46x / 0.63x) | 19.3 MiB (0.41x / 0.57x) | 43.6 MiB (0.93x / 1.28x) | 23.2 MiB (0.50x / 0.68x) | 34.0 MiB (0.73x / 1.00x) | 29.3 MiB (0.63x / 0.86x) | 53.5 MiB (1.15x / 1.57x) | 46.7 MiB (1.00x / 1.37x) |
| julia/iteration_pi_sum | 20.0 MiB (0.47x / 0.54x) | 16.8 MiB (0.39x / 0.45x) | 13.6 MiB (0.32x / 0.37x) | 14.0 MiB (0.33x / 0.38x) | 37.2 MiB (0.87x / 1.00x) | 23.5 MiB (0.55x / 0.63x) | 24.6 MiB (0.57x / 0.66x) | 43.0 MiB (1.00x / 1.16x) |
| julia/formatted_output | 60.0 MiB (1.37x / 1.81x) | 34.9 MiB (0.80x / 1.05x) | 64.0 MiB (1.47x / 1.93x) | 39.0 MiB (0.89x / 1.17x) | 33.2 MiB (0.76x / 1.00x) | 109.9 MiB (2.52x / 3.31x) | 66.8 MiB (1.53x / 2.01x) | 43.7 MiB (1.00x / 1.32x) |
| text/fast_diff | 23.7 MiB (0.42x / 1.13x) | 21.2 MiB (0.37x / 1.01x) | 42.5 MiB (0.75x / 2.02x) | 27.9 MiB (0.49x / 1.33x) | 21.0 MiB (0.37x / 1.00x) | 403.7 MiB (7.13x / 19.20x) | 257.7 MiB (4.55x / 12.25x) | 56.6 MiB (1.00x / 2.69x) |
| text/microdiff | 47.2 MiB (1.03x / 2.18x) | 34.1 MiB (0.75x / 1.57x) | 42.7 MiB (0.94x / 1.97x) | 36.6 MiB (0.80x / 1.69x) | 21.7 MiB (0.47x / 1.00x) | 70.9 MiB (1.55x / 3.27x) | 58.6 MiB (1.28x / 2.70x) | 45.7 MiB (1.00x / 2.11x) |
| text/spelling | 54.0 MiB (0.88x / 1.72x) | 55.2 MiB (0.90x / 1.75x) | 61.8 MiB (1.01x / 1.96x) | 63.3 MiB (1.03x / 2.01x) | 31.5 MiB (0.51x / 1.00x) | 97.5 MiB (1.59x / 3.10x) | 75.3 MiB (1.23x / 2.39x) | 61.3 MiB (1.00x / 1.95x) |
| text/hyphen | 28.4 MiB (0.54x / 0.53x) | 23.1 MiB (0.44x / 0.43x) | 39.2 MiB (0.75x / 0.73x) | 34.7 MiB (0.66x / 0.64x) | 53.9 MiB (1.03x / 1.00x) | 832.7 MiB (15.87x / 15.45x) | 100.4 MiB (1.91x / 1.86x) | 52.5 MiB (1.00x / 0.97x) |
| text/prettier_ast | 81.5 MiB (1.22x / 2.48x) | 66.2 MiB (0.99x / 2.02x) | 68.1 MiB (1.02x / 2.07x) | 53.8 MiB (0.81x / 1.64x) | 32.9 MiB (0.49x / 1.00x) | 153.6 MiB (2.31x / 4.68x) | 184.8 MiB (2.77x / 5.62x) | 66.6 MiB (1.00x / 2.03x) |
| text/text_search | 30.1 MiB (0.67x / 1.48x) | 20.0 MiB (0.44x / 0.98x) | 26.8 MiB (0.60x / 1.32x) | 24.4 MiB (0.54x / 1.20x) | 20.3 MiB (0.45x / 1.00x) | 34.4 MiB (0.76x / 1.69x) | 60.8 MiB (1.35x / 2.99x) | 45.1 MiB (1.00x / 2.22x) |
| text/three_way_merge | 47.9 MiB (0.68x / 2.32x) | 42.1 MiB (0.60x / 2.04x) | 51.4 MiB (0.73x / 2.49x) | 54.3 MiB (0.77x / 2.63x) | 20.6 MiB (0.29x / 1.00x) | 57.2 MiB (0.81x / 2.77x) | 68.4 MiB (0.97x / 3.31x) | 70.5 MiB (1.00x / 3.41x) |
| text/log_pipeline | 126.0 MiB (1.83x / 5.38x) | 27.3 MiB (0.40x / 1.17x) | 60.2 MiB (0.87x / 2.57x) | 47.2 MiB (0.69x / 2.02x) | 23.4 MiB (0.34x / 1.00x) | 52.5 MiB (0.76x / 2.24x) | 67.5 MiB (0.98x / 2.88x) | 68.8 MiB (1.00x / 2.94x) |
| text/jq_mix | 395.4 MiB (0.46x / 2.62x) | 390.1 MiB (0.45x / 2.59x) | 483.6 MiB (0.56x / 3.21x) | 475.9 MiB (0.55x / 3.15x) | 150.9 MiB (0.18x / 1.00x) | 2.96 GiB (3.53x / 20.12x) | 3.22 GiB (3.84x / 21.86x) | 859.5 MiB (1.00x / 5.70x) |
| text/jq_records | 50.3 MiB (0.44x / 0.43x) | 46.8 MiB (0.41x / 0.40x) | 49.3 MiB (0.43x / 0.42x) | 50.0 MiB (0.44x / 0.43x) | 116.8 MiB (1.02x / 1.00x) | 1.05 GiB (9.38x / 9.20x) | 762.4 MiB (6.65x / 6.53x) | 114.6 MiB (1.00x / 0.98x) |
| text/jq_bf | 24.7 MiB (0.21x / 0.22x) | 23.8 MiB (0.20x / 0.21x) | 32.8 MiB (0.28x / 0.29x) | 23.2 MiB (0.20x / 0.20x) | 113.6 MiB (0.97x / 1.00x) | 772.6 MiB (6.58x / 6.80x) | 272.9 MiB (2.32x / 2.40x) | 117.5 MiB (1.00x / 1.03x) |
| text/jq_tree | 665.4 MiB (2.14x / 4.30x) | 669.6 MiB (2.16x / 4.32x) | 669.0 MiB (2.15x / 4.32x) | 675.7 MiB (2.18x / 4.36x) | 154.9 MiB (0.50x / 1.00x) | 1.45 GiB (4.78x / 9.57x) | 1.82 GiB (5.99x / 12.00x) | 310.5 MiB (1.00x / 2.00x) |
| jetstream/cube3d | 257.9 MiB (4.72x / 11.39x) | 60.5 MiB (1.11x / 2.67x) | 81.5 MiB (1.49x / 3.60x) | 87.9 MiB (1.61x / 3.88x) | 22.6 MiB (0.41x / 1.00x) | 275.0 MiB (5.04x / 12.15x) | 43.7 MiB (0.80x / 1.93x) | 54.6 MiB (1.00x / 2.41x) |
| jetstream/navier_stokes | 26.3 MiB (0.52x / 1.14x) | 29.2 MiB (0.57x / 1.27x) | 62.5 MiB (1.23x / 2.71x) | 74.2 MiB (1.45x / 3.21x) | 23.1 MiB (0.45x / 1.00x) | 162.8 MiB (3.19x / 7.05x) | 46.0 MiB (0.90x / 1.99x) | 51.0 MiB (1.00x / 2.21x) |
| jetstream/splay | 211.4 MiB (1.45x / 2.45x) | 193.0 MiB (1.33x / 2.24x) | 222.9 MiB (1.53x / 2.58x) | 218.2 MiB (1.50x / 2.53x) | 86.3 MiB (0.59x / 1.00x) | 235.4 MiB (1.62x / 2.73x) | 317.7 MiB (2.18x / 3.68x) | 145.4 MiB (1.00x / 1.69x) |
| jetstream/hashmap | 46.2 MiB (0.87x / 1.96x) | 32.9 MiB (0.62x / 1.39x) | 66.7 MiB (1.26x / 2.82x) | 86.9 MiB (1.64x / 3.68x) | 23.6 MiB (0.45x / 1.00x) | 88.3 MiB (1.67x / 3.74x) | 126.4 MiB (2.38x / 5.35x) | 53.0 MiB (1.00x / 2.24x) |
| jetstream/crypto_sha1 | 29.6 MiB (0.66x / 1.52x) | 21.2 MiB (0.47x / 1.09x) | 66.3 MiB (1.47x / 3.41x) | 32.6 MiB (0.72x / 1.67x) | 19.5 MiB (0.43x / 1.00x) | 21.7 MiB (0.48x / 1.12x) | 73.6 MiB (1.64x / 3.78x) | 45.0 MiB (1.00x / 2.31x) |
| jetstream/raytrace3d | 53.1 MiB (1.01x / 2.32x) | 52.4 MiB (1.00x / 2.30x) | 55.1 MiB (1.05x / 2.41x) | 40.2 MiB (0.77x / 1.76x) | 22.8 MiB (0.44x / 1.00x) | 125.8 MiB (2.41x / 5.51x) | 175.8 MiB (3.36x / 7.70x) | 52.3 MiB (1.00x / 2.29x) |
