# Radiant codebase cleanup

**Status** — Planned cleanup implemented, 2026-12-23. The hosted aggregate
passed after the Scene3D fixture repairs on 2026-12-24. Standalone gate
failures are recorded below.

## Current checkpoint

- Tested on macOS arm64 with Lambda `master` at `acc506381`, Radiant detached
  at `34f89ffef`, and `lambda-input` at `626d0bc79`. The starting dependency
  worktrees were clean. The implementation is in the Lambda and Radiant
  working trees.
- Retired 3,177 backup lines and reduced production C++ and headers by a net
  383 lines. The native source sets were identical after backup deletion.
  They now include the CSS scroll and table border modules on all four
  profiles. The rebuilt archive matches the macOS arm64 manifest.
- Shared registry creation, inline alignment and native Backspace range
  construction. The shared range uses UTF-16 offsets for multibyte text
  (**D10.2.1**). [RI-359](<../Radiant_Issue_Ledger (fixed).md#ri-359>)
- Restored the Lambda-owned duplicate checker under **D9.1.1v4** and
  **D9.1.3v2**. The before and after Radiant scans each report 56 substantive
  clone families and 925 union duplicate lines.
- Native archive closure, focused ASan, visual parity, and hosted layout and
  document checks passed. The verification section includes the hosted
  aggregate rerun and the open native and standalone gate issues.

## Scope and review evidence

Radiant owns native layout, paint, event capture and state (**D9.1.1v4**).
Keep the archive independent of the Lambda runtime and use the existing
host interfaces (**D9.1.3v2**, **D9.5.6v2**). Keep document and scratch
allocations with their current owners, preserve generation checks when
retaining views, and preserve precise roots at adapter boundaries
(**D5.5.1–D5.5.3**, **D6.3.3**). Update source membership through the
owner manifest when a move requires it (**D9.1.5**).
[Formal Design](../../doc/Lambda_Formal_Design.md)

At review time the tracked engine directory contained **446 C, C++,
Objective-C++, header and definition files totaling 319,780 physical lines**.
That inventory includes
checked-in data headers and the excluded Core Graphics backend. The native
manifest expanded to **292 translation units** each for macOS arm64 and
x86_64, Linux x86_64, and Windows x86_64. On macOS ten of the entries are
Objective-C++ wrappers. The standalone entry point is built separately.
[Native manifest](../../radiant/build_targets.json)
[Standalone and archive targets](../../radiant/Makefile)

| Area | Review snapshot and cleanup boundary |
|---|---|
| CSS and table layout | `resolve_css_style.cpp` is 10,700 lines and `layout_table.cpp` is 8,011. CSS alignment already has its own module. Table metadata and caption handling have local owners. Scroll computation and collapsed borders have similar boundaries that can be extracted. [Alignment](../../radiant/radiant/css_alignment.cpp) · [Table metadata](../../radiant/radiant/layout_table_metadata.cpp) · [Table captions](../../radiant/radiant/layout_table_caption.cpp) |
| Rendering and SVG | `render_svg_inline.cpp` is 9,166 lines. SVG viewport and length operations serve layout, paint, and hit testing. Four rendering clients also repeat the same pool creation and document-resource registration. [SVG geometry consumers](../../radiant/radiant/svg_geometry_context.cpp) · [Paint layer registry](../../radiant/radiant/render_paint_layer.cpp#L136) |
| Interaction | `state_store.cpp` was 9,035 lines at review. Clipboard selection reads use canonical range and text-control state. The older view-walking extractors had no callers. Batching already has a separate implementation. [Selection readers](../../radiant/radiant/state_store.cpp#L8805) · [State batch](../../radiant/radiant/state_batch.cpp) |
| Larger layout and scene pipelines | `layout_multicol.cpp` is 12,306 lines, `layout_block.cpp` is 11,116, and `scene3d.cpp` is 13,487. Source-reading and formatting stages make better extraction boundaries than file size alone. [Retained layout work](Radiant_Impl_Retained_Layout.md) · [Fragmentation work](Radiant_Impl_P7_Fragmentation.md) · [Scene3D source interface](../../radiant/radiant/scene3d/scene3d_source.hpp) |

Earlier cleanup already established shared form descriptors, replaced-object
intrinsic facts, resource address resolution, raster operations, and export
sessions. The proposed changes build on those owners. Keep the accepted
distinctions between intrinsic measurement and actual layout and between
PaintIR recording and backend lowering.
[Centralization record](<Radiant_Impl_Centralize (done).md>)
[Prior cleanup closure](<Radiant_Impl_Clean_Up (done).md>)

## Phase 0 — Establish the implementation baseline

1. Capture the native source lists, profile, archive member lists, and
   focused test results at the start of implementation. Expand each source
   list with `python3 -B lambda-input/scripts/build_sources.py radiant radiant`
   and the relevant `--system` and `--architecture` arguments. Use the same
   fixtures and profiles for each before/after comparison. Record any
   baseline failure with its exact test and pinned revisions. Check the
   open standalone host-link and custom native test-link reports when
   qualifying those targets. [RI-338](../Radiant_Issue_Ledger.md#ri-338)
   [RI-300](../Radiant_Issue_Ledger.md#ri-300)
2. Treat the **146 Radiant unused-function warnings** as leads. The scan
   finds apparent orphans in live Canvas and WebGL code because the
   host provider tables form the symbol names with token pasting. Before
   deleting a compiled symbol, check tracked source and test references
   across all three owners, generated registration and exports, address-taken
   callbacks, and platform source inclusion. Check native and host links
   for each deletion group. [Scanner](../../utils/lint/dead-code/unused_function.py)
   [Host provider tables](../../lambda/module/radiant/radiant_module.cpp#L5754)
3. Restore the duplicate check through the Lambda tooling owner. The
   checker needs to resolve the submodule source roots and match its
   exclusions against the same paths Lizard reports. Validate the migrated
   markers and scan with Lizard before recording a duplication count. The
   direct source comparisons below can be reviewed independently.
   [Tooling issue](../Lambda_Issue_Ledger.md#radiant-duplicate-check-split-roots)

## Phase 1 — Retire dead source

The three tracked backups were deleted from the Radiant repository. All four
manifest expansions omitted them, and the search found their names only in
historical notes. The **3,177 lines** are repository cleanup, with zero change
to the archive source list.

| Backup | Physical lines |
|---|---:|
| `layout_table.cpp.bak` | 2,426 |
| `render_svg.cpp.bak` | 502 |
| `render_img.cpp.bak` | 249 |

The groups below were retired after checking definitions, declarations and
internal callers. The archive symbol scan confirmed the removed external
entries are absent. Each deletion includes the declarations and helpers
whose last caller was in the group.

| Candidate | Evidence and live entry point |
|---|---|
| `collect_inline_styles_from_dom` | The only caller was its own recursive step. The initial load uses `collect_stylesheets_in_document_order` and the shared `parse_inline_style_chunks`. Live changes use `radiant_sync_inline_stylesheet`. The dedup exclusion now ends at `extract_and_collect_css`. [Initial collector](../../radiant/radiant/cmd_layout.cpp#L1439) · [Stylesheet sync](../../radiant/radiant/stylesheet_sync.cpp#L183) · [Exclusion marker](../../test/dedup/exclude.json#L718) |
| View-based selection extraction | `extract_text_from_view` and `extract_html_from_view` rooted two unused visitors sharing `append_view_text_rects`. The `extract_selected_text`, `extract_selected_html`, and `clipboard_copy_html` wrappers also had zero callers. The range and text-control extractors and `clipboard_copy_rich` serve the current path. [StateStore extraction](../../radiant/radiant/state_store.cpp#L8805) · [Declarations](../../radiant/radiant/event.hpp#L3956) |
| Unused paint wrappers | `rc_box_blur_region`, `rc_box_blur_inset`, `rc_shadow_clip_save`, and `rc_shadow_clip_restore` had zero callers. `render_composite_source_over_premul` and `render_composite_opacity` wrapped modes that replay already called directly. [Effect recording](../../radiant/radiant/display_list_record_effects.cpp) · [Live replay](../../radiant/radiant/display_list_replay_backdrop.cpp#L100) |
| Unused layout queries | `block_context_find_y_for_width`, `form_input_uses_fixed_intrinsic_size`, and `ViewTable::first_direct_cell` / `next_direct_cell` had only definitions and declarations. Layout uses the float-boundary traversal, form descriptor capabilities, and row/cell iterators. [Float boundary](../../radiant/radiant/block_context.cpp#L584) · [Form model](../../radiant/radiant/form_control_model.cpp) · [Table traversal](../../radiant/radiant/view.hpp) |

Keep `main.cpp` for the standalone host, the Objective-C++ sources included
by the ten `_static.cpp` wrappers, and the platform fallback providers. Keep
the excluded `rdt_vector_cg.mm` under the recorded owner decision. Treat
exported host entries and public declarations as live until their consumers
and ABI are checked (**D9.1.3v2**, **D9.2.1v2**, **D9.5.6v2**).
[Core Graphics decision](<Radiant_Imp_Clean_Up2 (done).md#71-coregraphics-vector-backend--1332-loc>)

## Phase 2 — Share operations that already have the same contract

1. **Document-owned rendering registries.** `shadow_image_cache_for`,
   `paint_layer_registry_for_document`, `svg_layer_registry_for_document`,
   and `canvas_registry_for_document` each select the document render memory
   context, create a labeled pool, zero-allocate the registry, and call
   `dom_document_add_resource`. Their failure path destroys the pool.
   Put that sequence in one Radiant render-memory helper using the existing
   Input registration API. Give back the storage and pool only on successful
   registration. Publish each service pointer after its registry is ready.
   Keep cache keys, budgets, reclaimer hooks, and teardown order local to
   the clients, including the Canvas lookup-only option. Start with the
   shadow and paint-layer registries, then migrate SVG and Canvas. The SVG
   filter registry uses a different fallback memory context and extra hooks,
   so it is a later caller only if the same contract can express both.
   Verify missing and existing lookup, repeat use, document replacement and
   retirement while a retained display list holds an image (**D5.5.1–D5.5.2**).
   [Shadow cache](../../radiant/radiant/render_background.cpp#L1152)
   [SVG registry](../../radiant/radiant/render_svg_inline.cpp#L8583)
   [Canvas registry](../../radiant/radiant/canvas_2d.cpp#L219)
   [Render registry helper](../../radiant/radiant/render.hpp#L4403)
2. **Line alignment translation.** Two branches of `line_align` run the
   same continuation or nested-inline shift. Extract the shift next to
   `align_inline_line_from_fragment`. Keep the offset calculation, the
   `line.static_inline_alignment_offset_x` update and last-line justification policy with
   their respective callers. Preserve the fragment root selected by the
   justification branch. Cover a nested inline, a wrapped continuation,
   and a last RTL justified line with positive free space. Compare fragment
   positions and caret locations (**D5.5.3**).
   [Translation helper](../../radiant/radiant/layout.cpp#L3923)
3. **Native Backspace target ranges.** Direct text, mixed parent/child and
   cross-row table joins share range construction after the caller selects
   the text nodes and permits whitespace trimming. The helper converts the
   trimmed byte position to a UTF-16 boundary, and uses the complete UTF-16
   length in the preserved case. The original behavior exposed byte offsets
   in `beforeinput` for multibyte text. The new fixture checks both the
   corrected range and preserved whitespace. The Lambda behavior package
   still owns the default actions (**D10.2.1**).
   [Range helper](../../radiant/radiant/editing_target_range.cpp#L373)
   [Regression replay](../../radiant/test/fixtures/backspace_target_ranges.json)

## Phase 3 — Give coherent stages their own implementation

| Order | Extraction and boundary | Acceptance |
|---|---|---|
| 1 | **CSS scroll computation.** `css_scroll.cpp` owns overflow and overscroll keyword resolution, scroll behavior, resize, clip margin, snap and spacing. `layout_compute_scroll_keyword_axes` serves the existing CSSOM readers. The application group runs at its original position in `resolve_css_styles`. Generic cascade ranking, logical-side mapping and CSS value ownership stay in their CSS/layout owners. This continues RAD02-1 (**D5.5.3**, **D9.1.3v2**). [Scroll implementation](../../radiant/radiant/css_scroll.cpp#L44) · [Call order](../../radiant/radiant/resolve_css_style.cpp#L5720) · [RAD02-1](../Radiant_Issue_Ledger.md#rad02-1) | Match computed and used overflow for mixed axes, scroll snap after reflow, and overflow clip margin in computed style, paint and hit testing. Exercise a logical axis and a cascade override. |
| 2 | **Table collapsed borders.** `layout_table_border.cpp` owns border grid geometry, conflict resolution and used-border publication. `layout_table.hpp` remains the shared interface for intrinsic measurement and normal layout. Publication keeps the existing scratch and `TableMetadata` lifetimes and runs before column sizing in `table_auto_layout` (**D5.5.1**, **D5.5.3**). [Border grid](../../radiant/radiant/layout_table_border.cpp#L81) · [Publication](../../radiant/radiant/layout_table_border.cpp#L241) · [Table layout](../../radiant/radiant/layout_table.cpp#L6675) · [RAD10-1](../Radiant_Issue_Ledger.md#rad10-1) | Match conflict winners and used widths for collapsed borders and spanning cells in both orientations. Run table geometry, overflow-clip paint and paged row-span and caption cases. |
| 3 | **SVG viewport geometry.** The existing SVG geometry unit now owns `svg_parse_viewbox`, `svg_viewbox_transform` and the associated alignment math. The paint and hit callers retain their attribute lookup, transform order and instance ownership (**D5.5.3**, **D10.1.5–D10.1.7**). [Viewport helpers](../../radiant/radiant/svg_geometry_context.cpp#L28) · [Instance paint](../../radiant/radiant/render_svg_inline.cpp#L6715) · [Instance hit](../../radiant/radiant/svg_hit_geometry.cpp#L321) | Preserve inline and file SVG pixels, native hit results and SVG/PDF export at 1× and 2×. Include nested SVG with a nonzero viewBox origin. |

Use the existing subsystem headers for these boundaries. Keep private helpers
within their implementation files and keep the externally consumed signatures
stable. If a new file falls outside the current source globs, update
`radiant/build_targets.json` and verify it appears in both the owner archive
and the host build. For renamed or moved sources, check rebuilt archives for
orphaned object members (**D9.1.5**).
[Build gotchas](../../doc/dev/Developer_Guide.md#73-build-gotchas)

### Follow-on candidates

- **StateStore diagnostics.** Move the state dump writer and serializer as a
  group. The CLI opens the dump and the writer serializes live state, so
  preserve the snapshot format, cascade IDs and open/emit/close order. Use
  the existing state-batch extraction as the model for an owner-local split
  (**D9.1.1v4**, **D5.5.1**).
  [Dump implementation](../../radiant/radiant/state_store.cpp#L276)
  [CLI use](../../radiant/radiant/cmd_layout.cpp#L6051)
- **Scene3D source readers.** Move the bounded authored-value readers
  behind `scene3d_source.hpp` before splitting projection publication or draw
  submission. Follow shared dependencies such as scalar decoding and leave
  resource generation and transaction order with the coordinator. Qualify
  a typed scene and a DOM-mounted scene with retained edits and context
  recovery (**D5.5.1–D5.5.2**, **D9.5.6v2**).
  [Source interface](../../radiant/radiant/scene3d/scene3d_source.hpp#L251)
  [Current definitions](../../radiant/radiant/scene3d/scene3d.cpp#L1262)
- **Multicol and paged layout.** Start with a single formatting stage once
  the active fragmentation work stabilizes. The two paths share some
  layout primitives and have distinct continuation and publication rules.
  Use the existing fragmentation qualification to check nested columns,
  spanners, varying page widths and retained recomposition (**D5.5.1**,
  **D5.5.3**). [Fragmentation plan](Radiant_Impl_P7_Fragmentation.md)
- **macOS webview local assets.** The child-window and offscreen-layer
  scheme handlers repeat local resource opening, MIME lookup and response
  delivery. Share one native handler after exercising successful and missing
  assets in both modes. Keep each caller's base directory and lifecycle
  policy and preserve the existing resource access checks (**D9.1.2v2**).
  [Child handler](../../radiant/radiant/webview_child_mac.mm#L59)
  [Layer handler](../../radiant/radiant/webview_layer_mac.mm#L88)

## Implementation verification and exit criteria

- **Retirement.** Re-expand the four manifests. The backup deletion must
  leave all four lists identical. For compiled deletions, rebuild the native
  archive and the affected consumers, check removed symbols against the
  audit list, and run the affected CSS, clipboard/state, table or paint tests.
- **Reuse and extraction.** Use owner-local `test_layout_dynamic_gtest`,
  `test_state_store_gtest`, `test_retained_display_list_gtest` and relevant
  SVG or paged tests. Run existing host replays such as `scroll_snap_relayout`,
  `css_overflow_clip_margin_computed`, `collapsed_table_overflow_clip`, and
  `svg_use_tspan_render`. Use `make test-editable-ua-focused` for target
  ranges and `make test-svg-paint` plus `make test-svg-export` for changes to
  common SVG geometry. Include `make -C radiant test-scene3d-picture LAMBDA_ROOT=..`
  if the shared viewport math moves. Add a focused regression case only
  where current fixtures miss a changed branch or ownership transition.
- **Milestone gates.** Run `make -C radiant test-native`, the macOS
  `make -C radiant test-native-closure` when archive membership or provider
  boundaries change, and `make test-radiant-baseline` for the Lambda host.
  Run `make -C radiant test-layout-baseline LAMBDA_ROOT=..` to qualify the
  standalone host once the default link passes on the selected revisions.
  Run `make -C radiant lint ARGS='--rule ^no-int-cast-radiant$'` for layout
  edits. Qualify changed platform code on its native platform. Use ASan for
  pool-registration or retirement changes and release builds for any
  performance measurements.
- **Completion.** Record files and symbols retired, the callers migrated to
  each shared operation, and the boundary of each extraction. Count removed
  production code and retired backup lines separately. Record before/after
  test results and keep any failing cases visible. Review geometry, pixels,
  clipboard content and event order against the same supported inputs and
  reference tolerances.
  [Radiant test targets](../../radiant/README.md)
  [Lambda test map](../../test/README.md)

### Verification results

The debug and debug ASan Lambda hosts built against the updated archive.
The macOS arm64 archive link closure and Input facade check passed
(**D9.1.3v2**, **D9.5.6v2**). Manifest membership was checked for all four
profiles. Runtime qualification used macOS arm64. Receipts are under
`temp/radiant-codebase-cleanup/` unless a separate path is given.

| Check | Result | Evidence |
|---|---|---|
| Native source membership and symbols | All four manifests went from 292 to 294 units, with the same two additions. The macOS arm64 archive object list matches its manifest. The removed external symbols are absent from the archive. Source changes account for a net 383 fewer C++ and header lines, separately from the 3,177 backup lines. | `sources-*.txt`, `archive-final.txt`, `final-native-focused-build.log` |
| Native layout and paint | Dynamic layout remained at 153/154 with the same forced-break case. Display lists passed 107/107, retained lists 66/66, SVG hit and length 3/3, and paged fragmentation 126/126. The Radiant integer-cast lint passed. | `baseline-test_*.log`, `final-test_*.log`, `radiant-lint.log` · [RI-361](../Radiant_Issue_Ledger.md#ri-361) |
| Focused geometry and replay | Nested and wrapped inline alignment, RTL justification, logical overflow, both collapsed-table orientations, and nested SVG with a nonzero viewBox produced byte-identical view trees and PNGs. A vertical-writing logical overflow cascade override passed on both hosts. The five original hosted scroll, clip, table, SVG and clipboard replays passed all 68 assertions on both hosts. | `geometry-*.json`, `geometry-*.png`, `logical-overflow-*.log`, `baseline-host-ui.log`, `final-host-results/test_ui_automation_gtest.log` |
| ASan | Six hosted Canvas, SVG, table, scroll, retained document and shadow replays passed 95 assertions. Both Backspace assertions passed. The runs enabled stack-use-after-return detection and disabled leak checking. | `asan-build.log`, `asan-ui.log`, `asan-backspace.log` |
| SVG paint and export | All 12 paint scenarios passed with layers off and eager at 1× and 2×. The portable export matrix passed 178/180. The two `css_containment_boxes` PDF failures reproduced with byte-identical raster output from the starting host. | `svg-paint/report.json`, `svg-export.log`, `baseline-containment-*.pdf-raster.png`, `temp/svg-p13/export-matrix/report.json` · [Earlier PDF finding](Radiant_Impl_Rendering_Optimization.md) |
| Editing | The added Backspace replay failed on the starting host and passed both assertions after the fix. The three WPT editing cases and all three pinned manifest checks passed. The focused UI selection passed 31/32 tests, with the same horizontal-rule assertion failing on both hosts. | `backspace-fixture-*.log`, `editing-wpt.log`, `editing-ui.log`, `editor-objects-*.log` · [Editing package record](Radiant_Impl_Editable2.md#horizontal-rule-insertion-regression) |
| Duplicate checker | All 12 Python tests passed. The combined scan completed. The Lambda ratchet passed at 190 families and 9,574 union lines. With Lizard 1.26.2, the Radiant comparison remained at 56 substantive families and 925 union lines. Raw Lizard blocks went from 255 to 257. | `dedup-before.log`, `dedup-final.log`, `lambda-dedup.log`, `all-dedup.log` |

The hosted `make test-radiant-baseline` reported **8,260 passed, 297 partial,
20 skipped and 9 failed**. All configured layout suites completed with zero
failures (5,630 full passes, 294 partial and 12 skipped), and document tests
passed 201/201. Five native Scene3D audio tests target earlier quotas. The
audio UI case and three Scene3D view cases reproduced with the starting host.
The supplemental picture gate also reproduces its obsolete four-picture
limit expectation on the starting host. See `final-host-baseline.log`,
`final-host-results/`, and `baseline-scene3d-*.log`.
[RI-362](../Radiant_Issue_Ledger.md#ri-362) · [RI-363](../Radiant_Issue_Ledger.md#ri-363) · [RI-364](../Radiant_Issue_Ledger.md#ri-364)

The native aggregate remains blocked by test-stub duplicate symbols and a
stale reconcile callback signature. The standalone layout gate reaches the
known connectivity link failure. See `final-native.log` and
`final-standalone-layout.log`.
[RI-300](../Radiant_Issue_Ledger.md#ri-300) · [RI-338](../Radiant_Issue_Ledger.md#ri-338) · [RI-360](../Radiant_Issue_Ledger.md#ri-360)

The Lambda editing aggregate has two test tooling blockers. The ownership
audit reads a pre-split Radiant path, and the Chromium fixture runner fails
to link its shell helpers. The independent WPT and focused UI runs above
completed. [Lambda editing gate issue](../Lambda_Issue_Ledger.md#editing-gate-split-roots)

### Hosted baseline follow-up on 2026-12-24

The Scene3D fixture repairs align the audio quota tests with the live
capacity contract, scope temporary clip-snapshot values at their native
test activation, and wait for the relevant audio or scene operations
(**D5.5.2**, **D6.3.3**, **D9.5.6v2**).
`make test-radiant-baseline` passed on macOS arm64 with **8,269 full passes,
297 partial results, 20 skips and zero failures**. All 682 Scene3D unit
cases passed. The run is in `temp/scene3d-baseline-failures/host-baseline.log`.
[Audio fixes](<../Radiant_Issue_Ledger (fixed).md#ri-362>) · [View fixes](<../Radiant_Issue_Ledger (fixed).md#ri-363>)
