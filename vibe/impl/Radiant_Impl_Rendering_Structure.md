# Radiant rendering structure and layout reuse

A failed replay now keeps damage pending and cannot publish a reusable frame.
Filtered tiles and PNG strips read neighboring pixels and copy only their output.
Raster, SVG and PDF share border geometry. Painting and hit testing share
stacking rules. The layout engine preserves its sizing and child-inclusion rules.

## Completion record

Implemented all eight stages on 2026-12-24 in the Radiant working tree based
on `6dea3c7`, with Lambda `aac7c525e` and Input `626d0bc` on macOS arm64.
Native work and tests stay in Radiant under **D9.1.1v4** and **D9.1.3v2**.
No formal ruling, reference image, layout tolerance or test selection changed.

| Stage | Implementation and verification |
|---|---|
| 1 | [Frame replay](../../radiant/radiant/render_output.cpp) distinguishes failure, an empty list, completion and an unused path. [Workers](../../radiant/radiant/tile_pool.cpp) count successful starts, reject unavailable dispatch and propagate failed jobs. Clip copies that fail consume only their own pops. A failed file frame leaves prior output intact. |
| 2 | `RenderReplaySamples` walks effects in reverse. [Tile and strip jobs](../../radiant/radiant/tile_pool.cpp) replay the expanded input in scratch storage. Dirty frames reconstruct the source of filters so they cannot filter old destination pixels again. A single-threaded region uses the same job locally. |
| 3 | [SVG](../../radiant/radiant/render_svg.cpp) uses shared [side paths](../../radiant/radiant/render_paint_boundary.cpp) and outline emission. The 918-pixel dashed border difference is gone. Border images, collapsed cells and background selection retain their own paths. |
| 4 | [SVG capture](../../radiant/radiant/render_svg_inline.cpp) commits pending work only after complete, successful recordings, rechecks detached nodes on mutation and recycles entries. [HTML and SVG](../../radiant/radiant/render_paint_layer.cpp) share rasterization and byte accounting. |
| 5 | [Stacking](../../radiant/radiant/stacking_order.cpp) checks order before allocating, preserves equal-z order with explicit ranks and builds one ancestor path per lifted layer. [Picking](../../radiant/radiant/event_hit_test.cpp) consumes the path before entering HTML through an SVG `foreignObject`. Both affected UI cases pass all 38 assertions. |
| 6 | [Shared content bounds](../../radiant/radiant/layout_content_bounds.cpp) compute both axes in one visit with an optional lazy frame cache. [Raster visits](../../radiant/radiant/render_raster_walk.cpp) share bounds and admission within the adjusted parent coordinates. Inline boundary projection preserves original styles. The overflow profiler measures the actual pop. |
| 7 | [One replay loop](../../radiant/radiant/display_list_replay.cpp) handles barriers, state and cursor traversal. `RasterFrameJob` separates setup, document recording, overlays and validation, capture, replay and publication. [Sessions](../../radiant/radiant/render_export.cpp), [snapshots](../../radiant/radiant/render_snapshot.cpp) and [compositor scheduling](../../radiant/radiant/render_compositor.cpp) have separate owners. `render_output.cpp` went from 2,854 to 1,237 lines. |
| 8 | [PNG](../../radiant/radiant/render_img.cpp) scopes and restores the root clip. Continuous export sessions reuse padded bounds while the root, layout, content, style, viewport and auto axes agree. Live exports retain their viewport seed. [Foreground and shadow text](../../radiant/radiant/render_text.cpp) share one horizontal pen traversal. Each pass consumes borrowed glyphs before further loads under **D5.5.1**. |

**Retirement complete.** Removed the empty translation unit, obsolete trace
and debug code, redundant block result conversion, duplicate include and SVG
stamp comparison, bespoke SVG polygon and outline paths, per-axis paint cache,
insertion sort and parallel replay loop. The four uncalled APIs in the
[retirement review](#retirement-list), `SvgTextMetrics`, `PaintDrawPicture`
and the unused PaintIR operation are gone. Both native archives contain
the new modules and omit `display_list.cpp.o`. `DL_DRAW_PICTURE` and its
live producers remain. Downstream native clients must rebuild because
header layouts and internal paint operation numbers changed. The consumer
audit covers the three checkouts. Counting the four new production files,
Radiant has 436 fewer production source lines. The native suites gain 14 tests.

## Verification results

- [Frame tests](../../radiant/test/test_render_frame_gtest.cpp) pass 12/12
  with one and two workers configured. Together with [dynamic layout](../../radiant/test/test_layout_dynamic_gtest.cpp),
  custom layout, display-list, retained-list and paint tests, 407 focused
  cases pass. Two disabled paint benchmarks remain disabled.
- Both hosts build. The native closure test, static layout smoke test and
  `make lint ARGS='--rule ^no-int-cast-radiant$'` pass. The first and last host baseline runs
  passed all 15 suites with **8,267 passes, 297 partial results, 20 skips
  and zero failures**. This includes 682 Scene3D and 337 UI cases. The
  macOS window and decoder tests need access to system services outside
  the sandbox. The standalone aggregate reproduced the seven failures
  and DOM traversal crash in [RI-368](../Radiant_Issue_Ledger.md#ri-368).
- A second baseline after moving the profiling boundary had one failed
  case. `TetrisClosesAfterSustainedReactiveRedraws` exited 139 during a
  [Lambda map spread](../Lambda_Issue_Ledger.md#tetris-map-spread-20261224).
  The same executable passed ten isolated repeats and the next full
  baseline. The origin of the invalid i64 payload is unconfirmed.
- The edge, text and timing results below use release builds with full LTO.
  The native tests exercise grid and pool allocation failure, rejected work
  and retry. An isolated pool build forced `pthread_create` to return
  `EAGAIN` after zero through four starts. The empty pool rejected
  dispatch. Every other pool completed eight jobs and joined only its
  workers. Live GPU presentation was not independently fault-injected.
- At 1× and 2× the original 26 tiled comparisons, ten more effect and
  corner comparisons, eight strip comparisons and six automatic-thread
  controls matched serial pixels exactly. The original 26 serial PNG
  hashes and command counts were unchanged. Expanded input costs memory.
  On the 2× four-thread blur near a boundary, tracked peak process
  allocation went from 7,749,826 to 10,333,366 bytes. The 2× rounded
  clip control went from 7,221,666 to 7,221,718. These counters exclude
  untracked backend allocations.
- Seven direct PNG to SVG round trips matched exactly, including mixed
  and uniform dashed, dotted, double, ridge, asymmetric and rounded borders.
  The collapsed table retained its original difference of 110 pixels, with
  maximum channel delta 8 ([RI-376](../Radiant_Issue_Ledger.md#ri-376)).
  The [gradient border image](../../test/render/page/enhance5_spec_border_image_gradient_01.html)
  retained its original 39 pixels differing by one channel level after SVG
  round trip. Comparing the two builds directly gave identical PNGs and
  identical round trips for both cases. Poppler at 96 dpi gave pixel-identical
  PDFs across builds for mixed borders, the table, the gradient and simple text.
- Ten text images matched the original release, covering whitespace,
  justification, bidi, ruby, emoji, emphasis, decorations, shadows and
  vertical text. Eighteen separate shadow probes returned the same status
  on both builds. Certain emoji and bidi combinations still fail to export
  ([RI-375](../Radiant_Issue_Ledger.md#ri-375)).

<a id="ri-378"></a>

### Gradient border image follow-up, 2026-12-29

[RI-378](<../Radiant_Issue_Ledger (fixed).md#ri-378>) concerned page
paint under **D10.1.6**. On Radiant `c3a23e1`, the 512×384 fixture at
1× differed by one channel level at 39 pixels on replay. Preserving
float precision for gradient vectors removed four differences. The
same serializer handles path coordinates, gradient focal points and
dash lengths.

The remaining 35 pixels were on the rounded green rectangle. Replaying
the same shape without its fully enclosing clips reproduced the direct
pixels. An intermediate transparent surface rounded edge coverage before
compositing it onto the backdrop. A single rectangular clip with
integral device edges now stays on the vector clip stack. Fractional
edges, masks, filters, isolation and group opacity retain the coverage
path.

`SvgGradientCoordinatesRoundTripAtFloatPrecision` checks the coordinates.
`SvgRectangularClipsPreserveCoverageAgainstTheBackdrop` checks nested
clipping and verifies that paint outside the clip remains excluded.
The final direct PNG is byte-identical to the original direct PNG.
The standalone and Lambda hosts each give **zero differing pixels**
after SVG replay. All 180 PNG, SVG and PDF checks in
`test/svg/test_svg_export.cjs` passed across 28 fixtures at 1× and 2×.
See `temp/ri-four/{before,grad,chip,final,host-final}/` and
`temp/ri-four/exports.log`.

### Paired release measurements

Times are median milliseconds for the same 512×384 inputs, one render
thread at 1×. Discard one warmup and alternate execution order for nine
measured pairs. Each pair matched PNG hashes and display command counts.
`record_lower` includes recording and lowering. The full rendering scope
includes replay and encoding and excludes parsing and layout.

| Case | Commands | Record before | Record after | Full scope before | Full scope after |
|---|---:|---:|---:|---:|---:|
| 500 ascending | 1,508 | 0.572 | 0.577 | 4.838 | 4.824 |
| 500 descending | 1,508 | 0.694 | 0.604 | 5.043 | 4.865 |
| 4,000 ascending | 12,008 | 3.978 | 4.107 | 13.155 | 13.349 |
| 4,000 descending | 12,008 | 21.517 | 4.177 | 30.605 | 13.201 |
| 4,000 shuffled | 12,008 | 10.962 | 4.633 | 20.180 | 13.753 |
| 4,000 equal | 12,008 | 3.935 | 4.024 | 13.116 | 12.960 |
| Text | 93 | 0.495 | 0.481 | 5.146 | 5.116 |
| Text with two shadows | 193 | 1.287 | 1.412 | 9.308 | 9.422 |

Reverse and shuffled recording were 5.15× and 2.37× faster at 4,000 boxes.
Tracked peak process allocation for reverse order went from 31,770,554
to 31,770,610 bytes. In a second series of 31 pairs, ascending and equal
keys still had a small recording cost, from 3.815 to 3.990 ms and from
3.906 to 3.985 ms respectively. Their full scopes rose by 0.162 and 0.058 ms.
These disjoint boxes isolate ordering. Overlapping paint and hit order
have separate [native coverage](../../radiant/test/test_layout_dynamic_gtest.cpp).

The second series gave 0.471 to 0.480 ms for plain text and 1.349 to
1.300 ms for shadows. The difference changed sign between runs. This
supports sharing placement logic without claiming faster text rendering.
The new counters report 83 scalar glyph loads and two cluster callbacks
on the plain page, 249 and six with two shadows. Separate passes preserve
glyph lifetime. The counters exclude independent combining mark loads.

Local implementation evidence is under `temp/radiant-render-impl/` in
`standverified.log`, `finallint.log`, `nativeverified.log`, `finalbase.log`,
`verifiedrelease.log`, `exportcheck.log`, `startcheck.log`, `paired.json`,
`repeat.json`, `postbase.log`, `redraw.log` and `recheckbase.log`.
The original review and reproduction steps follow for comparison.

## Where to share code

| Boundary | Keep one owner for | Keep specific to each consumer |
|---|---|---|
| Layout to paint | Local content extents, rendered child projection and box geometry | Flow sizing exclusions, actual ink, CSS transforms, raster scale and effects |
| Paint and hit testing | Stacking phases, tree rank, layer membership and ancestor path | Forward paint, reverse pick, clip application and early termination |
| Raster and vector output | Block phases, paths, border sides and glyph placement rules | Pixel operations, vector serialization, supported effects and fallbacks |
| Display list to surface | Validation, cursor, ordering barriers and effect sample requirements | Surface origin, damage, segment, backing storage and worker scheduling |
| Document to retained frame | Resource lifetime, capture eligibility and successful completion | HTML and SVG invalidation keys, vector budget and overlay recording |

[Rendering design](../radiant/Radiant_Design_Rendering.md),
[layout projection](Radiant_Impl_Layout_Structure.md),
[rendering optimization](Radiant_Impl_Rendering_Optimization.md) and
[header consolidation, DD4](<Radiant_Imp_Code_Dedup (done).md>) already supply
much of this structure. Use `layout.hpp` and `render.hpp` for genuinely shared
declarations. Keep implementation details local. A second scene tree or a
persistent copy of the paint hierarchy would require another invalidation
protocol.

**D9.1.1v4** says “Radiant owns native event collection, layout, rendering
and the state store.” **D9.1.2v2** assigns rendering artifacts to Radiant
and neutral source caches to Input. **D9.1.3v2** keeps the native archive
independent of Lambda. Put implementation and regression tests in
`radiant/radiant/` and `radiant/test/` respectively. Keep script writers
behind the host interface (**D9.3.4**). Preserve PDF file construction and
output semantics (**S2.6.6v3**, **D3.5.1**). SVG DOM serialization,
rendered page export and the selected animation frame have distinct
contracts under **D10.1.5–D10.1.7**.

[RSC1, RSC6–RSC7 and RSC11](../radiant/Radiant_Scale.md) keep CSS geometry
logical, apply raster density at lowering and require scale-aware physical
caches. In layout, keep positions and dimensions in `float`.

**D5.5.1** says “Each scratch stack owns its own arena.” Keep temporary
arrays inside the visit or worker scope (**D5.1.4**). Retained results
must own their resources and validate identity and generations. Copy or
root retained GC values under **D5.5.2**. Preserve reuse of valid
presentation structure under **D5.5.3**. Follow [RC1](../radiant/Radiant_Design_Concurrency.md)
for page-thread layout and recording. Workers consume stable recording data.
[Formal design](../../doc/Lambda_Formal_Design.md) ·
[Formal semantics](../../doc/Lambda_Formal_Semantics.md)

## Implementation sequence

This is the original design and the evidence that motivated each stage.
The [completion record](#completion-record) above describes the current
implementation. Links below identify the owning modules.

### 1. Report replay failure before publishing a frame

[RI-369](<../Radiant_Issue_Ledger (fixed).md#ri-369>) ·
[Replay result](../../radiant/radiant/render_output.cpp) ·
[Tile setup](../../radiant/radiant/render_output.cpp) ·
[Caller](../../radiant/radiant/render_output.cpp) ·
[Worker startup](../../radiant/radiant/tile_pool.cpp)

A zero-initialized result with a thread count of one describes both serial
success and an early exit after a failed grid or job allocation. Dispatch
failure also returns without a checked status. The caller can clear pending
video, save the surface, clear dirty flags and admit a retained frame.
In the screen probe a red sample turned white while status stayed zero.

- Give replay an explicit outcome. Distinguish completed work, a valid empty
  frame, an inapplicable fast path and a failure. Require a completed result
  from the selected region, compositor or full replay before publishing.
  Propagate failure to the target and `render_failed`. Leave damage retryable.
- Keep resources captured before replay scoped until success. Unwind overlays,
  scratch, grid and transient compositor state on all exits. A serial retry
  requires a complete validated list, a reset destination and sufficient
  resources. Otherwise report the error. A partly painted surface cannot be
  the input to a second full composite.
- Check pool storage, initialization and worker creation. Count and join only
  workers actually started. Avoid waiting with no available worker. This is
  a code-path risk. The probe exercised a grid allocation failure.
- Test the screen and file targets with isolated grid, job and dispatch
  failures, partial worker startup, zero workers, and successful repaint
  after fault removal. Assert pixels, return value, dirty state, no failed
  save or cache publication, balanced clips and bounded completion.

### 2. Give filters access to neighboring pixels

[RI-370](<../Radiant_Issue_Ledger (fixed).md#ri-370>) ·
[Tile culling](../../radiant/radiant/display_list_replay.cpp) ·
[Filter replay](../../radiant/radiant/display_list_replay_effects.cpp) ·
[Blur](../../radiant/radiant/render_filter.cpp) ·
[PNG strips](../../radiant/radiant/render_output.cpp)

The tile currently defines both the pixels to emit and the source pixels
available to the filter. Culling removes nearby sources and the filter
can sample only its local surface. Expanding a draw item's visible bounds
alone cannot reconstruct the missing source. The same defect appears with
one thread in the streaming PNG path.

1. Represent the output rectangle and the required input rectangle separately.
   Derive the latter from recorded effects in physical pixels. Reuse
   [blur support](../../radiant/radiant/render_geometry.cpp) and
   [effect capture bounds](../../radiant/radiant/display_list_storage.cpp).
   Propagate support backwards through chained effects, offsets and backdrop
   reads. A maximum visual outset for a single box is insufficient.
2. Cull and translate against the expanded input. Respect the real page
   and effect clips, replay contributors in order and copy only the output
   rectangle. Use the same calculation for tiles, strip rows and region
   replay. Verify damage expansion and nested segment boundaries separately.
   Preserve zero extra storage for local operations. Check byte arithmetic
   and bound concurrent scratch use, especially for very tall streamed PNGs.
3. Compare decoded pixels to complete serial replay at 1× and 2×, moving the
   source across each edge and a corner. Test repeated filters, clipped
   descendants, transparent backgrounds, opacity, shadows and a dirty update.
   Verify the requested path ran. Keep normal threading, glyph admission and
   existing image tolerances intact.

### 3. Use shared border paths in SVG page export

[RI-371](<../Radiant_Issue_Ledger (fixed).md#ri-371>) ·
[SVG fallback](../../radiant/radiant/render_svg.cpp) ·
[Side geometry](../../radiant/radiant/render_border_geometry.cpp) ·
[Paint path ownership](../../radiant/radiant/render_paint_boundary.cpp)

Changing only the bottom border color makes the simple path ineligible.
The SVG fallback emits solid polygons for dashed and dotted sides. It also
computes relief colors separately. Reuse `render_border_emit_side` and
`render_paint_boundary_path` with the normalized border and rounded clip.
Factor the shared side loop out of
[the full emitter](../../radiant/radiant/render_border.cpp), which
currently selects PDF backgrounds. Keep the actual export target, SVG effect
fallback, outer shadows, background, inset shadows, collapsed table edges,
border images and deferred outlines in their existing order.

Check direct PNG against rendered SVG output for mixed and uniform colors,
asymmetric widths, dashed, dotted, double, relief and rounded borders.
Cover table collapse and border images. Check PDF through its host separately.
After parity, retire `svg_emit_border_side`, `svg_border_poly`, `svg_darken`
and `svg_lighten` together with the obsolete polygon fallback.

### 4. Limit pending SVG capture to current work

[RI-372](<../Radiant_Issue_Ledger (fixed).md#ri-372>) ·
[SVG registry](../../radiant/radiant/render_svg_inline.cpp) ·
[Capture](../../radiant/radiant/render_svg_inline.cpp) ·
[Frame admission](../../radiant/radiant/render_output.cpp)

The first paint arms a possible later capture. Removal before the next
paint leaves a sized entry with no surface. The registry scans every such
entry, so one detached SVG can suppress reuse of an otherwise unchanged
whole document. The resulting pixels were correct. The capture already
checks the expected node ID and a generation stamp.

- Track still-pending candidates observed in the current complete recording.
  Commit that observation only on success. A partial visit, nested capture
  or aborted frame cannot establish that an unseen node disappeared.
  Account for retained fragments and transitions between vector and raster.
- Recycle stale entries at a safe boundary. Use generation-checked node
  references and account for released surfaces. Adapt the
  [HTML registry's recycling](../../radiant/radiant/render_paint_layer.cpp)
  and existing `render_document_registry_create`. Move the already shared
  `render_layer_rasterize` out of the inline SVG implementation and share
  surface accounting. Keep separate invalidation policy, 48 MiB layer,
  256 MiB per-registry and 16 MiB SVG vector limits. Follow **D5.2.2** and
  **D5.2.5** for resource attribution and pool cleanup. Pin shared storage
  until its final reader releases it (**D5.2.3**).
- Test first-paint removal, hide, scroll out, reinsertion, ID reuse, a
  still-live pending sibling, loading images, style changes and animation.
  Compare pixels and `full_frame_reuses` with an unchanged control. Exercise
  repeated churn and verify bounded live bytes before adding a lookup index.

### 5. Share stacking order and remove repeated tree walks

[RI-374](<../Radiant_Issue_Ledger (fixed).md#ri-374>) ·
[Sort](../../radiant/radiant/stacking_order.cpp) ·
[Paint](../../radiant/radiant/render_walk.cpp) ·
[Hit testing](../../radiant/radiant/event_hit_test.cpp)

`radiant_stack_sort_in_paint_order` shifts every earlier element for each
successive lower z-index. With 4,000 reversed entries the loop moves
7,998,000 pointers. Ties can also walk parents and siblings during each
comparison. These are separate costs. The release probe measured distinct
positive z-index values only.

| Boxes | Display commands | Ascending, ms | Descending, ms |
|---:|---:|---:|---:|
| 500 | 1,508 | 0.526 | 0.648 |
| 1,000 | 3,008 | 0.956 | 1.790 |
| 2,000 | 6,008 | 1.842 | 5.853 |
| 4,000 | 12,008 | 3.716 | 20.929 |

These are median `record_lower` times on the same release executable. Reversing order cost 5.63× at
4,000 boxes. The measurement includes recording and lowering. It establishes
neither the isolated sort time nor the speedup of a proposed replacement.

1. Use the [layout order helper's strategy](../../radiant/radiant/layout_containing_block.cpp).
   Keep an allocation-free ordered check and sort out-of-order entries by
   precomputed z-index and stable tree rank. Use encounter order only when
   collection follows rendered tree order. For lists merging in-flow and
   containing-block chains, derive rank from the projected tree for ties.
   Preserve the custom generated-layer priority at equal z. Share the
   keyed ordering operation without importing CSS `order` or a layout context.
2. Centralize the phase reset predicate and the normal-flow, float and
   positioned eligibility rules. Let the two consumers iterate those rules
   in opposite directions. When visiting all children of a known owner,
   start reverse traversal with [`layout_paint_last_child`](../../radiant/radiant/layout_render_tree.cpp).
   Keep explicit range limits for a partial sibling list. Stop on first hit
   or backend abort. Avoid eagerly materializing every layer for a simple pick.
3. For nested layers, build the path to the owner once per target. Today
   [raster](../../radiant/radiant/render_block.cpp),
   [vector](../../radiant/radiant/render_walk.cpp) and
   [picking](../../radiant/radiant/event_hit_test.cpp) repeatedly climb
   it via `radiant_stack_path_child`. Apply the path with the consumer's
   own scroll, clipping, fixed offsets, text state and unwind operations.
   Combine the signed and zero layer collections only if profiling still
   shows repeated traversal. Keep storage local to the pass.
4. Compare paint order and topmost hits for overlapping ties, negative,
   zero and positive layers, nested contexts, custom paint, slotted content,
   floats, skipped content and top-layer boxes. Include
   [ZeroPositionedSiblingsSharePaintAndHitOrder](../../radiant/test/test_layout_dynamic_gtest.cpp).
   Repeat the release matrix with ordered, reverse, random and equal keys.
   Check small already-ordered pages and picking cost as well as large lists.

### 6. Compute geometry once at the right lifetime

**Local layout bounds.** The [content bounds walk](../../radiant/radiant/layout_content_bounds.cpp)
belongs with shared layout geometry. It serves flex, [scroll containers](../../radiant/radiant/layout_block.cpp),
the [root](../../radiant/radiant/layout.cpp), [raster overflow](../../radiant/radiant/render_block.cpp)
and [CSS 3D](../../radiant/radiant/render_css3d.cpp).
Both rendering callers request X and then Y with the same inclusion rule.
The cache keys by axis and [allocates every frame](../../radiant/radiant/render_output.cpp)
even if neither caller needs it.

- Move the neutral walk out of flex. Use a single traversal accumulating
  the requested axes into local float bounds. Keep the scalar layout entry
  for callers needing one axis. Give rendering one two-axis result per
  element and inclusion rule. Allocate the frame cache on first use and
  permit uncached evaluation for isolated captures and allocation failure.
  Remove the old per-axis cache once migrated.
- Preserve fixed-position exclusion, float and absolute inclusion policy,
  table boxes, hidden elements, text rectangles and nested overflow clips.
  The current walk uses raw children. [Paint projection](../../radiant/radiant/layout_render_tree.cpp)
  expands slots and treats top-layer boxes separately. Test both before
  changing which children are traversed. Keep text ink and CSS 3D visual
  expansion separate from untransformed content bounds.

**Per-visit paint bounds.** [Raster dispatch](../../radiant/radiant/render_raster_walk.cpp)
and [block admission](../../radiant/radiant/render_block.cpp) both
call `render_block_viewport_misses` on an ordinary visible block. The
viewport, dirty, retained-fragment and marker paths each reconstruct a
scaled border rectangle with visual overflow.

- Create one lazy geometry result after the positioned scroll adjustment.
  Share the border rectangle, outset, transformed flag and conservative
  candidate bounds during that visit. Compute expensive descendant overflow
  only on demand. Recompute when the parent coordinates or transform change.
  Keep final marker bounds derived from the recorded commands.
- Give the common path one viewport decision. Retain early checks for direct
  entry points, list items and replaced content. Preserve the SVG bypass for
  zero-height rows, Scene3D updates before reuse, root and positioned-child
  exceptions, hidden parents with visible children, transformed descendants
  and the separate dirty-region policy.
- Replace [temporary writes to live inline styles](../../radiant/radiant/render.cpp)
  with a local boundary projection using [`view_with_boundary`](../../radiant/radiant/view.hpp).
  Preserve original node identity for cache and damage tracking. Keep wrapped
  backgrounds and borders on text fragments.
- For [RI-373](<../Radiant_Issue_Ledger (fixed).md#ri-373>) measure the
  [real overflow close](../../radiant/radiant/render_block.cpp) before
  positioned children. [Popping](../../radiant/radiant/render_clip.cpp)
  clears the scope. Remove the unreachable second close at finish.
  Assert a balanced list, a nonzero count and correct positioned clipping.

Measure content nodes visited, bounds requests and cache allocations on
small pages, deep offscreen trees and transformed scrollers. Compare cold,
dirty and retained paint, including zero-height text rows. Require matching
layout and pixels. No frame-time gain is assumed here.

### 7. Share replay mechanics and shorten frame orchestration

[Serial replay](../../radiant/radiant/display_list_replay.cpp) and
[tile replay](../../radiant/radiant/tile_pool.cpp) independently
handle cursor advancement, segment decisions, vector batching and effect
dispatch. [`DISPLAY_OP_LIST`](../../radiant/radiant/render.hpp)
already describes 27 operations, 13 flagged to flush the vector batch.

- Extract a common replay loop over a validated recording or range. Supply
  destination, origin, sample area, dirty clip, first item and segment.
  Use the existing operation metadata for barriers. Promote
  [`dl_replay_clip_at_offset`](../../radiant/radiant/display_list_replay_state.cpp)
  for ordinary raster and untransformed glyph clips. Preserve page-space
  transformed glyph coordinates, vector offsets, off-tile state changes,
  backdrop nesting, shadow-clip cleanup and image read scopes.
- Leave dispatch, worker scratch, scheduling and composition in the pool.
  Preserve [vector backend serialization](../../radiant/radiant/tile_pool.cpp)
  and the independent pixel job path. Test whole, segmented, prefix, dirty,
  tile and strip replay, including every operation with a state transition
  or batch barrier. Retire the duplicate dispatch loop after path parity.
- Break [`render_output_render_raster_target`](../../radiant/radiant/render_output.cpp)
  into recording or reuse, overlays and validation, replay selection,
  and successful publication. Keep `RenderFrameScope` and
  `RenderOverlayRecordingScope` as owners. Restore overlays before retaining
  document commands. Move export setup, paged snapshots and compositor
  scheduling behind their existing entry points as each stage gains tests.

### 8. Remove repeated export and text work after measuring it

- [Export setup](../../radiant/radiant/render_export.cpp) and
  [automatic PNG sizing](../../radiant/radiant/render_img.cpp) both
  measure content and add 50 CSS pixels of padding. Keep the intentional
  [unclipped and clipped passes](../../radiant/radiant/render_svg.cpp).
  Reuse the measured result only for the same settled layout, initial
  viewport and open axes. Apply padding once. Scope and restore root clip
  changes. Preserve SVG open axes, paged geometry, live document export,
  output density and device scale. Test repeated export in different orders.
- [Foreground text](../../radiant/radiant/render_text.cpp) and
  [text shadows](../../radiant/radiant/render_text.cpp) already share
  `render_native_paint_cluster`. Extract the remaining common horizontal
  pen traversal for whitespace, gaps, justification and cluster advancement.
  Keep selection byte ranges, decorations, emphasis, bidi order, vertical
  text and shadow compositing explicit. Hoist the repeated orientation check.
  Count glyph lookups and compare shadow-free and multi-shadow pages before
  buffering any placements. Borrowed glyphs cannot outlive their font scope.

## Retirement list

The following retirement checklist records the original scope. All internal
cleanup items and the four unused public entries were removed after the
consumer audit. Live paths listed below remain in use.

- Remove the comment-only `display_list.cpp`
  from the source tree. The [manifest](../../radiant/build_targets.json)
  globs it. Verify a fresh archive drops the object (**D9.1.5**).
- Remove the empty color-trace branches and their only helpers in
  [inline](../../radiant/radiant/render.cpp) and
  [block](../../radiant/radiant/render_block.cpp) paint. Remove only
  the empty checks in [dispatch](../../radiant/radiant/render_raster_walk.cpp)
  and [text](../../radiant/radiant/render_text.cpp). Both retain real logs.
- The separate [debug box painter](../../radiant/radiant/render_block.cpp)
  has one caller guarded by a local `#define DEBUG_RENDER_BLOCK 0`. Retire
  both if the source-edit-only visualization is no longer needed. This is
  a maintenance choice with no expected release speedup.
- Return [`RenderPaintBlockResult`](../../radiant/radiant/render.hpp)
  directly. Delete the local `RenderBlockPaintResult` and the
  [field-by-field copy](../../radiant/radiant/render_block.cpp).
  Remove the duplicate `lib/mem_factory.h` include in `render.hpp` and the
  redundant [paint equality check](../../radiant/radiant/render_svg_inline.cpp)
  already covered by `svg_paint_stamp_equal`.

**Public API audit.** A name scan across 17,703
tracked source, test and tooling paths in all three projects examined 2,004
function names from 73 implementation files. These four had just a declaration
and definition. Text searches and the debug archive symbol check corroborated
the result. This heuristic cannot rule out out-of-tree clients or generated
references. The native closure test and both host builds passed after deletion.

| Removed entry | Removed implementation | Live equivalent |
|---|---|---|
| [`paint_list_has_op_flags`](../../radiant/radiant/paint_ir.cpp) | List-wide scan | `paint_op_has_flags` and operation metadata |
| [`render_background_layer_rects`](../../radiant/radiant/render_background.cpp) | Pass-through wrapper | `background_source_rects` and table/canvas handling |
| [`svg_measure_text_metrics`](../../radiant/radiant/render_svg_inline.cpp) | Old scalar entry and orphaned `SvgTextMetrics` | `svg_text_measure_batch`, `text_measure_batch` and geometry paths |
| [`paint_draw_picture`](../../radiant/radiant/paint_ir.cpp) | Sole producer of `PAINT_DRAW_PICTURE` and the associated cleanup, transform and lowering cases | [`rc_draw_picture`](../../radiant/radiant/render_painter.cpp), `paint_record_draw_picture` and the live `DL_DRAW_PICTURE` operation |

**Keep live paths.** The positive-z collector has a
[custom layout test consumer](../../radiant/test/test_layout_custom_gtest.cpp).
Older ledger descriptions need qualification. [RAD13-3](../Radiant_Issue_Ledger.md#rad13-3)
already has a [shared canvas source](../../radiant/radiant/render.cpp).
[RAD12-4](../Radiant_Issue_Ledger.md#rad12-4) now has
[registered glyph and SVG lowering paths](../../radiant/radiant/paint_ir.cpp).
[RAD13-6](../Radiant_Issue_Ledger.md#rad13-6) has
[live-context vector exports](../../radiant/radiant/event_sim.cpp)
and a [host PDF walk](../../lambda/module/radiant/radiant_pdf_walk.cpp#L1139).
These observations do not establish feature parity across targets.

## Reproduction and verification

The following results and commands describe the starting revision `6dea3c7`.
Use the same inputs on the current revision to check the changes.

**Release checks.** Built the split host with `-O3` and full LTO. Build
completed with three warnings. From the Lambda root, the following small
case reproduces the largest edge difference without the investigation scripts.

```sh
d=temp/radiant-render-check
mkdir -p "$d"
export TMPDIR="$PWD/$d"
make -j8 build-lambda-split SPLIT_PROFILE=release SPLIT_OUTPUT="$d/lambda.exe"
cat > "$d/edge.html" <<'HTML'
<!doctype html><meta charset="utf-8">
<style>html,body{margin:0;background:white}</style>
<div style="position:absolute;left:257px;top:64px;width:40px;height:80px;background:red;filter:blur(8px)"></div>
HTML
for scale in 1 2
do
    for threads in 1 4
    do
        RADIANT_RENDER_THREADS="$threads" RADIANT_RENDER_METRICS=1 "$d/lambda.exe" \
            render "$d/edge.html" -vw 512 -vh 384 -s "$scale" -o "$d/edge-$threads-$scale.png"
    done
done
```

- Compare decoded RGBA, matching dimensions, nonempty output, equal command
  counts and positive tiled work only on the tiled route. At (255,86) the
  1× serial sample was (255,144,144,255) and tiled was white. At 1× and 2×,
  respectively, 3,728 and 14,200 pixels differed, maximum channel deltas 111
  and 113. Automatic threading matched four threads on six selected cases.
- The full matrix used left positions 195, 236 and 257 with blur, solid,
  opacity 0.7 or a 12px box shadow plus a rounded overflow case at each scale.
  21 of 26 pairs matched exactly, including all 20 non-blur controls. The
  three other blur differences had a maximum channel delta of one.
- For strips, use a 200×420 relative wrapper, move the box to (64,257)
  and size it to 80×40. Use `-vw 224 --pixel-ratio 1` with automatic height,
  one thread and `RADIANT_TILE_THRESHOLD` of 100000000 versus 1. Set
  `RADIANT_TILE_STRIP_H` to 256 physical rows times scale. The same difference
  counts appear across Y. Moving to 168 rows times scale gives exact matches.
- For order, generate non-overlapping absolute 3×3 boxes at
  `(2+5*(i%100), 2+5*floor(i/100))` with `z-index` of `i+1` or `N-i`.
  Use the same viewport at 1×, one thread, `MEMTRACK_MODE=STATS` and
  `RADIANT_RENDER_METRICS=1`. Discard one warmup pair per size. Alternate
  order for nine measured pairs and use [`profile_frames`](../../utils/benchmark_radiant_rendering.py).
  PNG hashes and command counts matched in each pair. Disjoint boxes
  isolate cost. Overlapping boxes are needed to verify ordering.

**Native correctness.** Ran the existing debug binaries from `radiant/`
with `LAMBDA_TEST_HEADLESS=1` and `LAMBDA_AUDIO_OUTPUT=offline`.
`test_display_list_gtest` passed 107, `test_retained_display_list_gtest` 66,
`test_paint_gtest` 40, `test_layout_custom_gtest` 13 and
`test_layout_dynamic_gtest` 167. Two paint performance tests were disabled.
Separate diagnostic probes failed as recorded in RI-369, RI-372 and RI-373.
The fault injector affected later allocations too. The original serial control
logged clip underflows when clip copies failed. See [RI-369](../Radiant_Issue_Ledger.md#ri-369).

**Local evidence.** The ignored `temp/radiant-render-review/` directory
holds `review-build.log`, `probe.py`, `pixels.cjs`, `strip.py`, `border.py`,
`pixels.json`, `strip.json`, `order.json`, `scan.py`, `deadsweep.log`,
`native.cpp`, `probe.mk`, `focused.log` and the logs named in the ledger.
With the local files present and the native debug archives built, rerun the
diagnostics from the Lambda root. Three probe cases assert the intended behavior
and fail on the reviewed build.

```sh
d=temp/radiant-render-review
export TMPDIR="$PWD/$d" LAMBDA_TEST_HEADLESS=1 LAMBDA_AUDIO_OUTPUT=offline
make -C radiant -f Makefile -f "../$d/probe.mk" INPUT_ROOT="$PWD/lambda-input" native
RADIANT_RENDER_THREADS=2 "$d/native" --gtest_filter='RenderReview.*'
PROBE_KEEP=1 RADIANT_RENDER_THREADS=2 "$d/native" --gtest_filter=RenderReview.RetiredSvg
PROBE_FAIL=2 RADIANT_RENDER_THREADS=2 "$d/native" --gtest_filter=RenderReview.ReplayAfterTileFailure
PROBE_FAIL=2 RADIANT_RENDER_THREADS=1 "$d/native" --gtest_filter=RenderReview.ReplayAfterTileFailure
```

The diagnostic scripts are local review aids. The source for the
regressions is [test_render_frame_gtest.cpp](../../radiant/test/test_render_frame_gtest.cpp).
From the Lambda checkout, use the following commands to run the native cases.

```sh
make -C radiant -j8 INPUT_ROOT="$PWD/lambda-input" build/test/test_render_frame_gtest
(
    cd radiant
    mkdir -p temp
    export LAMBDA_TEST_HEADLESS=1 LAMBDA_AUDIO_OUTPUT=offline
    for threads in 1 2
    do
        RADIANT_RENDER_THREADS="$threads" ./build/test/test_render_frame_gtest || exit 1
    done
)
```

**Implementation gates.** Run the focused tests at each step. For layout
changes run `make lint ARGS='--rule ^no-int-cast-radiant$'` and layout smoke.
At integration, check the native closure, both host builds, Radiant baseline,
SVG and PDF exports, Scene3D, and release timing and memory on representative
pages. Compare against the same inputs, including existing
[RI-367](../Radiant_Issue_Ledger.md#ri-367) and
[RI-368](../Radiant_Issue_Ledger.md#ri-368). The [verification results](#verification-results) record
the scope of the implementation checks and their limits.
