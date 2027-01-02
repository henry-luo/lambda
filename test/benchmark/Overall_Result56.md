# Lambda Benchmark Results: Result56

- **Date:** 2027-01-01
- **Platform:** Darwin arm64
- **Lambda commit:** `b23d77fc0002746859e7e098c9decba4d9d882c9`
- **Lambda build:** archived release binary `test/benchmark/exe/lambda-v56-b23d77fc00` (30,162,408 bytes)
- **Instrumentation check:** passed
- **Test262 baseline:** 40,261 / 40,261 passed in 36.10s (harness time; required pre-benchmark gate)
- **Test262 phases:** prep 0.0s; batch 36.1s (batched 33.3s: sync 28.6s, async 4.6s; non-batched 2.8s); retry 0.0s; partial 0.0s; timing 0.0s; memory 0.0s; eval 0.0s
- **Node.js:** v22.13.0
- **Julia microbenchmark suite:** every language uses one complete warmup, then one measured workload; formatted-output timing includes synchronous null-sink writes.
- **QuickJS:** 2026-06-04
- **Methodology:** 3 run(s) per benchmark, median of self-reported `__TIMING__` milliseconds, timeout 180s per run; suites run in order `r7rs -> awfy -> beng -> kostya -> larceny -> julia -> text -> jetstream` with a 10s idle gap between suites
- **Range notation:** repeated-run timing cells are `median [minimum–maximum]`; single-run cells show the one measured value; the complete ordered sample set is retained in the result JSON's status detail.
- **Engines in this report:** MIR (untyped), MIR (typed), C2MIR, LambdaJS, Node.js
- **Results source:** `test/benchmark/benchmark_results_v56.json`
- **Separately measured:** Node.js measured on 2027-01-01, 3 run(s) from `test/benchmark/benchmark_results_v56_node_awfy.json` on Lambda commit `b23d77fc00`. AWFY Node.js rows remeasured with the checked-in *_bundle.js workloads, matching LambdaJS, QuickJS and existing memory mode. Time mode previously used external require wrappers: the initial checkout lacked their sources, and unmodified upstream NBody and Richards do not match the adapted workloads. The timing runner now shares its existing bundle selection with Node.js. All 14 Node.js rows and their wall timings are replaced by three passing samples on pinned Node v22.13.0; other cells retain the original standard-run provenance.
- **MIR columns:** untyped and typed; `*` means the typed column reuses the untyped result because no typed source exists

JetStream JavaScript-engine wrappers run each benchmark's own `Benchmark.runIteration()` workload — the loop count is read from the file itself (nbody/cube3d/raytrace3d 8, richards/splay 50, crypto_sha1 25, deltablue 20, navier_stokes 15, hashmap 1). Each Lambda `.ls` port implements exactly one `runIteration()`, so every engine times the same work. A previous revision hard-coded 8 repeats for every file, which made the JS engines run 8/50 of Lambda's work on richards and splay, and 8x too much on the former single-frame Navier workload and hashmap. Navier now times all 15 frames and checks checksum 77; older snapshots that timed one JS frame require a fresh measurement for comparison.

C2MIR and Go are native statically typed ports of the same workloads, present as a reference bound rather than as Lambda execution paths. The C2MIR column is **not** the retired `lambda --c2mir` transpiler: it is the C port run through MIR's own C frontend (`lambda/mir/c2m`), so its emitted MIR can be read side by side with Lambda's. Both native columns report workload-only `__TIMING__` milliseconds like every other engine — the C ports are compiled alongside `test/benchmark/c2mir/bench_timer_main.c` under `-Dmain=`, keeping c2m's own parse and JIT time outside the measurement, and the Go ports time the body inside `bench.Run`, excluding Go process startup. Each port asserts the same expected result as the `.ls` it mirrors. C2MIR coverage is partial by design (see `C2MIR_COVERAGE.md`); rows marked `not_recorded` are duplicate benchmark names whose canonical row lives in another suite.

---

## Part 1 — Execution time (self-reported)

Each engine's own `__TIMING__` figure: the timed workload only, with process startup and prior build steps excluded. Runtime compilation performed during the workload is included. This is the historical series, comparable back through Result18, the MIR columns pin `LAMBDA_EXEC_BACKEND=jit`, and LambdaJS pins `JS_EXEC_BACKEND=mir`.

### Summary

| Suite | Total | Timed MIR (untyped) | Timed MIR (typed) | Timed C2MIR | Timed LambdaJS | Timed Node.js | MIR (untyped)/Node geo | MIR (typed)/Node geo | C2MIR/Node geo | LambdaJS/Node geo |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| R7RS | 10 | 10 | 9 | 10 | 10 | 10 | 0.11x | 0.15x | 0.19x | 0.74x |
| AWFY | 14 | 14 | 14 | 14 | 14 | 14 | 1.05x | 0.47x | 0.14x | 52.3x |
| BENG | 8 | 8 | 8 | 8 | 8 | 8 | 0.17x | 0.13x | 0.11x | 3.38x |
| KOSTYA | 7 | 7 | 7 | 7 | 7 | 7 | 0.49x | 0.33x | 0.21x | 0.65x |
| LARCENY | 11 | 11 | 11 | 11 | 11 | 11 | 0.47x | 0.34x | 0.32x | 1.43x |
| Julia microbenchmarks | 4 | 4 | 4 | 4 | 4 | 4 | 1.88x | 1.21x | 0.33x | 2.19x |
| JetStream | 6 | 4 | 5 | 6 | 6 | 6 | 11.4x | 2.81x | 0.23x | 14.4x |
| Text | 12 | 12 | 12 | 11 | 12 | 12 | 1.96x | 1.10x | 0.51x | 11.9x |
| **Overall** | 72 | 70 | 70 | 71 | 72 | 72 | 0.66x | 0.45x | 0.23x | 4.73x |

### Population Accounting

The historical subset contains only suite/benchmark pairs recorded in `benchmark_results_v38.json`. Newer workloads appear only in the complete suite. Compare geomeans using the same row set and successful coverage.

| Population | Rows | MIR (typed)/Node geo | MIR (untyped)/Node geo | MIR (typed)/C2MIR geo | C2MIR matched rows |
|---|---:|---:|---:|---:|---:|
| shared with Result38 | 63 | 0.41x | 0.61x | 2.00x | 62 |
| complete current suite | 72 | 0.45x | 0.66x | 1.82x | 70 |

> The benchmark runner keeps one canonical row for each known duplicate workload, so no reporting deduplication is required.
> Ratio < 1.0 means the engine is faster than Node.js on matched timed rows; ratio > 1.0 means Node.js is faster.

---

## Distance to the Static Ceiling

How far MIR (typed) is from the same workload written in a statically typed language. These columns are a reference bound, not another Lambda execution path: they say what is still on the table, and C2MIR is the sharper of the two because it shares MIR's code generator, so a gap there is attributable to Lambda's front end rather than to the backend.

- **MIR (typed) / C2MIR geomean:** 1.82x over 70 of 72 rows

**Widest gaps vs C2MIR**

| Benchmark | MIR (typed) | C2MIR | MIR (typed)/C2MIR |
|---|---:|---:|---:|
| jetstream/hashmap | 4.96s | 2.62 | 1892x |
| kostya/base64 | 7.80 | 0.478 | 16.3x |
| awfy/deltablue | 15.9 | 1.05 | 15.1x |
| julia/parse_integers | 26.8 | 1.87 | 14.4x |
| text/microdiff | 28.3 | 2.11 | 13.4x |
| awfy/cd | 147.9 | 13.4 | 11.0x |
| text/prettier_ast | 362.4 | 36.9 | 9.83x |
| jetstream/crypto_sha1 | 21.5 | 2.35 | 9.12x |
| jetstream/cube3d | 3.24 | 0.385 | 8.42x |
| awfy/havlak | 427.7 | 54.3 | 7.88x |
| beng/pidigits | 0.328 | 0.043 | 7.63x |
| julia/formatted_output | 41.9 | 7.07 | 5.93x |

---

### Notable Results

- Missing timings: **4** cells
- MIR (untyped) missing: jetstream/cube3d (exit_1), jetstream/navier_stokes (exit_1)
- MIR (typed) missing: jetstream/splay (exit_1)
- C2MIR missing: text/spelling (missing_port)

#### Largest LambdaJS / Node.js Ratios

| Benchmark | LambdaJS | Node.js | Ratio |
|---|---:|---:|---:|
| awfy/queens | 265.5 | 0.572 | 464x |
| awfy/permute | 104.8 | 0.727 | 144x |
| awfy/json | 305.1 | 2.68 | 114x |
| awfy/list | 32.6 | 0.365 | 89.3x |
| awfy/deltablue | 790.6 | 10.2 | 77.3x |
| awfy/bounce | 42.7 | 0.603 | 70.8x |
| awfy/richards | 446.7 | 7.20 | 62.0x |
| awfy/nbody | 283.4 | 5.06 | 56.0x |

#### LambdaJS Faster Than Node.js

| Benchmark | LambdaJS | Node.js | Ratio |
|---|---:|---:|---:|
| larceny/ray | 0.370 | 3.25 | 0.11x |
| r7rs/sumfp | 0.152 | 0.947 | 0.16x |
| kostya/collatz | 202.3 | 1.13s | 0.18x |
| larceny/array1 | 0.498 | 2.10 | 0.24x |
| r7rs/sum | 0.502 | 1.50 | 0.34x |
| r7rs/fib | 0.969 | 1.96 | 0.49x |
| r7rs/fibfp | 0.969 | 1.89 | 0.51x |
| r7rs/ack | 7.13 | 13.3 | 0.54x |

### R7RS

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| fib | recursive | 0.553 [0.544–0.554] | 0.532 [0.530–0.548] | 1.00 [0.997–1.03] | 0.969 [0.964–1.00] | 1.96 [1.93–6.72] | 0.28x | 0.27x | 0.51x | 0.49x |
| fibfp | recursive | 0.525 [0.501–0.535] | 0.529 [0.497–0.546] | 1.01 [0.997–1.05] | 0.969 [0.965–1.02] | 1.89 [1.86–1.90] | 0.28x | 0.28x | 0.53x | 0.51x |
| tak | recursive | 0.067 [0.067–0.068] | 0.067 [0.066–0.069] | 0.112 [0.105–0.113] | 0.616 [0.601–0.619] | 0.743 [0.731–0.748] | 0.09x | 0.09x | 0.15x | 0.83x |
| cpstak | closure | 0.134 [0.134–0.136] | 0.137 [0.131–0.142] | 0.220 [0.207–0.223] | 0.710 [0.694–0.716] | 1.13 [1.13–1.16] | 0.12x | 0.12x | 0.19x | 0.63x |
| sum | iterative | 0.092 [0.092–0.093] | 0.092 [0.091–0.093] | 0.253 [0.252–0.254] | 0.502 [0.485–0.502] | 1.50 [1.47–2.08] | 0.06x | 0.06x | 0.17x | 0.34x |
| sumfp | iterative | 0.001 [0.001–0.002] | 0.000 [0.000–0.000] | 0.070 [0.070–0.071] | 0.152 [0.151–0.188] | 0.947 [0.939–1.85] | 0.001x | 0.000x | 0.07x | 0.16x |
| nqueens | backtrack | 0.876 [0.847–0.877] | 0.640 [0.628–0.667] | 0.455 [0.453–0.460] | 9.19 [9.12–9.25] | 1.75 [1.74–2.64] | 0.50x | 0.37x | 0.26x | 5.26x |
| fft | numeric | 0.220 [0.216–0.223] | 0.052 [0.050–0.098] | 0.022 [0.020–0.023] | 2.13 [2.09–2.14] | 1.52 [1.49–1.55] | 0.14x | 0.03x | 0.01x | 1.40x |
| mbrot | numeric | 0.410 [0.408–0.415] | 0.433 [0.425–0.459] | 0.367 [0.361–0.368] | 3.73 [3.65–3.75] | 2.02 [1.97–2.08] | 0.20x | 0.21x | 0.18x | 1.85x |
| ack | recursive | 4.98 [4.97–5.11] | 4.97 [4.96–5.16] | 10.7 [10.4–11.2] | 7.13 [7.07–7.14] | 13.3 [13.2–13.8] | 0.37x | 0.37x | 0.80x | 0.54x |

### AWFY

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| sieve | micro | 0.031 [0.024–0.037] | 0.021 [0.021–0.022] | 0.014 [0.014–0.015] | 9.22 [9.07–9.29] | 0.369 [0.363–0.372] | 0.08x | 0.06x | 0.04x | 25.0x |
| permute | micro | 0.149 [0.148–0.154] | 0.078 [0.076–0.079] | 0.022 [0.022–0.023] | 104.8 [104.6–120.7] | 0.727 [0.715–0.743] | 0.20x | 0.11x | 0.03x | 144x |
| queens | micro | 0.145 [0.138–0.172] | 0.026 [0.025–0.028] | 0.019 [0.018–0.021] | 265.5 [262.1–278.9] | 0.572 [0.560–0.574] | 0.25x | 0.05x | 0.03x | 464x |
| towers | micro | 0.288 [0.286–0.298] | 0.148 [0.147–0.152] | 0.027 [0.027–0.029] | 53.2 [50.4–66.7] | 1.03 [1.03–1.05] | 0.28x | 0.14x | 0.03x | 51.8x |
| bounce | micro | 0.063 [0.061–0.064] | 0.040 [0.039–0.040] | 0.022 [0.021–0.023] | 42.7 [42.0–43.0] | 0.603 [0.602–0.848] | 0.10x | 0.07x | 0.04x | 70.8x |
| list | micro | 0.179 [0.173–0.179] | 0.084 [0.083–0.087] | 0.020 [0.020–0.023] | 32.6 [32.2–32.7] | 0.365 [0.360–0.385] | 0.49x | 0.23x | 0.05x | 89.3x |
| storage | micro | 0.373 [0.357–0.383] | 0.361 [0.353–0.369] | 0.161 [0.094–0.168] | 17.1 [17.1–17.2] | 0.579 [0.574–0.598] | 0.64x | 0.62x | 0.28x | 29.6x |
| mandelbrot | compute | 18.9 [18.7–19.1] | 18.9 [18.8–18.9] | 18.8 [18.5–19.0] | 36.4 [34.0–40.0] | 20.0 [19.9–20.1] | 0.95x | 0.94x | 0.94x | 1.82x |
| nbody | compute | 2.22 [2.21–2.40] | 1.42 [1.41–1.43] | 1.31 [1.30–1.32] | 283.4 [280.6–283.4] | 5.06 [4.94–5.80] | 0.44x | 0.28x | 0.26x | 56.0x |
| richards | macro | 462.6 [460.5–463.7] | 115.3 [114.9–116.6] | 21.0 [20.1–21.9] | 446.7 [442.7–446.8] | 7.20 [7.16–16.3] | 64.2x | 16.0x | 2.92x | 62.0x |
| json | macro | 2.71 [2.66–2.71] | 1.07 [1.06–1.12] | 0.354 [0.317–0.429] | 305.1 [304.8–308.7] | 2.68 [2.61–2.71] | 1.01x | 0.40x | 0.13x | 114x |
| deltablue | macro | 33.9 [33.9–34.4] | 15.9 [15.8–16.8] | 1.05 [1.05–1.07] | 790.6 [752.7–799.0] | 10.2 [10.2–13.4] | 3.32x | 1.56x | 0.10x | 77.3x |
| havlak | macro | 4.75s [4.65s–4.83s] | 427.7 [423.7–430.6] | 54.3 [51.1–54.9] | 2.76s [2.74s–2.88s] | 80.7 [79.8–82.5] | 58.9x | 5.30x | 0.67x | 34.2x |
| cd | macro | 299.3 [297.6–320.3] | 147.9 [147.7–147.9] | 13.4 [13.3–13.7] | 1.20s [1.20s–1.27s] | 32.1 [31.5–32.2] | 9.33x | 4.61x | 0.42x | 37.3x |

### BENG

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| binarytrees | allocation | 3.02 [2.98–3.85] | 1.89 [1.80–1.96] | 4.63 [4.58–5.24] | 8.36 [8.29–8.38] | 3.75 [3.75–3.80] | 0.80x | 0.50x | 1.23x | 2.23x |
| fannkuch | permutation | 0.309 [0.299–0.311] | 0.250 [0.241–0.252] | 0.135 [0.128–0.136] | 26.5 [26.5–26.6] | 3.65 [3.54–3.72] | 0.08x | 0.07x | 0.04x | 7.27x |
| fasta | generation | 0.444 [0.419–0.452] | 0.312 [0.290–0.331] | 0.219 [0.210–0.243] | 11.9 [11.5–12.3] | 5.50 [5.38–5.53] | 0.08x | 0.06x | 0.04x | 2.17x |
| knucleotide | hashing | 0.384 [0.383–1.20] | 0.279 [0.273–0.305] | 0.235 [0.229–0.244] | 22.3 [22.1–34.0] | 4.50 [4.29–4.76] | 0.09x | 0.06x | 0.05x | 4.96x |
| pidigits | bignum | 0.365 [0.362–0.399] | 0.328 [0.317–0.339] | 0.043 [0.042–0.043] | 1.07 [1.05–1.12] | 1.68 [1.68–1.75] | 0.22x | 0.19x | 0.03x | 0.64x |
| regexredux | regex | 0.684 [0.681–0.700] | 0.637 [0.628–0.670] | 1.00 [0.933–1.02] | 2.86 [2.77–2.90] | 2.28 [2.13–2.81] | 0.30x | 0.28x | 0.44x | 1.26x |
| revcomp | string | 0.525 [0.521–0.574] | 0.405 [0.387–0.437] | 0.376 [0.314–0.379] | 11.0 [10.8–11.8] | 3.01 [2.97–3.15] | 0.17x | 0.13x | 0.12x | 3.66x |
| spectralnorm | numeric | 0.277 [0.263–0.279] | 0.239 [0.235–0.247] | 0.317 [0.293–0.323] | 83.9 [83.7–84.8] | 2.53 [2.51–2.64] | 0.11x | 0.09x | 0.13x | 33.1x |

### KOSTYA

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| brainfuck | interpreter | 75.2 [74.6–77.2] | 58.8 [58.7–59.1] | 21.6 [21.2–22.1] | 44.2 [42.3–44.5] | 39.5 [38.1–39.9] | 1.90x | 1.49x | 0.55x | 1.12x |
| matmul | numeric | 4.08 [4.07–4.17] | 4.08 [4.01–4.14] | 5.46 [5.41–5.51] | 8.09 [7.80–8.16] | 13.7 [13.5–14.3] | 0.30x | 0.30x | 0.40x | 0.59x |
| primes | numeric | 1.66 [1.65–1.66] | 0.893 [0.858–0.895] | 1.44 [1.35–1.44] | 2.94 [2.91–3.02] | 4.13 [4.12–4.49] | 0.40x | 0.22x | 0.35x | 0.71x |
| base64 | string | 6.11 [6.06–6.35] | 7.80 [7.74–7.89] | 0.478 [0.477–0.481] | 11.7 [11.6–11.8] | 16.4 [16.1–63.4] | 0.37x | 0.47x | 0.03x | 0.71x |
| levenshtein | string | 3.47 [3.27–3.57] | 1.14 [1.13–1.15] | 0.749 [0.747–0.763] | 3.07 [2.96–3.12] | 3.62 [3.58–3.81] | 0.96x | 0.32x | 0.21x | 0.85x |
| json_gen | data | 3.60 [3.55–3.61] | 1.20 [1.20–1.24] | 1.28 [1.18–1.28] | 4.81 [4.69–4.86] | 5.14 [5.03–5.20] | 0.70x | 0.23x | 0.25x | 0.94x |
| collatz | numeric | 144.3 [143.8–144.9] | 143.1 [142.9–143.6] | 184.3 [184.3–184.9] | 202.3 [201.7–217.1] | 1.13s [1.13s–1.22s] | 0.13x | 0.13x | 0.16x | 0.18x |

### LARCENY

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| triangl | search | 547.3 [542.4–550.2] | 284.4 [274.4–293.0] | 49.4 [49.3–49.6] | 117.3 [117.3–117.5] | 63.3 [63.0–64.1] | 8.65x | 4.50x | 0.78x | 1.85x |
| array1 | array | 0.113 [0.110–0.119] | 0.100 [0.099–0.109] | 0.262 [0.250–0.285] | 0.498 [0.468–0.500] | 2.10 [1.92–2.17] | 0.05x | 0.05x | 0.12x | 0.24x |
| deriv | symbolic | 15.1 [14.8–15.3] | 5.07 [5.06–5.22] | 3.09 [3.02–3.12] | 46.6 [46.4–47.6] | 3.31 [3.30–3.34] | 4.57x | 1.53x | 0.93x | 14.1x |
| diviter | iterative | 195.8 [195.3–195.9] | 195.1 [193.9–195.1] | 225.6 [225.6–226.7] | 458.8 [458.6–459.5] | 435.6 [403.3–445.7] | 0.45x | 0.45x | 0.52x | 1.05x |
| divrec | recursive | 0.792 [0.792–0.802] | 0.808 [0.683–0.816] | 4.30 [4.28–4.36] | 4.13 [4.13–4.17] | 7.33 [7.19–7.36] | 0.11x | 0.11x | 0.59x | 0.56x |
| gcbench | allocation | 94.7 [92.4–98.2] | 60.8 [60.5–68.8] | 110.3 [108.5–112.9] | 95.4 [84.8–96.4] | 21.8 [21.4–21.8] | 4.35x | 2.79x | 5.07x | 4.38x |
| paraffins | combinat | 0.230 [0.229–0.257] | 0.074 [0.074–0.077] | 0.038 [0.037–0.042] | 4.97 [4.86–5.03] | 0.908 [0.902–0.947] | 0.25x | 0.08x | 0.04x | 5.48x |
| pnpoly | numeric | 1.69 [1.65–1.70] | 1.57 [1.52–1.59] | 1.64 [1.60–1.67] | 12.1 [11.9–12.2] | 4.81 [4.73–8.92] | 0.35x | 0.33x | 0.34x | 2.51x |
| puzzle | search | 3.81 [3.76–3.92] | 3.94 [3.85–3.95] | 1.11 [1.09–1.14] | 5.07 [4.88–5.11] | 3.20 [3.16–3.27] | 1.19x | 1.23x | 0.35x | 1.58x |
| quicksort | sorting | 0.229 [0.222–0.237] | 0.218 [0.217–0.219] | 0.200 [0.200–0.203] | 1.94 [1.94–2.05] | 1.56 [1.54–1.58] | 0.15x | 0.14x | 0.13x | 1.25x |
| ray | numeric | 0.106 [0.102–0.114] | 0.110 [0.106–0.117] | 0.132 [0.126–0.134] | 0.370 [0.352–0.374] | 3.25 [3.17–3.25] | 0.03x | 0.03x | 0.04x | 0.11x |

### Julia microbenchmarks

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| parse_integers | conversion | 47.8 [47.4–48.7] | 26.8 [26.5–27.1] | 1.87 [1.82–1.92] | 39.4 [39.4–39.9] | 11.4 [11.4–11.5] | 4.18x | 2.35x | 0.16x | 3.45x |
| matrix_statistics | numeric | 23.5 [23.1–23.5] | 16.4 [16.0–16.9] | 7.79 [7.76–7.89] | 53.3 [52.5–56.4] | 18.0 [17.9–18.4] | 1.30x | 0.91x | 0.43x | 2.95x |
| iteration_pi_sum | numeric | 3.09 [3.02–3.11] | 3.05 [3.05–3.12] | 2.89 [2.87–3.02] | 2.56 [2.55–2.62] | 4.08 [3.92–4.09] | 0.76x | 0.75x | 0.71x | 0.63x |
| formatted_output | io | 96.0 [95.2–99.7] | 41.9 [41.5–42.8] | 7.07 [6.97–7.24] | 111.9 [103.3–120.0] | 31.4 [31.1–31.4] | 3.06x | 1.33x | 0.23x | 3.56x |

### JetStream

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| cube3d | 3d | --- | 3.24 [3.21–3.30] | 0.385 [0.384–0.389] | 361.7 [351.1–376.0] | 16.3 [15.9–16.4] | --- | 0.20x | 0.02x | 22.2x |
| navier_stokes | numeric | --- | 101.3 [101.0–102.0] | 28.9 [28.9–29.3] | 609.9 [596.4–617.5] | 42.9 [42.7–43.0] | --- | 2.36x | 0.67x | 14.2x |
| splay | data | 187.6 [186.2–189.5] | --- | 22.5 [22.3–26.5] | 79.2 [78.2–79.7] | 16.7 [16.4–16.9] | 11.2x | --- | 1.35x | 4.74x |
| hashmap | data | 4.78s [4.74s–4.80s] | 4.96s [4.95s–4.99s] | 2.62 [2.59–2.64] | 430.8 [424.6–454.8] | 13.5 [13.4–13.7] | 354x | 367x | 0.19x | 31.9x |
| crypto_sha1 | crypto | 20.0 [19.6–20.1] | 21.5 [21.3–21.7] | 2.35 [2.25–2.43] | 29.0 [28.2–29.4] | 7.35 [7.23–7.37] | 2.73x | 2.92x | 0.32x | 3.94x |
| raytrace3d | 3d | 24.4 [24.3–24.5] | 5.38 [5.35–5.44] | 1.75 [1.73–1.75] | 734.4 [729.9–736.4] | 15.6 [15.5–15.7] | 1.57x | 0.35x | 0.11x | 47.2x |

### Text

| Benchmark | Category | MIR (untyped) (ms) | MIR (typed) (ms) | C2MIR (ms) | LambdaJS (ms) | Node.js (ms) | MIR (untyped)/Node | MIR (typed)/Node | C2MIR/Node | LambdaJS/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| fast_diff | text-diff | 37.7 [37.4–39.9] | 39.8 [38.9–39.9] | 10.5 [10.3–10.8] | 637.8 [629.7–655.3] | 34.2 [33.5–34.3] | 1.10x | 1.16x | 0.31x | 18.6x |
| microdiff | data-diff | 31.1 [30.3–31.3] | 28.3 [27.8–28.5] | 2.11 [2.11–2.12] | 215.4 [214.3–304.2] | 14.0 [13.9–14.9] | 2.22x | 2.02x | 0.15x | 15.4x |
| spelling | spelling | 463.1 [458.7–466.2] | 468.8 [460.9–470.9] | --- | 7.06 [6.91–7.12] | 1.41 [1.41–1.43] | 329x | 333x | --- | 5.01x |
| hyphen | hyphenation | 56.5 [55.5–57.3] | 7.50 [7.44–7.59] | 1.28 [1.27–1.44] | 50.5 [49.6–51.4] | 5.69 [5.62–5.88] | 9.93x | 1.32x | 0.22x | 8.88x |
| prettier_ast | formatting | 547.8 [547.1–551.7] | 362.4 [361.3–365.0] | 36.9 [35.9–79.5] | 707.8 [705.0–709.5] | 86.2 [85.9–86.7] | 6.35x | 4.20x | 0.43x | 8.21x |
| text_search | search | 4.12s [4.12s–4.17s] | 1.49s [1.49s–1.58s] | 436.7 [436.2–438.8] | 4.17s [4.15s–4.22s] | 708.3 [705.8–708.6] | 5.82x | 2.11x | 0.62x | 5.88x |
| three_way_merge | merge | 1.92s [1.88s–2.00s] | 1.36s [1.36s–1.44s] | 2.35s [2.33s–2.41s] | 1.33s [1.33s–1.44s] | 848.8 [842.5–851.2] | 2.26x | 1.60x | 2.77x | 1.57x |
| log_pipeline | log-processing | 3.74s [3.65s–3.79s] | 515.0 [511.9–587.0] | 527.5 [527.4–527.9] | 3.91s [3.83s–3.93s] | 812.9 [811.9–814.5] | 4.60x | 0.63x | 0.65x | 4.81x |
| jq_mix | jq-breadth | 2.01s [2.00s–2.06s] | 1.86s [1.85s–1.96s] | 958.3 [928.8–992.0] / λ-VM --- | 146.44s [145.49s–146.87s] | 3.54s [3.50s–3.55s] | 0.57x | 0.52x | 0.27x | 41.3x |
| jq_records | jq-data | 310.6 [308.6–314.8] | 333.8 [332.5–334.5] | 935.1 [909.8–1.01s] / λ-VM --- | 41.73s [41.67s–41.89s] | 1.78s [1.77s–1.80s] | 0.17x | 0.19x | 0.52x | 23.4x |
| jq_bf | jq-interpreter | 121.7 [120.3–122.4] | 38.8 [38.6–39.0] | 1.77s [1.77s–1.84s] / λ-VM --- | 119.50s [118.81s–121.15s] | 2.57s [2.57s–2.57s] | 0.05x | 0.02x | 0.69x | 46.5x |
| jq_tree | jq-paths | 1.04s [991.4–1.12s] | 1.05s [1.04s–1.16s] | 6.19s [6.19s–6.23s] / λ-VM --- | 172.59s [172.58s–173.01s] | 4.58s [4.56s–4.64s] | 0.23x | 0.23x | 1.35x | 37.7x |

---

## Part 2 — End-to-end time (wall clock, auto tier)

Wall clock from process invocation to exit, including **startup and compilation performed inside that process**. Build steps completed before invocation are excluded. The MIR and LambdaJS columns use the shipped auto tier -- no `LAMBDA_EXEC_BACKEND` or `JS_EXEC_BACKEND` override -- which is what `lambda.exe run script.ls` and `lambda.exe js script.js` actually do.

This set exists because the two questions are different. Part 1 asks how fast the compiled workload runs; part 2 asks how long it takes to run the script. Timing the auto tier under part 1's rules would charge Lambda for JIT compilation performed *inside* the measured region while crediting Node.js with a post-warmup figure -- comparing two different things. Process timing includes each engine's recorded warmup policy, workload and verification; separately added measurements are described above.

Same processes, where possible: the reference engines report their wall and `__TIMING__` figures from the *same* run, so parts 1 and 2 are two readings of one launch. The MIR and LambdaJS columns are re-run, because part 1 pins the compiled lane and part 2 must use the auto tier.

⚠ Short workloads are dominated by fixed process startup here, so a row whose part-1 time is a fraction of a millisecond says more about executable launch cost than about the language. Read part 2 by the longer rows.

### Summary

| Suite | Total | Timed MIR (untyped, auto) | Timed MIR (typed, auto) | Timed C2MIR | Timed LambdaJS (default) | Timed Node.js | MIR (untyped, auto)/Node geo | MIR (typed, auto)/Node geo | C2MIR/Node geo | LambdaJS (default)/Node geo |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| R7RS | 10 | 10 | 10 | 10 | 10 | 10 | 0.49x | 0.40x | 1.24x | 1.19x |
| AWFY | 14 | 14 | 14 | 14 | 14 | 14 | 1.51x | 1.15x | 1.22x | 5.09x |
| BENG | 8 | 8 | 8 | 8 | 8 | 8 | 0.44x | 0.40x | 1.26x | 1.15x |
| KOSTYA | 7 | 7 | 7 | 7 | 7 | 7 | 0.73x | 0.63x | 0.80x | 5.61x |
| LARCENY | 11 | 11 | 11 | 11 | 11 | 11 | 1.57x | 0.72x | 1.21x | 3.82x |
| Julia microbenchmarks | 4 | 4 | 4 | 4 | 4 | 4 | 1.22x | 1.06x | 1.44x | 12.0x |
| JetStream | 6 | 4 | 5 | 6 | 6 | 6 | 7.54x | 6.21x | 0.95x | 28.0x |
| Text | 12 | 12 | 12 | 11 | 12 | 12 | 1.49x | 1.02x | 0.86x | 23.1x |
| **Overall** | 72 | 70 | 71 | 71 | 72 | 72 | 1.13x | 0.85x | 1.10x | 5.30x |

> Ratio < 1.0 means the engine finished the whole run faster than Node.js.

### R7RS

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| fib | recursive | 14.2 [14.2–14.4] | 13.3 [13.0–13.5] | 44.9 [44.4–436.1] | 58.0 [57.0–78.5] | 35.7 [35.5–75.0] | 0.40x | 0.37x | 1.26x | 1.62x |
| fibfp | recursive | 15.2 [15.0–15.5] | 13.8 [13.6–14.0] | 43.1 [42.4–49.0] | 57.3 [57.1–57.5] | 34.6 [34.5–35.9] | 0.44x | 0.40x | 1.25x | 1.66x |
| tak | recursive | 12.4 [12.0–12.6] | 10.8 [10.5–10.8] | 46.7 [42.1–47.5] | 22.3 [22.2–22.5] | 34.0 [33.8–34.4] | 0.36x | 0.32x | 1.37x | 0.66x |
| cpstak | closure | 13.0 [12.9–13.2] | 11.0 [10.7–11.1] | 41.8 [41.7–41.9] | 26.1 [26.1–26.7] | 35.2 [33.7–35.5] | 0.37x | 0.31x | 1.19x | 0.74x |
| sum | iterative | 9.69 [9.55–9.73] | 9.97 [9.84–10.4] | 41.8 [41.6–43.8] | 20.0 [19.8–20.2] | 35.1 [34.5–35.5] | 0.28x | 0.28x | 1.19x | 0.57x |
| sumfp | iterative | 9.75 [9.28–9.75] | 9.61 [9.52–9.99] | 44.8 [42.1–48.3] | 15.8 [15.8–15.9] | 34.9 [33.5–35.1] | 0.28x | 0.28x | 1.28x | 0.45x |
| nqueens | backtrack | 48.8 [48.5–50.4] | 18.5 [18.5–18.7] | 50.6 [43.2–51.0] | 72.6 [70.8–73.1] | 35.5 [35.5–36.3] | 1.38x | 0.52x | 1.43x | 2.05x |
| fft | numeric | 28.5 [27.5–28.7] | 18.8 [18.8–19.1] | 41.9 [41.6–44.7] | 70.1 [68.9–71.1] | 35.7 [34.7–36.5] | 0.80x | 0.53x | 1.17x | 1.96x |
| mbrot | numeric | 20.6 [20.4–20.7] | 14.0 [12.8–14.4] | 42.0 [41.9–42.2] | 29.2 [29.1–29.3] | 35.6 [35.1–36.2] | 0.58x | 0.39x | 1.18x | 0.82x |
| ack | recursive | 34.0 [33.7–34.1] | 35.4 [34.9–35.7] | 52.9 [52.4–52.9] | 239.9 [238.9–240.9] | 47.2 [46.0–47.7] | 0.72x | 0.75x | 1.12x | 5.09x |

### AWFY

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| sieve | micro | 12.8 [12.6–13.5] | 12.1 [12.1–12.7] | 42.2 [41.5–43.0] | 15.0 [14.8–15.1] | 32.2 [32.1–33.2] | 0.40x | 0.38x | 1.31x | 0.47x |
| permute | micro | 20.7 [20.1–21.6] | 13.1 [13.0–13.3] | 43.6 [42.1–46.1] | 33.3 [33.3–34.0] | 31.9 [31.5–33.5] | 0.65x | 0.41x | 1.37x | 1.04x |
| queens | micro | 14.2 [14.0–14.3] | 16.0 [15.7–16.3] | 43.6 [42.5–46.3] | 56.7 [56.2–57.1] | 32.1 [31.8–33.5] | 0.44x | 0.50x | 1.36x | 1.77x |
| towers | micro | 18.3 [18.3–18.4] | 16.9 [16.4–16.9] | 41.6 [41.4–41.8] | 46.7 [46.5–48.3] | 32.3 [32.2–34.9] | 0.57x | 0.52x | 1.29x | 1.44x |
| bounce | micro | 13.7 [13.5–13.7] | 12.3 [11.4–12.6] | 41.9 [41.8–43.4] | 41.6 [41.1–41.8] | 32.0 [31.7–33.9] | 0.43x | 0.38x | 1.31x | 1.30x |
| list | micro | 13.8 [13.6–13.8] | 11.9 [11.9–12.1] | 42.9 [41.7–43.1] | 31.0 [30.5–31.6] | 32.5 [32.0–32.9] | 0.42x | 0.37x | 1.32x | 0.95x |
| storage | micro | 15.0 [15.0–15.4] | 14.0 [13.9–14.2] | 42.3 [41.7–43.1] | 27.4 [27.4–28.5] | 33.1 [31.8–34.0] | 0.45x | 0.42x | 1.28x | 0.83x |
| mandelbrot | compute | 31.3 [31.3–31.6] | 31.7 [31.6–31.8] | 60.7 [60.2–72.5] | 5.73s [5.65s–5.73s] | 51.5 [51.3–52.1] | 0.61x | 0.62x | 1.18x | 111x |
| nbody | compute | 126.9 [125.1–127.7] | 57.1 [56.5–57.9] | 48.9 [44.4–51.7] | 391.0 [384.0–391.1] | 37.7 [37.5–62.0] | 3.36x | 1.51x | 1.30x | 10.4x |
| richards | macro | 424.3 [414.0–444.1] | 251.7 [250.7–268.8] | 65.5 [63.8–67.1] | 750.3 [746.1–757.8] | 63.2 [42.7–100.3] | 6.71x | 3.98x | 1.04x | 11.9x |
| json | macro | 36.7 [36.4–36.9] | 30.8 [30.3–32.4] | 55.4 [51.5–103.8] | 229.3 [225.2–229.9] | 38.1 [37.6–40.1] | 0.96x | 0.81x | 1.45x | 6.02x |
| deltablue | macro | 295.7 [286.5–301.8] | 230.3 [230.2–239.3] | 50.3 [49.5–59.6] | 707.2 [697.6–710.6] | 43.6 [43.5–65.2] | 6.78x | 5.28x | 1.15x | 16.2x |
| havlak | macro | 7.84s [7.75s–8.06s] | 2.89s [2.76s–2.90s] | 104.4 [101.9–113.8] | 10.51s [10.44s–10.57s] | 116.5 [115.7–119.0] | 67.3x | 24.8x | 0.90x | 90.2x |
| cd | macro | 679.5 [677.6–690.9] | 484.6 [483.2–509.3] | 62.7 [61.9–65.2] | 3.43s [3.36s–3.45s] | 66.3 [65.9–67.2] | 10.3x | 7.31x | 0.95x | 51.7x |

### BENG

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| binarytrees | allocation | 21.1 [21.1–21.6] | 18.4 [17.7–18.5] | 46.0 [45.6–53.2] | 51.1 [50.7–51.6] | 36.1 [35.4–36.3] | 0.59x | 0.51x | 1.27x | 1.42x |
| fannkuch | permutation | 26.7 [25.8–27.3] | 18.4 [17.9–18.4] | 41.6 [41.2–42.4] | 66.1 [64.6–66.8] | 33.7 [33.5–34.8] | 0.79x | 0.54x | 1.23x | 1.96x |
| fasta | generation | 15.4 [14.8–15.8] | 15.1 [14.7–15.1] | 41.0 [40.6–53.2] | 36.9 [36.9–38.3] | 36.3 [35.8–37.3] | 0.42x | 0.42x | 1.13x | 1.02x |
| knucleotide | hashing | 19.8 [19.5–20.1] | 15.3 [15.1–15.4] | 45.0 [43.4–47.8] | 48.6 [47.3–49.9] | 35.8 [35.4–36.0] | 0.55x | 0.43x | 1.26x | 1.36x |
| pidigits | bignum | 8.74 [8.56–9.28] | 9.47 [9.33–9.62] | 43.7 [42.8–46.0] | 15.3 [15.2–15.5] | 31.7 [31.3–32.0] | 0.28x | 0.30x | 1.38x | 0.48x |
| regexredux | regex | 9.20 [9.07–9.65] | 9.19 [8.89–9.50] | 45.4 [43.3–47.5] | 15.5 [15.4–15.7] | 36.2 [33.7–46.4] | 0.25x | 0.25x | 1.25x | 0.43x |
| revcomp | string | 11.2 [10.7–11.9] | 10.9 [10.3–10.9] | 47.4 [43.3–56.3] | 30.4 [30.3–31.0] | 34.5 [33.5–34.6] | 0.32x | 0.32x | 1.37x | 0.88x |
| spectralnorm | numeric | 19.5 [19.2–19.8] | 19.4 [19.3–19.4] | 41.3 [41.2–49.6] | 158.7 [157.6–160.1] | 35.6 [34.6–35.7] | 0.55x | 0.55x | 1.16x | 4.46x |

### KOSTYA

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| brainfuck | interpreter | 73.9 [73.3–75.1] | 78.9 [78.8–79.6] | 63.0 [63.0–68.9] | 1.15s [1.13s–1.23s] | 72.2 [70.9–73.4] | 1.02x | 1.09x | 0.87x | 15.9x |
| matmul | numeric | 35.2 [35.1–35.3] | 34.4 [34.0–34.6] | 46.3 [46.1–46.5] | 1.39s [1.39s–1.48s] | 45.5 [44.8–46.5] | 0.77x | 0.76x | 1.02x | 30.6x |
| primes | numeric | 57.7 [57.0–58.7] | 53.3 [52.4–54.5] | 43.6 [42.6–46.4] | 216.1 [215.5–217.5] | 36.0 [35.4–36.1] | 1.60x | 1.48x | 1.21x | 6.01x |
| base64 | string | 43.8 [43.3–43.9] | 30.7 [30.1–30.7] | 41.4 [40.9–41.5] | 379.2 [377.5–385.9] | 55.3 [49.7–122.5] | 0.79x | 0.56x | 0.75x | 6.86x |
| levenshtein | string | 25.3 [25.0–25.9] | 17.8 [17.8–18.1] | 42.0 [41.8–67.1] | 441.3 [437.8–445.1] | 36.1 [35.8–36.9] | 0.70x | 0.49x | 1.16x | 12.2x |
| json_gen | data | 43.6 [43.4–44.3] | 33.9 [32.1–34.1] | 43.3 [43.1–45.7] | 72.7 [72.4–74.2] | 36.6 [36.5–37.6] | 1.19x | 0.93x | 1.18x | 1.99x |
| collatz | numeric | 157.2 [157.0–159.5] | 153.9 [152.9–154.2] | 225.3 [224.5–227.9] | 418.4 [417.3–433.6] | 1.17s [1.16s–1.25s] | 0.13x | 0.13x | 0.19x | 0.36x |

### LARCENY

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| triangl | search | 773.7 [769.8–780.4] | 567.9 [565.5–569.9] | 90.8 [90.1–91.6] | 5.46s [5.44s–5.49s] | 96.3 [94.6–97.3] | 8.03x | 5.90x | 0.94x | 56.7x |
| array1 | array | 107.5 [107.3–108.1] | 96.4 [96.4–100.6] | 42.0 [41.2–42.6] | 113.0 [111.6–126.7] | 34.3 [33.7–35.6] | 3.13x | 2.81x | 1.22x | 3.29x |
| deriv | symbolic | 30.3 [30.2–31.4] | 21.2 [20.8–21.3] | 45.6 [45.2–47.2] | 115.3 [112.0–115.9] | 35.3 [34.9–35.4] | 0.86x | 0.60x | 1.29x | 3.26x |
| diviter | iterative | 3.29s [3.27s–3.31s] | 9.48 [8.84–9.67] | 266.2 [265.9–269.1] | 672.4 [671.7–673.1] | 469.4 [437.7–527.0] | 7.00x | 0.02x | 0.57x | 1.43x |
| divrec | recursive | 23.1 [23.0–23.5] | 20.7 [20.3–20.8] | 47.2 [45.1–49.7] | 111.5 [110.6–111.5] | 39.8 [38.2–40.6] | 0.58x | 0.52x | 1.19x | 2.80x |
| gcbench | allocation | 134.7 [134.5–134.9] | 87.2 [86.6–89.9] | 151.9 [149.4–154.3] | 700.6 [696.7–703.0] | 54.0 [53.9–54.9] | 2.49x | 1.61x | 2.81x | 13.0x |
| paraffins | combinat | 23.8 [23.8–54.9] | 18.2 [18.1–20.6] | 43.9 [42.9–47.3] | 83.8 [82.5–85.7] | 33.8 [33.2–34.6] | 0.70x | 0.54x | 1.30x | 2.48x |
| pnpoly | numeric | 33.2 [32.6–33.4] | 29.6 [29.6–29.7] | 43.1 [43.1–43.1] | 95.0 [94.3–96.7] | 38.4 [36.7–56.2] | 0.86x | 0.77x | 1.12x | 2.47x |
| puzzle | search | 36.2 [34.8–36.3] | 28.3 [28.2–28.4] | 42.8 [42.2–43.9] | 48.4 [48.4–48.7] | 35.6 [35.5–36.4] | 1.02x | 0.79x | 1.20x | 1.36x |
| quicksort | sorting | 30.8 [30.3–31.0] | 22.2 [22.1–22.3] | 42.4 [41.6–43.6] | 138.5 [137.6–138.7] | 34.0 [33.3–34.1] | 0.91x | 0.65x | 1.25x | 4.08x |
| ray | numeric | 41.6 [41.1–42.4] | 27.1 [26.3–27.4] | 45.0 [43.6–48.1] | 83.4 [82.7–83.8] | 35.5 [34.5–36.2] | 1.17x | 0.76x | 1.27x | 2.35x |

### Julia microbenchmarks

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| parse_integers | conversion | 68.9 [68.8–69.7] | 57.5 [57.1–57.8] | 92.7 [86.7–104.3] | 2.63s [2.54s–2.64s] | 58.9 [58.2–60.0] | 1.17x | 0.97x | 1.57x | 44.7x |
| matrix_statistics | numeric | 161.3 [159.8–162.1] | 148.7 [148.6–148.9] | 97.3 [96.9–103.2] | 1.09s [1.06s–1.13s] | 75.1 [73.6–75.4] | 2.15x | 1.98x | 1.29x | 14.5x |
| iteration_pi_sum | numeric | 24.5 [24.2–24.6] | 26.4 [26.1–26.7] | 88.5 [88.1–94.8] | 40.6 [40.1–41.3] | 41.5 [40.8–42.5] | 0.59x | 0.63x | 2.13x | 0.98x |
| formatted_output | io | 146.9 [145.4–160.6] | 101.1 [97.7–118.2] | 97.4 [96.3–98.4] | 3.23s [3.19s–3.24s] | 98.6 [97.1–99.5] | 1.49x | 1.02x | 0.99x | 32.8x |

### JetStream

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| cube3d | 3d | --- [8.90–9.39] | 127.6 [125.2–128.3] | 45.0 [44.6–60.1] | 873.7 [873.3–887.3] | 51.2 [51.0–51.3] | --- | 2.49x | 0.88x | 17.1x |
| navier_stokes | numeric | --- [8.89–8.98] | 406.5 [406.0–406.5] | 73.4 [73.3–81.4] | 7.07s [7.06s–7.08s] | 78.2 [78.0–78.5] | --- | 5.20x | 0.94x | 90.4x |
| splay | data | 301.6 [299.0–304.5] | --- [8.30–8.83] | 66.0 [65.9–70.1] | 1.11s [1.10s–1.21s] | 77.0 [76.3–77.6] | 3.92x | --- | 0.86x | 14.4x |
| hashmap | data | 4.75s [4.62s–4.79s] | 4.56s [4.50s–4.57s] | 45.0 [44.5–45.3] | 3.66s [3.64s–3.67s] | 46.8 [46.6–47.3] | 101x | 97.3x | 0.96x | 78.2x |
| crypto_sha1 | crypto | 124.3 [123.4–125.6] | 171.7 [171.5–173.4] | 45.2 [45.0–49.9] | 466.5 [466.5–558.8] | 40.9 [40.7–41.0] | 3.04x | 4.19x | 1.10x | 11.4x |
| raytrace3d | 3d | 132.2 [106.1–133.0] | 86.4 [57.6–87.3] | 48.3 [48.2–49.3] | 1.19s [1.17s–1.24s] | 49.4 [48.8–49.7] | 2.68x | 1.75x | 0.98x | 24.2x |

### Text

| Benchmark | Category | MIR (untyped, auto) (ms) | MIR (typed, auto) (ms) | C2MIR (ms) | LambdaJS (default) (ms) | Node.js (ms) | MIR (untyped, auto)/Node | MIR (typed, auto)/Node | C2MIR/Node | LambdaJS (default)/Node |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| fast_diff | text-diff | 119.7 [115.9–121.1] | 64.8 [64.6–65.1] | 52.0 [51.9–52.4] | 1.51s [1.48s–1.59s] | 68.5 [67.6–69.0] | 1.75x | 0.95x | 0.76x | 22.1x |
| microdiff | data-diff | 76.0 [74.0–96.7] | 61.3 [59.3–61.8] | 46.7 [46.6–57.4] | 499.7 [494.5–501.8] | 46.6 [46.3–47.3] | 1.63x | 1.32x | 1.00x | 10.7x |
| spelling | spelling | 686.4 [685.9–718.1] | 685.7 [682.9–696.9] | --- | 1.15s [1.14s–1.22s] | 66.2 [64.7–67.1] | 10.4x | 10.4x | --- | 17.4x |
| hyphen | hyphenation | 82.0 [81.0–82.5] | 51.5 [48.1–51.6] | 75.0 [74.2–76.3] | 283.1 [282.3–285.8] | 45.4 [44.8–46.0] | 1.81x | 1.13x | 1.65x | 6.24x |
| prettier_ast | formatting | 892.0 [891.0–1.00s] | 720.6 [720.2–724.9] | 97.4 [96.3–151.4] | 6.86s [6.86s–6.92s] | 121.6 [120.5–121.6] | 7.34x | 5.93x | 0.80x | 56.4x |
| text_search | search | 4.37s [4.33s–4.38s] | 1.68s [1.68s–1.75s] | 479.6 [479.6–483.1] | 30.33s [30.33s–30.51s] | 742.5 [740.4–742.9] | 5.89x | 2.26x | 0.65x | 40.8x |
| three_way_merge | merge | 3.65s [3.63s–3.69s] | 4.48s [4.48s–4.49s] | 2.40s [2.37s–2.46s] | 6.90s [6.89s–7.07s] | 883.2 [877.5–886.6] | 4.14x | 5.07x | 2.71x | 7.81x |
| log_pipeline | log-processing | 4.94s [4.81s–5.11s] | 1.10s [1.09s–1.10s] | 573.3 [573.1–573.7] | 10.81s [10.80s–10.86s] | 854.4 [854.0–856.7] | 5.78x | 1.29x | 0.67x | 12.6x |
| jq_mix | jq-breadth | 2.39s [2.32s–2.41s] | 2.20s [2.18s–2.28s] | 1.05s [1.02s–1.08s] | 177.71s [177.42s–178.19s] | 3.61s [3.56s–3.68s] | 0.66x | 0.61x | 0.29x | 49.2x |
| jq_records | jq-data | 393.5 [392.4–397.7] | 427.3 [425.3–428.5] | 1.02s [1.01s–1.10s] | 53.27s [53.06s–53.33s] | 1.84s [1.83s–1.88s] | 0.21x | 0.23x | 0.56x | 29.0x |
| jq_bf | jq-interpreter | 177.3 [168.7–177.9] | 76.4 [75.9–76.7] | 1.86s [1.86s–1.93s] | 159.58s [159.02s–159.92s] | 2.61s [2.61s–2.72s] | 0.07x | 0.03x | 0.71x | 61.2x |
| jq_tree | jq-paths | 1.07s [1.04s–1.07s] | 1.07s [1.07s–1.19s] | 6.28s [6.28s–6.34s] | 216.02s [215.96s–217.50s] | 4.68s [4.60s–4.70s] | 0.23x | 0.23x | 1.34x | 46.1x |

