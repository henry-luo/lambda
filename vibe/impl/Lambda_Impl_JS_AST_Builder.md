# LambdaJS AST builder review and implementation plan

Both front ends now share a retained AST representation, node initializers,
list construction and structural traversal. The JS parser, binding rules,
execution modes and TypeScript lowering retain their language-specific
owners (**D8.1.1**, **D8.2.1–D8.2.5**, **D8.4.1–D8.4.4**).

## Current checkpoint

- 2026-12-26, primary macOS arm64 checkout `master` at `4af87445d`,
  input `3b267f7`, Radiant `289412d` and tests `ab8ffa0d9`.
  Source locations in the original review refer to this base.
- Implemented stages 2–8 on the Stage 1 working tree. Closed [JS02-L3](../jube/JS_Issue_Ledger.md#js02-l3),
  [JS15-L2](../jube/JS_Issue_Ledger.md#js15-l2), [JS02-L4](../jube/JS_Issue_Ledger.md#js02-l4)
  and [JS09-L1](../jube/JS_Issue_Ledger.md#js09-l1). No language ruling changes.
- Verified the two tiers against all 40,261 pinned Test262 cases and
  584 JS files each. The final AUTO optimization is covered separately
  below. The [release measurements](#release-measurements) show linear
  comma construction and a 3.38% median reduction in time across the
  four measured front-end phases on the seven-library cohort.
- Original review and Stage 1 evidence is in `temp/js-ast-review/`.
  Stages 2–8 use `temp/js-ast-builder/`. The semantic integration build
  is `complete.exe` (SHA-256 prefix `646d4d06225e`) and the final optimized
  release is `optimized.exe` (`251373b22fad`). Goal complete. The only
  historical measurement unavailable for replay was the 224-page browser
  memory corpus. The [verification record](#verification-for-stages-28)
  distinguishes the integration gates from the final focused reruns.

## Implementation results

| Stage | Change and retirement |
|---|---|
| 2 | Lambda and JS share `AstChain`. Fixed Lambda loops keep the stable-head cache and deferred declaration handling. Programs, blocks and switch cases preserve each owned statement chain, including decorators and namespace invocations ([JS02-L3](../jube/JS_Issue_Ledger.md#js02-l3)). Commas carry an independent tail on the pending value, including through grouping and TypeScript assertions ([JS15-L2](../jube/JS_Issue_Ledger.md#js15-l2)). |
| 3 | `js_c_parser.cpp` checks reduction bounds, source order and enclosing spans before dispatch. Family handlers borrow the pending values. The old pop variants, pointer-copy array and special reverse program splice are gone. The C sink and its 4,096-reduction memory check remain. |
| 4 | `ast_construct.hpp` shares node, unary, binary and call initialization with Lambda. JS uses one form-sensitive operator mapping, rejects unknown pairs and shares call/new and while/do construction. Removed the text operator decoders, their allowlists and the fallback to addition. |
| 5 | `lambda/ts/ts_ast_builder.cpp` owns typed parameters, type facts, parameter properties, enums, decorators and namespaces. Methods no longer allocate an intermediate function. Labels and TS declaration names use the identifier decoder. The grammar supplies the declaration name token, retiring a second ASCII-only scanner. Synthesized expressions, declarations, calls and assignments reuse JS constructors. Template escape handling shares Unicode validation and preserves tagged-template behavior. |
| 6 | `js_bind_direct_scopes` owns scope and slot publication. Scoped restoration and typed deferred-read/Annex B scratch replace manual unwinding and retained fixups. Structural pattern descent uses core edges where applicable. Provisional types needed by parents remain, with only final outcomes counted. The shared directive check recognizes exact, ungrouped source tokens. |
| 7 | Core single-child and list edges drive the index and short-circuit visitors. `js_ast_extensions.def` declares JS kinds, leaves and edges once. Removed pointer-based sibling filtering. Validation publishes definition facts once for the interpreter, activation and MIR planners. Body-only queries remain separate (**D8.2.4–D8.2.5**, **D7.4.1**). |
| 8 | AUTO skips definite ASCII identifier continuations and uses the C parser's lexical context ([JS02-L4](../jube/JS_Issue_Ledger.md#js02-l4)). Entry points forward the resolved mode. Discovery requires validation, skips indexing and defers diagnostics. Adoption requires an indexed, error-free script ([JS09-L1](../jube/JS_Issue_Ledger.md#js09-l1)). Split script lifetime, cache, field preparation and execution declarations out of the scope and builder interfaces. Bumped the AST cache ABI to 6 (**D8.3.5**, **D8.5.1**). |

### Source and memory

- Against `4af87445d`, files under `lambda/` shrink by **1,195 lines net**
  including new files. Stage 1 accounted for 145, leaving **1,050** for
  stages 2–8. These are physical counts, including moves and comments.
  `js_c_parser.cpp` went from 2,174 to 505 lines and `js_scope.cpp` from
  807 to 183. The new family and lifetime owners count toward the totals.
- For the 8,192-value array and comma controls, both live AST pools used
  **459,064 bytes**. Pending stack capacities were 196,608 and 768 bytes
  respectively. The pointer-copy buffer is gone. On arm64 a pending child
  grows from 16 to 24 bytes. A wide array previously needed an additional
  8-byte pointer per child. A wide top-level program previously avoided
  that copy and can use 50% more pending stack at equal capacity. The retained
  array layout is unchanged. The transpiler releases the pending stack on
  exit or recovery (**D5.2.1**, **D6.3.3**).
- Temporary debug counters around the old definition and parameter queries
  and the new analyzer measured the following work. For the denominator,
  sum all published indexes in the same process, including nested scripts.
  Node visits fell from **2.56 to 0.87 per indexed node** (181,038 to
  61,662). The remaining queries include subtree-specific requests. Packed
  flags make room for the 16-byte facts without increasing `AstFuncNode`
  (120 bytes) or `NameScope` (72 bytes). The counters were removed before
  release measurement. See `beforefacts-*.counts` and `afterfacts-*.counts`.

| Input | Indexed nodes | Function queries before / after | Parameter queries before / after | Nodes visited before / after |
|---|---:|---:|---:|---:|
| Underscore | 10,526 | 1,349 / 342 | 995 / 339 | 26,976 / 9,154 |
| Lodash | 28,706 | 3,264 / 701 | 2,027 / 701 | 76,420 / 26,029 |
| Acorn | 31,565 | 1,497 / 370 | 1,015 / 340 | 78,642 / 26,479 |

The release parser benchmark measures pool allocations after indexing in
a separate untimed pass. Across the seven raw JS sources the sum was
**12,032,497 bytes** for 179,009 indexed nodes. The largest pending stack
was 24,576 bytes. The 19 raw TS fixtures used 95,802 bytes for 1,297 nodes,
with a maximum pending stack of 768 bytes. No pending values or Annex B
fixup arrays remained attached. These totals exclude separate index,
name pool and realm storage. The raw parser receives the file bytes,
whereas the execution counters above also see host wrappers and dynamic
scripts. The historic 224-page manifest and its diagnostic host were
unavailable. This pass makes no browser retention comparison.

### Verification for stages 2–8

| Check | Result | Local evidence in `temp/js-ast-builder/` |
|---|---|---|
| Debug native and TS | 25 parser, 3 compiler pass, 30 JS and 22 TS checks passed. All 30 JS checks passed again under forced collection and freed-memory poisoning. | `fastdebug.log`, `results.xml` |
| Generated source membership | Each of the eight new translation units occurs once in the release and debug runtime archives and both generated headless and no-MIR projects. All 25 modified C++ units selected by no-MIR passed a C++17 syntax check with `LAMBDA_NO_MIR`. Full alternate binaries were outside this check. | `variants3.log` |
| Reference parser | 624 tracked inputs plus both new TS cases accepted by both parsers. The isolated verifier was rebuilt with the updated production parser. | `diff.log`, `manifest-plus.tsv`, `diffcomplete.log` |
| Release dumps and TS execution | 603 byte-identical JS dumps, Zod recovered, 1,707,213 records across 604 dumps. All 22 TS outputs matched their goldens. | `fastchecks.log`, `fast-dump.json` |
| Shared Lambda builder | All 20 inputs from `utils/compile_phase_bench.sh` had identical exit codes, stdout and stderr. Seventeen yielded matching dumps. Both releases reject the two WIP scripts `complex_iot_report.ls` and `healthcare_analytics.ls` and archived `cd2_orig.ls`. | `lambda-dumps.json` |
| Module prebuild | AUTO with prebuild on/off agreed on status and both streams for a valid diamond and three invalid graphs. The shared dependency ran once. The invalid importer and duplicate binding controls reported only their own errors. The valid importer reported its dependency error. | `modules-optimized.exe.json` |
| Release parser benchmark | 26 preloaded inputs completed the recognizer, checked front end and memory pass. | `benchlatest.log` |
| Lambda baseline | 5,331 passed and six validator checks skipped across 31 suites. Includes 368 MIR GC stress checks and 20 input script cache checks, including abandoned-claim wakeups. | `baselinefinal.log` |
| JS file parity | All 584 passed in each of AST and MIR. AUTO passed all 584 again after tuning keyword detection. | `js-files-final.json`, `auto.json` |
| Pinned Test262 | All 40,261 passed per tier at `673e9bacbe28` with no differences or shared failures. The final AUTO filter passed 3,413 focused cases per tier. | `test262-final.json`, `fast262.log` |
| Radiant baseline | Successful exit across 15 suites. 8,262 passed, 297 partial and 20 skipped. The renderer reported three expected failures and one skip. | `radiant.log` |

Lambda, Radiant, JS file parity and the complete Test262 rerun used the
integration code before the final AUTO fast path. This last change skips
a probe only when the source has no candidate keyword. The optimized
build repeated all focused and poisoned checks, AUTO file execution,
parser dump and golden comparisons, the prebuild controls, the release
benchmark and the affected-input checks below.

The TS regression cases exercise the statement lists and names across
comments, Unicode and escapes. The JS structural checks also cover grouped
and escaped strings in directive prologues, angle-bracket assertions,
short-circuit predicates, name resolution, class overlays and fresh realms.
The benchmark checks for a validated, indexed result and released scratch.
Forcing collection uses `LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1`.

Repeat the native checks using the [Stage 1 commands](#stage-1-reproduction-and-evidence)
and their filter. Build and run `test_ts_gtest` as well. The parser
manifest uses `git ls-files`, so include the two new TS files with their
lengths and SHA-256 hashes when checking a working tree before commit.
For full integration run the following in addition to the Lambda baseline
and JS file parity. Use a separate release output to keep the debug host
available. The local listener and media fixtures need local access and
offline audio.

```sh
mkdir -p temp/js-ast-builder
make build-lambda-split SPLIT_PROFILE=release SPLIT_OUTPUT=temp/js-ast-builder/optimized.exe
make -C build/premake config=release_native -f test_js_parser_benchmark_gtest.make
./test/test_js_parser_benchmark_gtest.exe
LAMBDA_TEST262_EXE="$PWD/temp/js-ast-builder/optimized.exe" node test/run_js_parity.mjs --suite=test262 --report=temp/js-ast-builder/test262-final.json
make test-radiant-baseline
```

### Release measurements

The control is the Stage 1 split release `f753263f6b27`. Both binaries use the
same sibling revisions. Use the protocol below with `optimized.exe` as the
candidate. Exclude warm-ups and cache hits (**D8.6.4**).

The warm-up and 21 measured paired rounds used fresh release processes
in AST mode with only the built-in timing report enabled. Each round
rotated the input order and each pair alternated which binary ran first.
Each reported round sums the times for all seven fixtures.
The paired changes below use the median of the per-round ratios. These
can differ slightly from the ratio of the two column medians. Wall time
starts before launching the CLI and ends when the process exits.

| Seven JS libraries, ms | Stage 1 median | Final median | Median paired change | Middle 50% of paired changes |
|---|---:|---:|---:|---:|
| Parse/build + bind + validate + index | 88.627 | 85.651 | −3.38% | −4.17% to −1.77% |
| CLI-reported JS total | 215.536 | 208.836 | −3.20% | −4.04% to −2.57% |
| Process wall time | 277.037 | 269.466 | −2.67% | −3.12% to −2.49% |

Using sums of individual fixture medians for attribution, parse/build
went from 61.068 to 60.774 ms, binding from 3.689 to 3.495 ms, validation
from 7.073 to 6.676 ms and indexing from 16.365 to 14.604 ms. All seven
library front-end medians improved. See `paired.json` and `fastmeasure.log`.

The first paired check exposed a 13.90% wall-time regression despite
a 3.61% decrease in the four front-end phases. Resolving AUTO happens
outside those phases. Raw substring matches on `exports` and similar
identifiers triggered a grammar probe in six libraries with no keyword.
The final candidate reuses `StrNeedle` and the JS identifier classifier
to rule out embedded matches. Non-ASCII boundaries, strings, comments,
regexps and templates still go to the real lexer and parser when needed.
The unoptimized comparison is in `pre-filter-paired.json`.

The raw source inventory covered 53,742 comment-stripped Test262 files.
Of 1,775 with either substring, 33 could skip the probe. All 33 gave
byte-identical successful AUTO dumps under the two releases. The final
build also ran the Stage 1 language selection plus the 18 of those files
in the pinned baseline, 3,413 cases per tier. See `modeinventory.log`,
`fastchecks.log` and `fast262.log`. Reproduce the selection by adding
pinned tests with a substring match but no match for the byte pattern
`(?<![a-zA-Z0-9$_])(?:import|export)(?![a-zA-Z0-9$_])`.

The equal-byte, uncalled function controls use median parse/build time
over seven fresh runs after one warm-up per size. Doubling a comma sequence from 8,000
to 16,000 operands cost **1.91×** the time, down from 4.01×. At 16,000 operands comma
construction took **2.042 ms**, about 91× faster. The equal-width array
took 2.288 ms, 0.058 ms slower than Stage 1. See `scale-before.json` and
`scale.json`. This synthetic result applies to comma construction only.

| Operands | Stage 1 comma, ms | Final comma, ms | Stage 1 array, ms | Final array, ms |
|---:|---:|---:|---:|---:|
| 1,000 | 0.499 | 0.184 | 0.163 | 0.193 |
| 2,000 | 2.691 | 0.305 | 0.295 | 0.340 |
| 4,000 | 11.157 | 0.553 | 0.592 | 0.631 |
| 8,000 | 46.267 | 1.068 | 1.125 | 1.197 |
| 16,000 | 185.726 | 2.042 | 2.230 | 2.288 |

The seven-library MIR check used `JS_EXEC_BACKEND=mir`, `JS_MIR_INTERP=0` and
`JS_TRANSPILE_TIMING=1` with the same document option as the AST timing
run. Each library produced the same finalized volume in both builds.
In total both reported **3,336 functions and 6,662,637 MIR instructions**
(`volume.json`). The figures here characterize this change. The broader
**D8.6.4** compilation-time and deletion thresholds remain separate.

## Original review and design

The source locations, open problems and instructions that follow are the
pre-implementation record. See [implementation results](#implementation-results)
for the changes in this working tree.

### What was already shared

[Formal design](../../doc/Lambda_Formal_Design.md#d82-the-unified-ast)
and the [unified AST record](../Lambda_Design_Unified_AST.md) govern the
work. The [interpreter plan](Lambda_Impl_JS_Interpreter_Structure.md)
describes downstream ownership. The production parser is already direct
(**D8.1.1**). Tree-sitter belongs in the isolated verifier.

| Boundary | Lambda | LambdaJS | Decision |
|---|---|---|---|
| Grammar and reductions | `lambda_rd_parser.h:383` supplies an array of opaque child values. The syntax sink returns a value. | `js_parser.h:353` supplies counts, flags and spans. `JsCAstSink` pops the committed children. | Keep Pratt rules, probes, absence and recovery local. Converge on the operations after child acquisition. |
| Node construction | `build_ast.cpp:3521` allocates a `LambdaAstBuildState` prefix and optional syntax slots. | `js_c_ast_helpers.cpp:243` initializes the common header, compact nodes and the synthetic literal sentinel. | Share header and child initialization. Preserve owner-specific allocation, sizes and sentinels. |
| Node shapes | `ast-core.hpp:480` defines `AstNode`. Lambda supplies extensions. | `js_ast.hpp:21` already aliases identifiers, calls, functions, operators, loops, patterns and more. Some JS shapes add scopes, e.g. `JsIfNode`. | Keep one language profile per unit. Count actual core kinds and instances when promoting a shape (**D8.2.1**, **D8.2.2**). |
| Binding | `build_ast.cpp:10638` uses `name_scope_lookup_chain`. | `js_direct_scope.cpp:972` builds scopes, with hoisting, conflict checks and targeted fixups. | Share storage, lookup and slot order. Keep JS declaration rules and Lambda's resolver caches private. |
| Passes | `runner.cpp:1881` schedules parse, build, bind (including index) and validate. | `js_c_parser.cpp:2139` schedules parse-build, bind, validate and optional index. | Reuse `CompilerPassManager` and fact checks. Each pipeline publishes the same facts at its own valid boundary. |
| AST consumers | `ast-core.cpp:982` enumerates core edges and builds the dense `AstIndex`. | `js_ast_children.cpp:44` adds seven extension rows and adapts sibling traversal. | Make the traversal contract explicit while preserving language evaluation order and binding identity (**D8.2.4**). |

Across 603 successful JS dumps, **49 of 55** observed node labels map to
core types, accounting for **1,687,074 of 1,690,977** emitted node entries
(99.8%). Map labels back through `js_emit_ast_dump.cpp` because the legacy
dump label `JS_AST_NODE_LOOP` already represents `AST_NODE_LOOP`. The dump
omits some edges and fields. This sample guides prioritization and cannot
certify the full **D8.2.1** guest coverage requirement. Most remaining
duplication lies in construction, binding and traversal.

The six JS implementation files for reductions, construction, direct
binding, scopes, early errors and child traversal total 8,268 lines at the
base. The parser and lexer are separate. The 1,022-line `js_c_reduce` alone
has 66 explicit kind comparisons. Its responsibilities range from input
validation to TypeScript synthesis. Moving these branches between files
would leave the duplicated logic intact.

## Evidence and prioritization

### Release front-end cost

macOS arm64, production split release at the reviewed source, AST backend.
Each entry is the median in milliseconds of 11 fresh processes after a
warm-up. Fixture order rotates. Each process produced one schema 2 timing
record, matching source bytes, and zero MIR and link time.

| File under `test/js/` | Bytes | Parse + build | Bind | Validate | Index |
|---|---:|---:|---:|---:|---:|
| `underscore_lib.js` | 32,332 | 2.585 | 0.207 | 0.363 | 0.860 |
| `ramda_src_min.js` | 53,206 | 3.457 | 0.359 | 0.745 | 1.615 |
| `lib_lodash.js` | 78,449 | 5.856 | 0.586 | 1.101 | 2.435 |
| `lib_ajv.js` | 124,734 | 18.312 | 0.583 | 1.352 | 2.899 |
| `lib_yup.js` | 158,695 | 10.836 | 0.428 | 0.720 | 1.759 |
| `lib_acorn.js` | 234,977 | 5.951 | 0.545 | 0.874 | 2.406 |
| `dom_jquery_lib.js` | 293,993 | 10.606 | 0.732 | 1.389 | 3.163 |
| **Sum of phase medians** | | **57.603** | **3.440** | **6.544** | **15.137** |
| **Share of 82.724 ms** | | **69.6%** | **4.2%** | **7.9%** | **18.3%** |

`parse_build_ms` includes lexing and grammar recognition. Separately, a
preloaded recognizer using the release parser objects, no AST sink and
parser metrics enabled took 43.623 ms summed across fixture medians.
Ajv alone took 14.793 ms. Different input preparation, process lifetime
and sink behavior preclude subtracting these times to estimate AST cost.
Profile grammar probes separately if the end-to-end target is missed.
The enclosing CLI `parse_ms` would double count work.

A counting reduction sink on these files saw **193,431** reductions.
Of those, 91,162 were tokens (47.1%), 16,338 members, 12,097 binary
expressions, 10,316 calls and 6,223 assignments. Child counts were 92,094
zero, 31,535 one, 59,199 two, 7,176 three and 3,427 four or more. Keep
the two inline child slots for the common 94.5% of reductions and measure
larger views before increasing the footprint. A reduction is distinct
from a retained node. In particular, the program reduction reports zero
children while draining the entire value stack.

### Stage 1 release comparison

Repeat the same command with both production hosts in adjacent pairs.
Rotate the fixture order, alternate which host runs first, discard one
warm-up per file and use 21 measured rounds (294 processes). Sum the four
phases across all seven files within each round. The median round took
**90.287 ms before** and **88.997 ms after**. The median paired change was
**−1.34%**, with the middle half of paired changes ranging from −1.73% to
+0.09% (`paired.json`). The range crosses zero. Treat this as a small,
variable effect. The earlier 11-run phase table is a separate sample for
attribution and should not serve as the control for this comparison.

### Stress case and correctness control

Generate an uncalled function returning `(0,0,…)` and an otherwise identical
function returning `[0,0,…]`. Use ordinary ASCII commas, one zero per
operand, no spaces between them and the same source byte length. Run each
size in a fresh release process, rotate order, discard the first run and
take the median of seven. This isolates construction from executing the
expression. These are diagnostic inputs, separate from the library cohort.

| Operands | Comma parse + build, ms | Array parse + build, ms |
|---:|---:|---:|
| 1,000 | 0.576 | 0.163 |
| 2,000 | 2.653 | 0.315 |
| 4,000 | 11.292 | 0.569 |
| 8,000 | 46.688 | 1.091 |
| 16,000 | 179.134 | 2.167 |

`js_parser.c:2305` emits a binary sequence reduction for each comma.
`js_c_parser.cpp:1663` walks the entire left list to append one expression.
The program builder's similar loop is different. It walks each incoming
statement chain once. The latter preserves the decorator assignment that
the block path loses. See [JS02-L3](../jube/JS_Issue_Ledger.md#js02-l3)
and [JS15-L2](../jube/JS_Issue_Ledger.md#js15-l2).

## Implementation sequence

The proposed module boundaries are listed in dependency order. Keep
single-purpose functions local until a second caller actually needs them.

| Stage | Primary owner | Deliverable |
|---|---|---|
| [1](#1-retire-proven-redundancy-and-establish-the-baseline) | `lambda/js/parser/`, `js_c_parser.cpp`, `js_scope.cpp` | Shared token classification, scope operations, fewer dead branches and reliable measurements |
| [2](#2-preserve-statement-chains-and-bound-list-construction-cost) | JS reduction sink and Lambda syntax sink | Chain-safe statement assembly and constant-time append for open lists |
| [3](#3-split-reduction-dispatch-around-a-checked-child-view) | `js_c_parser.cpp` and private reduction handlers | One child acquisition contract, with family-specific construction |
| [4](#4-build-common-node-shapes-directly-from-typed-tokens) | `js_c_ast_helpers.cpp` and `runtime/ast-core.hpp` | Typed operators and proven common node initialization |
| [5](#5-isolate-typescript-construction-and-source-decoding) | `lambda/ts/` and JS literal handling | Typed TS construction and a single validated path for each escape rule |
| [6](#6-clarify-binding-and-early-error-responsibilities) | `js_direct_scope.cpp` and `js_early_errors.cpp` | Clear ownership of declarations, types, references and diagnostics |
| [7](#7-enumerate-edges-once-and-reuse-function-facts) | `runtime/ast-core.cpp` and `js_ast_children.cpp` | One structural enumeration policy with measured reuse of function facts |
| [8](#8-make-mode-pass-completion-and-script-ownership-explicit) | `js_transpiler.hpp`, script lifecycle, import discovery and execution entry points | Explicit mode, required facts and retention boundary |

Keep the common building operations dependent on `ast-core.hpp` and
`source_span.h`. The Lambda-only `ast_build.hpp` reads an eight-byte prefix
immediately before its nodes. Calling that accessor on a JS allocation would
read unrelated memory. Keep JS helper headers private to the front end,
with the core independent of both parsers.

### 1. Retire proven redundancy and establish the baseline

**Implemented in this review.** Production changes total 71 added and
216 removed lines across `lambda/js/`. The following removals require no new
grammar, execution tier, allocation owner or AST format.

- Removed the unused declarations `js_type_to_lambda_type`,
  `infer_js_expression_type`, `is_js_truthy_type`,
  `transpile_js_to_mir_preamble` and `transpile_js_to_mir_with_preamble`.
  Searches of tracked source and release symbols found declarations only.
  The length-aware preamble entry points remain live.
- Deleted the unused `JS_REDUCE_LIST` kind, preserving the numeric IDs used
  by structural hashes. Removed `JS_AST_NODE_FINALLY_CLAUSE` and its dump
  label. The try node already owns the finalizer.
- Retired the extension-only do-while branch and redundant skips for core
  declarations and functions. Core enumeration already orders the do-while
  body before its condition.
- Promoted `js_parser_token_is_name` to the parser header after comparing
  both 71-token sets. Removed `js_c_leaf_node_type`, the unreachable second
  identifier branch, literal string tags, duplicate boolean construction,
  local macro aliases and the extra allocation and result-push wrappers.
  Keep binding and property context ahead of ordinary literal classification.
- Replaced the parent loop with `name_scope_lookup_chain`, which hashes a
  name at most once for indexed ancestors. Local-only and slot-planning
  callers now use `name_scope_lookup_name` and `name_scope_plan_binding_slots`.
  JS still owns hoisting, lexical conflicts and Annex B.
- Reused `lambda_source_point_at` for parser errors with the existing
  one-based line and zero-based byte column convention. Disabled unused
  structural metrics in production. Tools can still request them.
- Corrected `bench_c_frontend` to require successful validation and indexing
  from the pass manager. It previously ran `js_check_early_errors` a second
  time. The new benchmark measures less work by definition. **Discard old
  benchmark comparisons** or run the corrected harness on both revisions.
  Compare production release timings independently.

### 2. Preserve statement chains and bound list construction cost

**First behavioral change.** Cover [the existing decorator fixture](../../test/ts/decorators.ts)
at top level, in a block, in an invoked function and in a switch arm.
Add two decorators, a following statement, a final decorated declaration
and a nested namespace. Verify call order, one visit per statement, binding
identity, final span and emitted output. A namespace also lowers to a
declaration plus an invocation. A syntax-only differential cannot catch a
lost call.

1. Replace the two nearly identical `js_c_link_*children` loops and the
   program-only reverse splice with one ordered list builder. Make a single
   child, an owned statement chain and a filtered type-parameter sentinel
   explicit at the call site. The builder owns a head and a tail. Consume
   a chain once and preserve its terminal link. Counts used for arity refer
   to parser children, which may differ from emitted statement counts.
2. Carry the last expression of an open sequence in transient construction
   state. Compare recording a tail with the pending sequence against
   reducing a whole comma run once. The former preserves the parser event
   stream. The latter increases pending width and changes the reference
   reduction sequence. Prefer the former if wide-input memory stays within
   budget. Never add a pointer to every retained `AstArrayNode` or borrow
   `AstNode::next` as a temporary tail. Nested sequences need independent
   state. Preserve the existing grouping, length, spans and evaluation order.
3. Inspect `build_ast.cpp:16987` and `:17021` alongside the JS changes.
   Lambda's `syntax_append` also walks the prefix in several fixed loops.
   `syntax_append_reduction_list` already caches stable heads. Use the
   simpler head/tail primitive in both fixed-loop builders where possible.
   Lambda's `syntax_detach_tail` defers trailing declarations for resolution.
   Keep that behavior, alias grouping and the cache policy in Lambda.
   Extract the common primitive after both clients work (**D8.2.3**).
4. Delete superseded append loops and obsolete wrappers in the same change.
   Keep the stable-head cache until all relevant left-recursive callers have
   a measured replacement. Check empty, singleton, wide, grouped and nested
   lists, plus declarations and imports with multiple clauses.

**Exit.** The nested decorator reproductions match the top-level control.
The count of traversed sibling links is linear in input width, including
interleaved nested expressions. Doubling large input sizes should approach
2× in release. Use a deterministic structural assertion in unit tests and
record timings separately. Report scratch high-water bytes and retained
pool bytes for the wide array and comma controls.

### 3. Split reduction dispatch around a checked child view

Keep `parser/js_parser.c` a C grammar. Give `js_c_parser.cpp` ownership of
source/mode checks, memory polling, failure reporting and dispatch. Move a
family only when its shared entry and result contract is clear.

| Reduction family | Owns | Special cases to preserve |
|---|---|---|
| Expressions and patterns | Leaf classification, unary and binary forms, members, calls, destructuring | Elisions, optional chaining, grouped spans, rest, defaults and computed keys |
| Statements and declarations | Control flow, variables, functions, classes and module records | ASI, missing bodies, catch scopes, multi-statement results and named exports |
| TS-specific forms | Types, parameter metadata, enums, namespaces and decorators | Erased type children, synthetic literal slots and declaration order |
| Program | Consume pending top-level statements, set source start, strict directive and root | Empty input, hashbang, comments and a final declaration chain |

Use one checked entry per reduction for arity, stack bounds, span containment
and source order. Preserve the enclosing reduction span when grouping or type
syntax widens it beyond the retained node's range. Provide access to one
child, an optional child and a borrowed range without copying node pointers
through a second wide array where possible. A borrow expires on the next
stack mutation. Keep the stack on the tracked builder for abort recovery.

Route by form and validate the allowed kind for shared forms. Keep the
program's zero-count contract explicit. Align form names in diagnostics with
the accepted forms and exercise every valid kind/form pair. Replace the
four competing pop/take conventions once the last caller moves. Preserve
the failure kind, form, span and memory limit polling at 4,096 reductions
on applicable browser inputs. An unsupported reduction must abort the build.

**Exit.** Compare the actual sink output, including chain order and
diagnostics, on JS and TS. Preserve parser-only runs with a null sink and
arrow probes with a suspended sink (`js_parser.c:1312`). Measure pending
stack and wide-child scratch separately. Only remove `reduction_children`
after the last contiguous-array consumer disappears. A shared parser ABI
would first require reconciling Lambda's absent-value sentinel, structural
hash fallback and JS speculation. Leave that ABI out of the current change.

### 4. Build common node shapes directly from typed tokens

Replace the three operator allowlists, source slice and string decoders with
one checked JS token-to-`Operator` mapping. Preserve the grammar's binding
power and associativity. Unary `+` and `-` differ from binary forms. Keep
prefix/postfix, update versus assignment, `in`, `instanceof`, strict equality,
logical assignment, `await`, delegated `yield` and TS `as`/`satisfies` explicit.
An unmapped pair must reject the reduction. The old unknown-spelling path
logs and returns `OPERATOR_ADD`. No incorrect operator was observed in the
measured corpus.

Start with the two real clients at `build_ast.cpp:3532` and
`js_c_ast_helpers.cpp:243`. Extract a typed header initializer and, only
where both clients set the same fields, shape initialization for calls,
unary/binary expressions and flow nodes. Keep type decisions in the active
profile (**D8.2.1–D8.2.3**). Combine JS call/new and while/do-while setup
using existing node kinds and form flags. Continue to use `ast_plan_call_shape`.
The type census can share counting by reason, but the clients return
different representations of `any`.

**Retire** `js_operator_from_string`, `js_unary_operator_from_string` and
their allowlists when all consumers use the mapping. Remove constructors
that only rename a now-identical shape. Keep `JsIfNode`'s branch scopes,
the compact JS binding entry, Lambda syntax tails, GC ownership and
`UINT32_MAX` for synthetic literals. Test token coverage in both directions,
including malformed input, and compare AST dumps, type outcomes, source
locations, BigInt/string cache slots and both execution tiers.

### 5. Isolate TypeScript construction and source decoding

Move the TS declaration and synthesis routines at `js_c_parser.cpp:184–605`
to the TS adapter under `lambda/ts/`. Pass the checked children, source
range, name pool and existing typed constructors. Remove dependence on the
JS sink's mutable value stack from the adapter. Keep `ts_type_parser` and
the type registry as the language-specific authorities. Emit the final
shape before binding (**D8.2.2**). Avoid an extra conversion pass.

For identifiers, compare `js_c_decode_identifier_name` with
`normalize_unicode_escapes` in `js_early_errors.cpp:240`. The validator
needs the original spelling to detect escaped reserved words, even after
interning. Use the decoded name plus validated raw span when they describe
the same token. Preserve the import path that retains a decoded name with
no raw local span. Keep cooked and raw templates, invalid tagged escapes,
surrogates, directive spelling and Annex B octal behavior distinct. Reuse
the existing library escape primitives instead of generalizing Lambda
string rules to JS.

**Exit.** Run all TS golden cases, nested declaration checks, escaped
keywords, import aliases and directive prologues. Remove repeated raw
name parsing and manual Unicode decoding only once diagnostics and rejection
locations match. Verify the type-only sentinel cannot enter execution and
that class-field initializers retain their owning script.

### 6. Clarify binding and early-error responsibilities

`js_rebuild_direct_scope_graph` constructs the graph once on the ordinary
path. The name is misleading. Keep the predeclaration phase and deferred
Annex B reads until tests demonstrate equivalent binding IDs. Replace
manual push/pop sequences with a scoped operation that restores the previous
scope on every normal failure path. Keep compiler recovery explicit across
non-local exits. Reuse `ast_visit_binding_pattern_children` for structural
pattern descent only where the JS mode visits all the same children.

- Give declaration collection, pattern binding, reference resolution and
  diagnostics explicit inputs. Document the one owner for each write to
  `NameEntry`, slots and the identifier's resolved entry. Retain TDZ,
  simple catch redeclaration, parameter environments, private names,
  sloppy block functions, mapped arguments and direct eval in JS.
- Compare the provisional expression type with post-binding
  `refresh_js_binary_type`, `refresh_js_assignment_type` and
  `refresh_js_conditional_type`. Remove a provisional computation only
  when no earlier consumer needs it. Leave the resulting effective type
  on the AST (**D8.2.5**). Guard against double-counting the type census.
- Keep source-aware strict directive checks. The body check inspects
  trivia before a string literal and must distinguish parentheses, escapes
  and earlier non-directive statements. Retain those distinctions when sharing
  directive scanning.

**Exit.** Compare declaration, read/write, capture and slot identities on
the same parsed programs before and after. Pin first error order and location
in script, module, eval and TS modes. Include 768 Unicode bindings, shadowed
imports, strict non-simple parameters and a nested function with direct eval.
Delete redundant scope wrappers and duplicate traversals once their last
distinct semantic action has a named owner.

### 7. Enumerate edges once and reuse function facts

Separate the structural edge visitor from JS semantic analyses currently
co-located in `js_ast_children.cpp`. The core visitor emits `next` and the JS
adapter filters a parent's sibling by pointer equality, then iterates each
child chain. The extension visitor instead passes heads to the index.
Predicate queries stop early for extension rows but keep examining core
children after a match. These are different traversal contracts.

1. Define the core operation on a single edge or a list head with explicit
   sibling handling. Adapt the index, Lambda visitor and JS visitor to the
   same ordering. Use one extension catalog for both traversal and coverage.
   Classify true leaves, including regex and template elements. Ensure each
   sibling contributes exactly once to IDs, parent links and subtree ranges.
2. For predicates, stop after a match at both layers. Today the only direct
   external user is the compact generator yield query. Confirm it is free
   of side effects. Test counting visitors and a throwing or forbidden
   second callback after an early match.
3. Instrument calls and visited nodes for `js_ast_collect_parameter_facts`
   and `js_ast_collect_function_facts`. The validator, activation planner,
   interpreter and MIR planner ask overlapping questions. First share
   results within a pass. Publish identical definition-wide facts on an
   existing definition or scope only if repeated demand and retained bytes
   justify it. Keep subtree queries distinct, including the body-only
   direct-eval checks used by per-iteration environments.
4. Pin the semantics of nested functions, arrows that observe lexical
   `this`/`arguments`, method computed keys evaluated by the enclosing
   function, do-while order, template lists and top-level await. Keep
   suspension ownership checks until an explicit edge role proves the
   same result. Preserve batched `ast_index_append_profile_batch` for
   synthetic class fields and the private clone overlay.

**Exit.** Compare dense IDs, owner functions, use/def links and activation
layouts before and after clone, append and rebind. Record index time, visits
per node and retained size. Remove the pointer-based sibling filter, duplicate
catalog lists and superseded scans only after these tests pass. **D8.2.4**,
**D8.2.5**, **D8.4.1** and **D7.4.1** rule out private core walkers, mutable
per-site caches and parallel per-node fact tables.

### 8. Make mode, pass completion and script ownership explicit

Resolve [JS02-L4](../jube/JS_Issue_Ledger.md#js02-l4) before sharing the
result of automatic mode detection. The raw lexer in `js_c_source_is_module`
never updates its initial regexp goal. For `const half = 4 / 2; export {half};`
it fails at the slash. The parser accepts the text in module mode. Share
lexical-goal transitions with the C parser and cover division, regular
expressions, templates, `import()`, `import.meta`, ASI and nested braces.
Verify the parser's contextual handling of control headers and block
boundaries. A single previous-token heuristic needs those tests too.

Track the resolved mode once per exact source and profile. Trace the CLI
(`main.cpp:5536`), import discovery (`js_module_ast_prebuild.cpp:29`), AUTO
(`js_c_parser.cpp:2123`) and MVP (`js_mir_mir.cpp:8745`) to count duplicate
scans. A wrapped CommonJS source can have different bytes. A caller that
knows the mode should pass it explicitly. Preserve forced JS, TS, module,
dynamic source and strict context (**D8.4.2–D8.4.4**, **D8.4.6**, **D8.5.1**).

Replace `build_index` and `pass_count--` with a requested completion fact.
Use the shared pass manager to distinguish diagnostics from consumable
results. The current public boolean reports whether a bound root survived.
The new `JsAstStructure.PublishesOnlyCompletedFrontendPasses` test pins the
following outcomes for ordinary syntax, binding and validation paths.

| Case | Return | Root | Last successful fact | Consumer |
|---|---|---|---|---|
| Syntax rejection | false | absent | none | Report the parser location |
| Binding rejected, e.g. duplicate `let` | false | absent | AST | Report the declaration conflict |
| Bound AST with an early error | true | present | bound | Diagnostics only |
| Successful module request scan | true | present | validated | Read declaration specifiers |
| Successful executable parse | true | present | indexed | Adopt and plan execution |

[JS09-L1](../jube/JS_Issue_Ledger.md#js09-l1) reproduces a failure at
`js_ast_prebuild_discover_imports`, which checks only the boolean and root.
With prebuild enabled, an importer rejected by validation still triggers
a duplicate-binding diagnostic from a child. With prebuild off, only the
importer error appears. A binding failure in the importer already stops
discovery. Both releases showed these results (`prebuild.json`).

Require validation before accepting module requests. Return speculative
diagnostics to the execution owner so only one copy is reported. Verify
that no child is enqueued for an invalid importer and no invalid template
enters the cache. Keep the existing
validated, index-free discovery path until a measurement justifies a
different approach. A second grammar for imports would drift.

Split `js_scope.cpp` by lifetime. Keep bindings and declaration conflicts
there. Move script creation, cleanup, adoption and recovery to a script
owner, cache lookup/admission/clone to the cache adapter, and synthetic
field preparation to the AST extension owner. Narrow `js_transpiler.hpp`
so parser clients avoid MIR preamble and execution APIs. Keep the existing
`JsTranspiler : JsScript : Script` prefix transfer until all producers and
consumers agree on an alternative. Free parse scratch on success, failure
and abort, and never expose it through a retained template. Use the existing
allocator context and precise slot roots (**D5.2.1**, **D6.3.3**).

**Exit.** Delete the boolean phase shortcut, duplicate mode scans for
identical inputs, redundant wide header exports and transitional shims in
the changes that remove their final callers. Verify static import diamonds,
single-flight claims, failure wakeups, eval with caller bindings, cold
versus warm cache behavior and two fresh realms. Respect **D8.3.5**.
Keep one AST template per cache identity with fresh execution state.

## Acceptance and verification

- **After each change**, rebuild the affected projects from
  `build_lambda_config.json` using the normal build generator. Run the C
  parser, pass manager and builder groups. For changed file boundaries,
  check the generated targets for the main, no-MIR and headless builds,
  including stale archive members.
- **On structural changes**, compare retained shapes and ordered edges,
  source spans, scopes, binding IDs, facts, rejection locations and results.
  The existing human-readable dump covers a subset of fields. Compare
  full index invariants with native tests. Include TS, class-field overlays,
  failed builds, wide programs and the module scanner controls above.
- **At integration**, run the Lambda baseline and JS AST/MIR file parity.
  Require the pinned Test262 baseline in both tiers for semantic changes.
  Exercise the DOM and module consumers, class-field reuse, forced GC and
  poison tests. Run the Radiant baseline for the shared builder and
  browser integration milestones. Keep emission diagnostics and the
  release dump path operational (**D8.6.1–D8.6.3**).
- **Measure retained memory** separately from temporary peaks, preserving
  the compact scope/entry layouts, index and cache savings tracked in the
  [pool plan](Lambda_Impl_JS_AST_Pool_Memory.md) and
  [second memory pass](Lambda_Impl_JS_AST_Memory_Round_2.md). The earlier
  224-page combined result is a historical comparison. Re-run on fixed
  inputs before making a new retention claim.
- **Consolidation exit** remains **D8.6.4**. Across the complete runtime
  and JS compiler program it requires at least 2,000 net lines removed,
  10% lower Lambda compile time and 20% lower JS compile time on repeated
  fixed release manifests. Report finalized MIR volume. Exclude cache
  hits, source moves, formatting and comment churn. Neither this review
  nor the diagnostic seven-library sample establishes those targets.

### Stage 1 reproduction and evidence

The reviewed release control is the retained host from `eb7b5aeb7`.
`git diff eb7b5aeb7 4af87445d -- lambda` is empty. Both control and
candidate used the split release profile on macOS arm64. SHA-256 prefixes
are `ccb90340b425` and `f753263f6b27`, respectively. Check the executable with
`test/benchmark/run_benchmarks.py`'s `check_release_build` before measuring.
The local logs and JSON below are relative to `temp/js-ast-review/`.

| Check | Result on the cleanup | Local evidence |
|---|---|---|
| Debug parser, compiler passes and builder/ownership groups | 25 + 3 + 19 passed. All 19 JS tests passed again with forced GC and freed-memory poisoning. Both helper catalog gates passed. | `checked-focused.log`, `forced-gc.log` |
| Release parser benchmark | All 7 JS and 19 TS benchmark inputs completed the required passes | `final-release.log` |
| Parser differential | 624/624 accepted by both parsers. This checks recognition. | `candidate-diff.log` |
| Release output comparison | 603 identical JS dumps, the same single Zod rejection, 20 matching TS goldens | `before.json`, `after.json` |
| Lambda baseline, debug AUTO | 5,329 passed, 6 validator skips, no failures on the full rerun | `baseline.log`, `baseline-local.log` |
| JS file parity, debug | 584/584 each in AST and MIR, zero divergences | `js-files.json` |
| Focused Test262, release | 3,395/3,395 each in AST and MIR | `test262-builder.log`, `language-cases.txt` |

The sandboxed baseline reported 17 failures in local listeners, playback,
sync and WebSocket fixtures. The full 31-suite baseline runner passed with
local access and offline audio using the same rebuilt executables. For
Test262 use `LAMBDA_TEST262_EXE` pointing to the candidate and
`test/test_js_test262_gtest.exe --batch-only --run-async --batch-file=…`
once per `--ast-only` and `--mir-only`. Select the following name prefixes
from `test/js262/test262_baseline.txt` with an extended regular expression.

```text
^language_(identifier|literals_|statements_(try|let|do|const|block)_|block_|expressions_(object|template)_|reserved_|future_|keywords_|directive_|computed_|module_|line_|asi_|white_|destructuring_|rest_|comments_)
```

Stage 1 covered the builder, shared runtime consumers and both JS tiers.
The later integration results are [above](#verification-for-stages-28).

```sh
mkdir -p temp/js-ast-review
make build-lambda-split SPLIT_PROFILE=release SPLIT_OUTPUT=temp/js-ast-review/lambda-final.exe
make -C build/premake config=release_native -f test_js_parser_benchmark_gtest.make
./test/test_js_parser_benchmark_gtest.exe --gtest_filter=JsParserBenchmark.PreloadedRecognizerAndFrontend
JS_EXEC_BACKEND=ast JS_MIR_INTERP=0 JS_TRANSPILE_TIMING=1 temp/js-ast-review/lambda-final.exe js --no-log test/js/lib_ajv.js
make build
make -C build/premake config=debug_native test_js_c_parser_gtest test_compiler_pass_gtest test_js_script_gtest
./test/test_js_c_parser_gtest.exe
./test/test_compiler_pass_gtest.exe
./test/test_js_script_gtest.exe --gtest_filter='JsAstStructure.*:JsDirectScope.*:JsScriptOwnership.*:JsInterpreter.Reuses*Ast*:JsInterpreter.SingleFlightsCommonAstTemplateBuild:JsInterpreter.KeepsSynthesizedTypeScriptEnumLiteralsOutOfAstLiteralCache:JsInterpreter.WideScopeIndexPreservesIdentityAndCrossScriptSpelling:JsInterpreter.AutoPrebuildsStaticImportClosureAsAst:JsInterpreter.EvalContextUsesBoundFactsAcrossBackends'
make test-js-parser-diff
make test-lambda-baseline
node test/run_js_parity.mjs --suite=js --report=temp/js-ast-review/js-files.json
```

For the timing table, run the Ajv command with each of the seven filenames
and add `--document test/js/dom_jquery_lib.html` for jQuery. Remove other
JS and Lambda environment overrides. Check source bytes and successful
exit before extracting `parse_build_ms`, `bind_ms`, `validate_ms` and
`index_ms`. For reduction frequencies, pass a counting `JsParseSink` to
`js_parser_parse_source` in `JS_PARSE_SCRIPT` mode, incrementing by form and
child count. The recognizer timing uses no sink and metrics on, three parses
per sample, one warm-up and 11 measured samples. Evidence includes
`release.json`, `recognizer.json` and `scale.json`.

The first reference build found a stale ABI pair. The checkout's generated
TypeScript parser expects `TSFieldMapSlice` from the bundled ABI 14 header.
Building that archive with `make -C lambda/tree-sitter-typescript CPPFLAGS="-include $PWD/lambda/tree-sitter-typescript/tree_sitter_parser.h" libtree-sitter-typescript.a`
selected the matching header. No vendor source change is part of the review.
The final `make test-js-parser-diff` passed using that archive.

For each entry in the resulting `temp/js-parser-poc/manifest.tsv`, verify
the input hash. Run `--emit-js-ast-dump <file> --no-log` for JS and
`ts <file> --no-log` for TS using both release executables. Compare exit
codes and both output streams byte for byte. Check TS stdout against each
golden, trimming trailing whitespace as the TS harness does. Keep the
pre-existing AUTO failure visible even when both builds agree.
