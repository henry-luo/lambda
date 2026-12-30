# Radiant sublayout structure

Grid, flex and ruby now share the child projection they need for sizing and
placement. Table layout indexes columns during placement. Flex and grid share
ordering, and scalar measurements avoid saving a whole subtree. Block flow,
positioned layout and fragmentation use smaller stages with explicit inputs.
Each formatter retains its own placement rules.

## Current checkpoint

- 2026-12-24 on macOS arm64. Lambda `master` at `6a727071f`, Radiant at
  `12c86ce` and Input at `626d0bc`. The refactoring is in the Radiant
  working tree. The first milestone added shared projection, fixed
  [RI-365](<../Radiant_Issue_Ledger (fixed).md#ri-365>) and replaced the
  nested grid correction scan.
- All three subsequent stages are implemented. The native layout suites
  pass, including [RI-361](<../Radiant_Issue_Ledger (fixed).md#ri-361>) and
  [RI-360](<../Radiant_Issue_Ledger (fixed).md#ri-360>). The subsequent
  [RI-300 repair](<../Radiant_Issue_Ledger (fixed).md#ri-300>) restores
  both StateStore links. Each runs all 39 tests successfully.
  Host and release verification is complete. The [white-space lookup follow-up](#white-space-lookup-cost)
  resolves [RI-366](<../Radiant_Issue_Ledger (fixed).md#ri-366>). The starting
  diff for this comparison is `temp/radiant-layout-impl/starting.patch`.
- The later stages build on the existing
  [retained-layout record](Radiant_Impl_Retained_Layout.md) and
  [fragmentation plan](Radiant_Impl_P7_Fragmentation.md).

## Layout boundaries

`layout_flow_node` handles DOM traversal, budgets, and dispatch to block or
inline flow. `layout_block_inner_content` selects a specialized formatter
for the inner display or element role. Flex and grid already have separate
preparation, sizing, and final-content stages. Table layout has shared
metadata, border and caption modules. Pagination and multicolumn layout use
ordinary formatters and own how their results are fragmented.
[Flow entry](../../radiant/radiant/layout.cpp#L4699) ·
[Inner formatting dispatch](../../radiant/radiant/layout_block.cpp#L6517) ·
[Table border module](../../radiant/radiant/layout_table_border.cpp)

**D9.1.1v4** says “Radiant owns native event collection, layout, rendering
and the state store.” **D9.1.3v2** assigns implementation to the declaration's
provider or its dependency. Keep the shared layout code inside Radiant.
**D5.1.4** and **D5.5.1** define mark and rewind lifetimes. **D5.5.1** specifies
“Each scratch stack owns its own arena.” A projected child array can borrow
view-tree nodes while its scratch mark is live. **D5.5.2** requires retained
GC values to be copied into the document arena or kept under a registered
root that lives at least as long as the document. **D5.5.3** provides for
reusing valid retained presentation structure. Reuse across passes requires
a separate validity and ownership check. **D9.5.6v2** supplies the package
layout interface used by MathML. [Formal design](../../doc/Lambda_Formal_Design.md)

## Implemented shared child projection

The old grid pass repeatedly counted or collected the same child sequence.
The ordinary full path made eight enumeration walks across container setup,
style setup, measurement, solver input, and absolute positioning. The shared
collector now enumerates the projected children once per grid pass. It uses
rendered order, includes assigned slot children, skips hidden boxes and
consumed paged rows, and retains the text policy required by the caller.
Text participation is evaluated after generated siblings are available.
Intrinsic min-content and max-content still solve their own track constraints.
[Projection](../../radiant/radiant/layout_containing_block.cpp#L87) ·
[Grid preparation](../../radiant/radiant/layout_grid_multipass.cpp#L436)

The count-before-collection contract also made newly materialized
`display: contents` pseudo-elements compete with authored children for a
fixed number of slots. A subsequent grid stage could encounter an authored
node that was never initialized as a grid item. The new collector grows under
the caller's scratch mark. Grid and flex size their solver arrays from the
resulting projection. Grid keeps the CSS `order` sequence for placement and
source order for ordered effects. Positioned flex collects after restoring the
parent flex context, when its solver's scratch storage has been released.
[Flex preparation](../../radiant/radiant/layout_flex.cpp#L1595) ·
[Positioned flex](../../radiant/radiant/layout_flex_multipass.cpp#L762) ·
[RI-365](<../Radiant_Issue_Ledger (fixed).md#ri-365>) ·
[Regression](../../radiant/test/test_layout_dynamic_gtest.cpp#L1835)

Retired the count-first API, fixed-capacity collector, grid's per-stage
`GridNodeScratch`, grid-specific collector, and empty-grid positioned-child
discovery pass. Also removed the unused projection style-reset option and
the flex item-capacity guard that enforced the old estimate. Grid-only
preparation stages now have file scope. The positioned solver consumes its
caller's projection, including grid-line placement for positioned-only grids.
[Positioned solver](../../radiant/radiant/layout_abs_children.cpp#L40)

### Grid row correction

Final content can outgrow the contribution used during track sizing. The
old correction scanned every item for each eligible row. The new correction
classifies rows, reads each item's final contribution once, and applies the
per-row maxima in track order. It preserves the caps, the minimum contribution
for definite grids, and eligibility for scroll containers, single-row items,
and fixed or flexible tracks. Work grows with the sum of rows and items. The
scratch maximums stay live for the correction under **D5.5.1**. The nested
scan was removed from the grid coordinator.
[Row correction](../../radiant/radiant/layout_grid_multipass.cpp#L137) ·
[RAD09-3](../Radiant_Issue_Ledger.md#rad09-3)

## Stage 1 — Table column facts

Slot placement indexes the first column and group at each ordinal, including
groups without children. It records occupied tracks as it places spans and
marks every collapsed track. Effective width scans backward to the last active
column. The authored property span and the geometric span retain their separate
meanings. Auto layout can inherit a group width. Fixed layout still distributes
the remaining width over eligible tracks.

For a 120-column table the old width loop made 240 full source traversals.
Each call to compute the effective count made 120 more, including calls
during group placement. The index takes one source traversal for those
lookups. The fixed width solver still visits authored definitions in order.
The collapsed-border solver borrows the index. Intrinsic sizing can build an
index before placement. Each cell retains two document-owned view references
for background paint. This removes two source searches per painted cell.
The cost is two pointers per cell, 16 bytes on arm64. They refresh on
placement and restore with the cell's flow result.
No scratch pointers escape the pass (**D5.5.1**, **D5.5.3**).

The width solver now separates cell measurement, authored constraints,
spanning contributions, and fixed and automatic distribution. Placement
counts spans so the two distribution orders share one contiguous scratch
array. Tables without spanning cells skip that array and the copy of the
unspanned widths. Retired the per-column search API, the separate border
owner arrays, heap metadata factory and per-span list allocations.

Normal block flow now classifies table children once. A second pass is needed
only when unwrapping stale anonymous boxes changes the sibling chain. This
keeps mutation repair available without a separate search for authored
table children in every ordinary block.
[Source index](../../radiant/radiant/layout_table.cpp#L3065) ·
[Width solver](../../radiant/radiant/layout_table.cpp#L6752) ·
[Cell paint](../../radiant/radiant/render_background.cpp#L135) ·
[Span mutation test](../../radiant/test/test_layout_dynamic_gtest.cpp#L2019)

## Stage 2 — Flex finalization and measurement storage

Flex and grid scan CSS `order` for inversions. Already ordered items need no
copy. Otherwise the original position breaks ties during sorting. An inverse
permutation lets descendant layout run in source order while line corrections
use CSS order. This replaces two insertion sorts and two source-array copies.
Flex now tests membership once in the finalizer and records the assigned and
completed heights for each eligible item. Anonymous text has its own geometry
step. The row and column finalizers now work from those records, including
for an empty projection. A changed height triggers replay only when content
reads the block constraint. The raw DOM fallback, count pass, parallel height
arrays and repeated filtering are gone.
[Order](../../radiant/radiant/layout_containing_block.cpp#L10) ·
[Final content](../../radiant/radiant/layout_flex_multipass.cpp#L2078) ·
[Order mutation test](../../radiant/test/test_layout_dynamic_gtest.cpp#L2044)

For [RI-361](<../Radiant_Issue_Ledger (fixed).md#ri-361>), a projected
percentage-width title had no block view at the first query. The intrinsic
helper skipped the containing-block scope and used the outer width. Resolving
it against 240 px from the start gives a 108 px heading and a 334 px column.
Hiding the forced break gives 72 px and 298 px respectively.
[Containing block](../../radiant/radiant/layout_flex_measurement.cpp#L233)

`LayoutMeasureScope` now distinguishes trial flow, preserving fragments, and
a scalar box query. A scratch list restores descendants before their parents
without a heap pointer array. Full flow still snapshots the subtree. Replaced
and form size probes save the root box alone. A select with twelve text-only
options therefore saves one box instead of 25 on each scalar miss. The option
loop measures the selected and widest labels together. Generated descendants
use their own restoring intrinsic queries. Only full layout places options.
The existing cache keys and invalidation rules remain in force.
[Snapshots](../../radiant/radiant/layout_pass.cpp#L148) ·
[Control sizing](../../radiant/radiant/layout_form.cpp#L909) ·
[Preservation test](../../radiant/test/test_layout_dynamic_gtest.cpp#L2068)

<a id="rad08-3"></a>

### Flex distribution follow-up, 2026-12-29

[RAD08-3](../Radiant_Issue_Ledger.md#rad08-3) reproduced on Radiant
`c3a23e1` with an 8192 px line. Successive maximum widths froze one
item per pass. A ten-pass ceiling left the last item at 0 px with 8 px
still available. A second exit discarded remainders below 2 px.
Under **D10.1.10** and [CSS Flexbox §9.7](https://www.w3.org/TR/css-flexbox-1/#resolve-flexible-lengths),
each unfinished iteration freezes at least one item. The line's item
count therefore bounds the loop. A balanced pass finishes immediately.

`FlexFreezesEveryConstrainedItemBeforeSharingTheRemainder` checks
redistribution to two remaining items at 4 px and 0.5 px each. The
three original controls now finish at 16, 8 and 4 px in both hosts.
See `temp/ri-four/final/flex.json` and `temp/ri-four/host-final/flex.json`.
This change leaves the independent nesting safeguard in place.

## Stage 3 — Block, inline and fragmented layout

- Block dispatch separates replaced content, normal flow, flex and grid,
  margin trimming, float fitting, fieldsets and final sizing. The first
  streamed batch now enters the float prescan once instead of twice. Later
  batches retain the line-start check. Discovery stops at the first float.
  Float bottom calculation is shared with positioned layout. Positioned
  descendants use one containing-block calculation and distinct sizing,
  preparation and inset stages. SVG `foreignObject` applies viewport constraints
  through the axis helpers and scopes descendant layout to its own context.
  [Dispatch](../../radiant/radiant/layout_block.cpp#L6517) ·
  [Float fitting](../../radiant/radiant/layout_block.cpp#L7909) ·
  [Positioned sizing](../../radiant/radiant/layout_positioned.cpp#L2343)
- Measurement, inline flow and paint use one inherited text-transform lookup.
  An explicit `none` stops inheritance. Probes that precede view setup can
  read declarations alone. Intrinsic and used breaks now share word-break,
  overflow-wrap and line-break values in one ancestor walk. Each value
  stops at its own declaration. Inline lookahead skips overflow queries
  and skips the walk entirely for nowrap. The caller still knows the available
  line width, bidi and tab state, float exclusions and emergency break policy.
  Shaping reuses the run's autospace flags. Runs without autospace skip
  its bidi scan and pair classification. Spacing trim is read once for
  both the mode and its enable check.
  [Text breaks](../../radiant/radiant/layout_text.cpp#L601) ·
  [Transformation](../../radiant/radiant/layout_text.cpp#L431) ·
  [Inheritance test](../../radiant/test/test_layout_dynamic_gtest.cpp#L2651)
- Paged rows store one contiguous result per lane, width and consumed prefix.
  Repacking can address a row directly. A complete measurement cannot be
  replaced by a partial one at the same width. Item membership is checked
  before applying a captured `LayoutFlowResult`. The old linked entry per
  row and temporary reorder array are gone. Paged flow and multicolumn layout
  share inherited orphan and widow defaults. Their probe caches stay separate
  because balancing uses existing line metrics and paged probes depend on
  the committed prefix, fragmentainer width and flow journal.
  [Line limits](../../radiant/radiant/layout.hpp#L2216) ·
  [Paged rows](../../radiant/radiant/layout_paged.cpp#L5296)
- Ruby pairing, list and generated effects, and the MathML package callback
  remain with their owners. The shared traversal and box constraints do not
  change the package interface under **D9.5.6v2**.

## Verification after stages 1–3

The rebuilt host passed the 8,584-case Radiant baseline with 8,267 full
passes, 297 partials, 20 skips and no unexpected failures. All 18 layout
suites matched the prior pass, partial, failure and skip counts. Of 5,936
layout cases, 5,630 passed fully. The 2,360 individual GTest outcomes
available in both reports also matched. All 682 Scene3D tests, 337
UI automation tests, 201 document tests and 180 paged media tests passed.
The run used offline audio, headless mode and macOS graphics services.
No reference data or tolerances changed.
[Host build](../../temp/radiant-layout-impl/build-qualified.log) ·
[Host results](../../temp/radiant-layout-impl/host-qualified.log) ·
[Layout counts](../../temp/radiant-layout-impl/host-qualified-results/_layout_baseline_results.txt)

The debug archive closure and the Radiant layout cast check passed. All 89
casts were marked. The seven native suites below passed all 502 tests.

| Native suite | Passed | Evidence |
|---|---:|---|
| Dynamic layout | 159 | [Results](../../temp/radiant-layout-impl/test_layout_dynamic_gtest.log) |
| Paged fragmentation | 126 | [Results](../../temp/radiant-layout-impl/test_paged_fragmentation_gtest.log) |
| Display list | 107 | [Results](../../temp/radiant-layout-impl/test_display_list_gtest.log) |
| Retained display list | 66 | [Results](../../temp/radiant-layout-impl/test_retained_display_list_gtest.log) |
| CSS shapes | 30 | [Results](../../temp/radiant-layout-impl/test_css_shapes_layout_gtest.log) |
| Custom layout | 13 | [Results](../../temp/radiant-layout-impl/test_layout_custom_gtest.log) |
| Reconcile host | 1 | [Results](../../temp/radiant-layout-impl/test_radiant_event_reconcile_host_gtest.log) |

The isolated custom layout target now uses the same style and form providers
as its package test. This removes its nine duplicate symbols. The separate
StateStore target initially reported 61 duplicate symbols. It now links the
archive with the common rule and registers the fixture through the event host.
The independent source-only target still needs its isolated providers.
[StateStore link](../../temp/radiant-layout-impl/state-original.log)

The original CSS Ruby comparison returned the same scores on every fixture.
Both release builds passed 60 of 212 cases, with 152 existing mismatches and
zero runner errors. The [M34 follow-up](Radiant_Impl_CSS_Ruby_WPT.md#m34--standalone-geometry-and-annotation-defaults)
tracks repairs and remaining differences.
[Starting Ruby scores](../../temp/radiant-layout-review/ruby-after.json) ·
[Final Ruby scores](../../temp/radiant-layout-impl/ruby-qualified.json) ·
[Case comparison](../../temp/radiant-layout-impl/verification-summary.log)

### Release measurements

The starting executable includes the first milestone. Both hosts used
`build-lambda-split SPLIT_PROFILE=release`. Each workload used a 900 × 6,800
viewport, a warmup, and 18 pairs alternating the first executable. The first
five workloads ran in two rounds of nine pairs, reversing the order in the
second round. A separate sorting stress test used one round of 18 pairs.
All six serialized view trees matched after removing only the timestamp.

Times are root layout medians in milliseconds, with the minimum and maximum
in parentheses. The change column uses the median percentage change within
each pair. It can differ from the percentage change between medians.

| Workload | Starting ms | Final ms | Paired change |
|---|---:|---:|---:|
| Three 120-column tables with groups and spans, auto, fixed and collapsed | 79.68 (77.53–102.40) | 8.55 (8.44–8.72) | −89.26% |
| 288 selects with 12 options each | 44.55 (43.85–66.15) | 28.49 (28.01–28.99) | −36.19% |
| 60 flex rows with a wrapping text column and 18 reordered grids each | 69.93 (68.61–70.99) | 71.33 (70.68–97.00) | +2.05% |
| 60 mixed flex, grid, table and multicolumn sections | 33.83 (32.89–34.82) | 33.89 (33.32–34.42) | +0.64% |
| 3,840 block and inline text boxes | 137.40 (134.04–161.35) | 139.92 (136.52–144.97) | +1.86% |
| One wrapping flex container with 2,400 items in reverse order | 20.49 (20.05–25.89) | 15.05 (14.81–17.12) | −26.60% |

Both hosts measured and reused 1,140 completed flex flows in the nested
case, with 1,140 flex-content calls. The reverse-order case exercises
2,878,800 potential shifts in the old insertion sort. The nested flex and block
slowdowns are tracked under [RI-366](../Radiant_Issue_Ledger.md#ri-366).
The mixed case was faster in eight of 18 pairs. These synthetic results
depend on workload and do not establish an overall page speedup.
[Harness](../../temp/radiant-layout-impl/benchmark.py) ·
[Round one](../../temp/radiant-layout-impl/final-benchmark.log) ·
[Round two](../../temp/radiant-layout-impl/final-repeat.log) ·
[Sorting stress](../../temp/radiant-layout-impl/order-large.log)

### White-space lookup cost

On 30 December 2026 the arm64 release samples showed repeated ancestry
walks from the paragraph collector and the inline whitespace predicate.
For each code point the collector looked up inherited white-space before
testing for a tab or newline. The inline predicate resolved styles for
runs that already contained non-space text. A UA lookup could also walk
the namespace chain on every ancestor, including tags with no white-space
default. These paths now test whether the lookup can affect the result.
The preformatted, form-control and namespace rules are unchanged
(**D10.1.10**, **D5.5.3**).

The [same runner](../../temp/ri-perf/benchmark.py) checked the entire
serialized view tree after excluding only the timestamp. The two starting
hosts and the layout candidate produced identical trees. Each comparison
used a warmup and 18 alternating release pairs. Columns show the median
root times and the median change within pairs.

| Baseline | Workload | Starting ms | Candidate ms | Change | Faster pairs |
|---|---|---:|---:|---:|---:|
| [First milestone](../../temp/ri-perf/legacy.json) | Nested flex | 67.45 | 51.57 | −23.62% | 18/18 |
| First milestone | Block control | 130.62 | 112.61 | −13.65% | 17/18 |
| [Current checkout before fixes](../../temp/ri-perf/layoutcompare.json) | Nested flex | 71.77 | 52.30 | −27.16% | 18/18 |
| Current checkout before fixes | Block control | 139.93 | 113.21 | −18.56% | 18/18 |

These comparisons isolate the layout candidate before the RI-265 ownership
work. Two more runs compared the first milestone with successive release
builds. All serialized view trees matched, excluding the timestamp.

| Release build | Workload | Starting ms | Candidate ms | Change | Faster pairs |
|---|---|---:|---:|---:|---:|
| [Viewer ownership](../../temp/ri-perf/final.json) | Nested flex | 69.73 | 53.13 | −23.77% | 17/18 |
| Viewer ownership | Block control | 133.60 | 116.03 | −12.97% | 18/18 |
| [Viewer and JIT ownership](../../temp/ri-perf/shipped-pairs.json) | Nested flex | 69.52 | 53.29 | −23.46% | 18/18 |
| Viewer and JIT ownership | Block control | 137.16 | 118.00 | −13.80% | 18/18 |

The timing evidence does not isolate which restructuring change introduced
the original difference.

## First milestone verification

- `make -j8 build-radiant-baseline`, `make test-gtest-result-counts`, and
  `make run-radiant-baseline` passed. The hosted gate reported 8,267 passed,
  297 partial, and 20 skipped. It includes 682 passing Scene3D unit tests and
  the layout, document, paged, UI, and visual baselines. The run used offline
  audio and headless test settings, with access to macOS graphics services.
  [Hosted results](../../temp/radiant-layout-review/host-rows-baseline.log)
- The native archive closure and Radiant integer-cast lint passed. All 46
  focused native tests passed. The full standalone dynamic suite passed 154 of
  155, with the same 298 px versus 334 px flex-height failure documented in
  [RI-361](../Radiant_Issue_Ledger.md#ri-361).
  [Native results](../../temp/radiant-layout-review/native-rows-dynamic.log)
- The two optimized hosts recorded identical per-fixture CSS Ruby scores across
  all 212 standalone WPT cases, including 60 passes and 152 existing
  mismatches. They produced identical view trees on the row-constraint control
  and the four timed workloads after removing the report timestamp. The
  deferred generated-content fixture completes on the updated host and aborts
  on the starting host.
  [Ruby before](../../temp/radiant-layout-review/ruby-before.json) ·
  [Ruby after](../../temp/radiant-layout-review/ruby-after.json) ·
  [Release comparison](../../temp/radiant-layout-review/benchmark.log)

### Release layout timing

Both executables were built with `build-lambda-split SPLIT_PROFILE=release`.
The comparison uses a 900 × 6,800 viewport, warmup runs and nine alternating
pairs per workload. The percentages are medians of paired changes in
`LAYOUT_PROFILE` root layout time.

| Workload | First comparison | Repeat |
|---|---:|---:|
| 80 grids with 48 cells each, projected children, and positioned siblings | 0.4% slower | |
| 60 sections with flex, grid, table and multicolumn content | 0.3% faster | |
| Three two-column grids with 720 rows each | 4.6% faster | 3.6% faster |
| Block and inline control with 3,840 text boxes | 2.2% slower | 1.7% slower |

On the tall-grid workload the original row correction made roughly 3.1 million
item checks. The new correction visits 4,320 items and scans the 2,160 rows
twice. Root layout medians moved from 125.6 ms to 119.9 ms in the first
comparison. The block-only control had a small slowdown in both runs. The
cause of the slowdown remains unconfirmed.
[Per-run measurements](../../temp/radiant-layout-review/benchmark-samples.json) ·
[Repeat measurements](../../temp/radiant-layout-review/benchmark-repeat.log)
