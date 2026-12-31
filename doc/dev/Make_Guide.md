# Make Targets Guide

> **Last verified against tree:** 2026-10-19 *(PDF visual and Radiant baseline targets)*

Complete reference for all `make` targets in the Lambda project.

Run `make help` for a quick summary, or see below for full details.

## Publishing repositories

`make push-lambda message='Describe the changes'` stages and commits all
non-ignored changes, including untracked files, in each initialized submodule
and then Lambda. It fetches and merges each configured upstream from nested
submodules outward. If a merge changes a recorded submodule revision, the
command fast-forwards the checkout to that revision before pushing. A checkout
that cannot fast-forward requires manual reconciliation before any push.
It then pushes each attached branch to its upstream from nested submodules
outward. `MESSAGE` is also accepted. The same message is used for each new
commit. Review every repository's changes before running it. A merge conflict
stops the operation for manual resolution before any push. Other push errors
can happen after earlier repositories have been pushed and cannot be rolled
back automatically. It does not run tests.

For a detached submodule with changes or an unpublished commit, the command
looks for local branches whose tips are ancestors of the detached commit and
whose configured `origin` upstreams exist. Local branches that share an
upstream count as one destination. If no upstream matches, the command selects
the unique nearest ancestor among `origin` branches. If it cannot choose a
single destination, switch to the intended branch and configure its upstream
before retrying. An unchanged detached commit already reachable from an
`origin` branch needs no pull or push. All pushes are non-forced. Initialize
every submodule first.

---

## Build Targets

| Target          | Description                                                                                                                                                                          |
| --------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `build`         | **Default target.** Incremental debug build via Premake. Auto-detects platform and compiler toolchain (Clang on all platforms; CLANG64 on Windows/MSYS2 to avoid Universal CRT). Builds normal Tree-sitter input libraries and RE2. The Lambda, JavaScript, and TypeScript reference grammars are built only by `lambda-cst`. |
| `debug`         | Debug build with AddressSanitizer enabled.                                                                                                                                           |
| `release`       | Optimized release build. Runs `clean-all` first, then compiles with LTO, dead code elimination, symbol visibility control, and strips debug symbols. Output: `lambda.exe`.   |
| `rebuild`       | Force complete rebuild (`clean-all` + `build`).                                                                                                                                      |
| `lambda`        | Alias for `build`.                                                                                                                                                                   |
| `all`           | Alias for `lambda`.                                                                                                                                                                  |
| `lambda-cli`    | Runtime-only CLI release build. Excludes Radiant and GUI, the JS runtime and DOM, Jube host modules, and `serve`. Output: `lambda-cli.exe`.                                          |
| `lambda-headless`| Headless full release build (Lambda + Radiant + JS). No GLFW, OpenGL or GUI toolkits; no `view`/`edit`. Output: `lambda-headless.exe`.                                              |
| `build-wasm`    | Build WebAssembly version via `compile-wasm.sh`.                                                                                                                                     |

### Options

| Variable | Description |
|----------|-------------|
| `JOBS=N` | Number of parallel compilation jobs (default: all CPU cores). |

The split release build (D9.1.1v4) passes its LTO flags and compiler to the first-party
`lambda-input` and Radiant archive builds. It uses full LTO on macOS and Linux
with the configured Clang toolchain, as does the release profiling build.
Third-party libraries may use native objects. Sibling builds invoked directly
retain their own default flags.

### Examples

```bash
make                    # incremental debug build (default)
make build JOBS=4       # build with 4 parallel jobs
make debug              # debug build with AddressSanitizer
make release            # optimized release build
make rebuild            # force full rebuild
make lambda-cli         # runtime-only CLI release build
make lambda-headless    # headless full release build (no GUI)
```

---

## Clean Targets

| Target                      | Description                                                                                                                                                                                                                                                                                                   |
| --------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `clean`                     | Remove compiled object files (`build/obj`, `build/lib`), legacy `.o`/`.d` files, executables (`lambda.exe`, `lambda_debug.exe`, `lambda_release.exe`), and transpiled temp files. **Does not** remove tree-sitter libraries, RE2 library, or build directories themselves. Fast — allows incremental rebuild. |
| `clean-test`                | Remove test executables, test output directories, `.dSYM` bundles, and test build JSON files.                                                                                                                                                                                                                 |
| `clean-grammar`             | Remove auto-generated Lambda CST grammar files: `parser.c`, `grammar.json`, and `node-types.json`.                                                                                                                                                                                   |
| `clean-premake`             | Remove Premake build directory (`build/premake`) and generated `.lua`/`.make` files.                                                                                                                                                                                                                          |
| `clean-all`                 | Deep clean. Runs `clean-premake` + `clean-test`, then removes `lambda.exe`, all build directories, and Tree-sitter and MIR build outputs. Sibling project archives are preserved. |
| `distclean`                 | Most thorough clean. Runs `clean-all` + `clean-grammar` + `clean-test`, then removes all `.exe` files.                                                                                                                                                                                                        |

### Cleanup Hierarchy

```
distclean
  └─ clean-all
  │    ├─ clean-premake
  │    ├─ clean-test
  │    ├─ remove build directories
  │    ├─ remove tree-sitter .a and .o files (all grammars)
  │    └─ remove RE2 library
  └─ clean-grammar
```

---

## Grammar & Parser Targets

| Target | Description |
|--------|-------------|
| `generate-grammar` | Regenerate the isolated Lambda CST parser artifacts from `grammar.js`. |
| `tree-sitter-libs` | Build the Tree-sitter static libraries used by normal input grammars. The isolated Lambda/JavaScript/TypeScript reference archives are built by `lambda-cst`. |

### Auto-generation Rules

The build system automatically manages the dependency chain:

```
grammar.js → parser.c → lambda-cst verifier
```

When `grammar.js` is modified, the Lambda CST parser artifacts are regenerated before `lambda-cst` is built. Direct MIR emission does not embed or parse `lambda.h` (D1.6).

---

## Premake Build System

| Target | Description |
|--------|-------------|
| `generate-premake` | Generate Premake from `build_lambda_config.json` and its `build_deps_config.json` import using `utils/generate_premake.py`. |
| `build-dependency DEP=<name> ARGS=...` | Compile and optionally install a source dependency through its JSON/Premake recipe; source and install overrides are `--source` and `--prefix`. |
| `build-typemeta-extract` | Build the optional Clang metadata utility using `llvm-config` to locate LLVM headers and libraries. |
| `test-build-dependencies` | Check config imports, feature probes, header templates, and execution of a consumer linked to a freshly built dependency archive. |
| `test-build-summary` | Check diagnostic counts, error links, and build exit status; also runs with `test-premake-generator`. |
| `clean-premake` | Clean Premake build artifacts and generated Lua files. |
| `build-test` | Build all test executables using Premake (debug mode). Also builds `lambda-input` DLLs. If a release build was active, restores the release `lambda.exe` after building tests. |
| `build-lambda-input` | Build lambda-input DLLs (prerequisite for `build-test`). |

---

## Test Targets

### Core Test Suites

| Target | Description |
|--------|-------------|
| `test` | Run every suite except `jube` and `test_radiant_online_view_gtest`; `test-all` runs everything. |
| `test-all` | Run ALL test suites (baseline + extended) in parallel. |
| `test-all-baseline` | Run ALL baseline test suites. **Must pass 100%.** |
| `test-lambda-baseline` | Run Lambda-owned engine and integration baseline tests. TeX security runtime cases run in `test-lambda-full`. Sibling-owned unit tests run in their owners' `test-native` targets. **Must pass 100%.** |
| `test-lambda-full` | Run the Lambda baseline plus focused JavaScript, TeX security, concurrency, extended-runtime, input, and viewer memory gates. |
| `test-viewer-navigation-memory` | Run the full gate's repeated viewer load GTest with a separate release host. |
| `make -C ../lambda-input test-input-baseline` | Run the input owner's native unit and parser suites. |
| `make -C ../radiant test-radiant-baseline` | Run the Radiant owner's native unit suites. |
| `test-radiant-baseline` | Build and run the reduced Lambda-owned Radiant integration baseline with one console/JSON report; run `make -C ../radiant test-native` for Radiant-owned unit tests. Paged media, document/text queries and UI automation use the explicit cases in `test/radiant_baseline_cases.json`; the runner checks that every selected case runs. UI automation includes all view fixtures and a representative subset of DOM fixtures in the same runner. EPUB persistence, native GeoMap and the original Three.js demo-page renderer cases run in the full gate. Native and script pools share a worker budget; layout and snapshots use isolated scratch directories. `RADIANT_TEST_CONFIG=release_native` selects optimized native runners after `make build-release-compile`; the default is `debug_native`. |
| `test-radiant-full` | Build and run the former complete Radiant baseline inventory, including EPUB persistence, native GeoMap, the original Three.js demo-page renderer cases, and all cases in the three reduced executables, including every DOM and view fixture in the combined UI run. This does not add the separate extended-category suites. |
| `run-radiant-baseline`, `run-radiant-full` | Run the corresponding selection without rebuilding. `ARGS` accepts shared runner options; `--list` prints the inventory. |
| `test-pdf-render` | Build the PDF visual/export runner and run its cases through eight CPU-capped workers with isolated scratch directories. Cases run in balanced batches of at most 16; `LAMBDA_PDF_TEST_BATCH_SIZE=1` restores process isolation per case. POSIX batches reuse a persistent render process; `LAMBDA_PDF_BATCH=0` selects ordinary render commands. Build the host first. `LAMBDA_PDF_TEST_JOBS` sets the case-worker limit; `PDF_TEST_CONFIG=release_native` selects the optimized runner after `make build-release-compile`. Supplying `ARGS` runs GTest directly for focused debugging. This executable belongs to `input / baseline`, independently of the Radiant baseline. |
| `test-radiant-online` | Build the standard release package and standalone online launcher; load real URLs with ABI-matched bundled modules and check shutdown allocations with `MEMTRACK_MODE=STATS` by default (D5.2.4). |
| `test-layout-baseline` | Run the layout categories in `build_lambda_config.json` → `test.layout_baseline_suites`, also used by the Radiant baseline. **All recorded expectations must pass**, including per-metric partial-score floors. `LAYOUT_BASELINE_SUITES` overrides the list for a focused run. |
| `test-extended` | Run extended test suites only (HTTP/HTTPS, ongoing features). |

The three reduced native runners keep explicit, reviewable case names in
`test/radiant_baseline_cases.json`. The selection covers core layout, paged
flow, text and font geometry, input and events, styles, media, ownership and
lifetime, plus representative application flows. Add or replace names when
coverage changes, including the full view fixture list; a missing or renamed case fails the baseline instead of
silently reducing it. The full gate runs all cases in those runners. The view
cases reserved for the full gate are listed in `test/radiant_full_only_cases.json`;
the native Lambda Scene3D demo cases remain in the baseline.

### Specific Test Suites

| Target           | Description                                         |
| ---------------- | --------------------------------------------------- |
| `test-lambda`    | Run Lambda runtime tests only.                      |
| `test-library`   | Run library tests only.                             |
| `test-input`     | Run input processing tests (MIME detection & math). |
| `test-validator` | Run validator tests only.                           |
| `test-mir`       | Run MIR JIT tests only.                             |
| `test-std`       | Run Lambda Standard Tests (custom test runner).     |

### Math Tests

| Target | Description |
|--------|-------------|
| `test-math` | Run LaTeX Math test suite (all). |
| `test-math-corpus` | Check the public SVG renderer across the retained math formula corpus. |
| `test-math-baseline` | Run LaTeX Math baseline tests (DVI must pass 100%). |
| `test-math-extended` | Run LaTeX Math extended tests (semantic comparison). |
| `test-math-verbose` | Run LaTeX Math tests with verbose output. |
| `test-math-group` | Run tests for a specific group. Usage: `make test-math-group group=<name>`. |
| `test-math-single` | Run a single test. Usage: `make test-math-single test=<name>`. |
| `generate-math-references` | Generate reference files using MathLive + KaTeX. |
| `setup-math-tests` | Install npm dependencies for LaTeX Math tests. |

### PDF Tests

| Target | Description |
|--------|-------------|
| `test-pdf` | Run PDF rendering test suite (compare vs pdf.js). |
| `test-pdf-export` | Export pdf.js operator lists as JSON references. |
| `setup-pdf-tests` | Set up PDF test fixtures and npm dependencies. |

### Fuzzy / Fuzz Tests

| Target                | Description                                                               |
| --------------------- | ------------------------------------------------------------------------- |
| `test-fuzzy`          | Run fuzzy tests for robustness (5 minutes, mutation + random generation). |
| `test-fuzzy-extended` | Run extended fuzzy tests (1 hour).                                        |

### Other Test Targets

| Target             | Description                                                       |
| ------------------ | ----------------------------------------------------------------- |
| `test-coverage`    | Build and run native C/C++ tests with LLVM source coverage; writes HTML and metadata under `test/coverage/native/`. |
| `test-js-coverage` | Build and run `test_js_gtest`, Test262, and the LambdaJS benchmark scripts under `test/benchmark/` with LLVM source coverage; writes HTML and metadata under `test/coverage/js/`. |
| `test-benchmark`   | Run performance benchmark tests.                                  |
| `test-integration` | Run end-to-end integration tests.                                 |

### Test Examples

```bash
make test                          # every suite except jube and the online view test
make test-all-baseline             # baseline only (must pass 100%)
make test-lambda-baseline          # Lambda engine baseline
make test-layout-baseline          # Radiant layout baseline
make -C ../lambda-input test-input-baseline   # input owner unit baseline
make -C ../radiant test-radiant-baseline     # Radiant owner unit baseline
make test-fuzzy                    # 5-minute fuzz run
make test-math-single test=frac    # single math test
```

---

## Layout Engine Targets

| Target           | Description                                                                                                       |
| ---------------- | ----------------------------------------------------------------------------------------------------------------- |
| `test-layout`    | Run Lambda CSS layout integration tests. Accepts `suite=`, `test=`, `pattern=` parameters.                        |
| `layout`         | Alias for `test-layout`.                                                                                          |
| `capture-layout` | Extract browser layout references using Puppeteer. Requires `test=<name>` or `suite=<name>`.                      |
| `compare-layout` | Run Radiant layout and compare with browser reference. Usage: `make compare-layout test=<name> [category=<cat>]`. |
| `resolve`        | Compare Lambda CSS resolved properties against browser reference data. Usage: `make resolve TEST=<name>`.         |
| `resolve-all`    | Run CSS resolution verification on all baseline tests.                                                            |
| `layout-devtool` | Launch the Layout DevTool Electron app from `utils/layout-devtool`.                                               |
| `download`       | Download a web page to `test/layout/data/page/`. Usage: `make download <url>`.                                    |

### Layout Examples

```bash
make layout suite=baseline             # run baseline suite
make layout test=table_simple          # run one test (auto-discovers suite)
make layout pattern=float              # run tests matching pattern
make capture-layout suite=baseline     # capture browser references for baseline
make capture-layout test=table_007 force=1   # force re-capture single test
make compare-layout test=sample3 category=page
make resolve TEST=baseline_803_basic_margin
```

### Available Layout Suites

`basic`, `baseline`, `css2.1`, `flex`, `grid`, `yoga`, `wpt-css-box`, `wpt-css-images`, `wpt-css-tables`, `wpt-css-position`, `wpt-css-text`, `wpt-css-writing-modes`, `wpt-css-ruby`

---

## Static Analysis & Code Quality

| Target | Description |
|--------|-------------|
| `analyze` | Run static analysis with `scan-build`. |
| `analyze-verbose` | Detailed static analysis with extra checkers (security, bounds, etc.). |
| `analyze-single` | Run static analysis on individual files. |
| `analyze-direct` | Direct clang static analysis (bypasses build system). |
| `analyze-compile-db` | Use `compile_commands.json` for analysis (requires `bear`). |
| `analyze-binary` | Binary size analysis by library group. |
| `tidy` | Run `clang-tidy` analysis on C++ files. |
| `tidy-full` | Comprehensive `clang-tidy` with compile database. |
| `tidy-fix` | Run `clang-tidy` with automatic fixes (interactive, prompts before modifying). |
| `tidy-printf` | Convert `printf`/`fprintf(stderr)` to `log_debug()` using Clang AST. Usage: `make tidy-printf FILE='pattern' [DRY_RUN=1] [BACKUP=1]`. |
| `check` | Basic code checks (TODO/FIXME finder). |
| `format` | Format source code with `clang-format`. |
| `lint` | Run the repository lint checks. Use `--rule` in `ARGS` to select a check. |
| `generate-compile-db` | Generate `compile_commands.json` manually for clang-tidy. |

### Examples

```bash
make tidy-printf FILE='lambda/lambda-eval.cpp' DRY_RUN=1  # preview changes
make tidy-printf FILE='lambda/*.cpp' BACKUP=1              # with backups
make lint ARGS='--rule ^unused-function$$'                   # scan for dead native functions
make format                                                 # auto-format code
```

---

## Utility Targets

| Target         | Description                                                                      |
| -------------- | -------------------------------------------------------------------------------- |
| `run`          | Build and run `lambda.exe` interactively (REPL).                                 |
| `install`      | Copy `lambda.exe` to `/usr/local/bin/Lambda`.                                    |
| `uninstall`    | Remove from `/usr/local/bin/Lambda`.                                             |
| `intellisense` | Update VS Code IntelliSense database (`compile_commands.json`).                  |
| `count-loc`    | Count lines of code in the repository.                                           |
| `cheatsheet`   | Regenerate `Lambda_Cheatsheet.pdf` from Markdown (requires `pandoc`, `xelatex`). |
| `info`         | Print project configuration info.                                                |

---

## Performance & Benchmarking

| Target | Description |
|--------|-------------|
| `bench-compile` | Run C/C++ compilation performance benchmark (single-file, template, multi-file, full build). |
| `benchmark` | Build benchmark (3 runs with parallel jobs). |
| `time-build` | Time a full rebuild. |

---

## Debugging & Info

| Target | Description |
|--------|-------------|
| `help` | Show summary of available make targets. |
| `env-debug` | Print environment detection variables (MSYSTEM, IS_MSYS2). |
| `print-vars` | Print Unicode support status. |
| `print-jobs` | Print detected CPU cores, parallel jobs, and link jobs settings. |
| `validate-build` | Validate build objects for testing. |
