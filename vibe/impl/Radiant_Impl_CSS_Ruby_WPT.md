# CSS Ruby WPT implementation

**Latest checkpoint, 2026-12-29.** [M54](#m54) repairs forced breaks in
isolates and horizontal static positions in right-to-left Ruby.
[RI-367](../Radiant_Issue_Ledger.md#ri-367) retains **155 of 212**
geometry matches. The original cases and the separate diagnostics are
reported below under [D10.1.10](#m45).

Status: active. Started 2026-11-02 on `codex/css-ruby-wpt`, source base
`c5e40c521`. The imported suite contains 212 documents. The initial worktree
run reports 19 full matches, 193 geometry mismatches, and no execution errors.
Computed roles, HTML construction, shared columns and annotation hiding are
qualified with existing aggregate failures documented below. Annotation-break
normalization, inline font boxes, Ruby spacing, nested envelopes and non-inline
Ruby formatting and isolated-inline margin advances are also qualified. General flow
integration and the remaining raw suite failures are still open. Coordinated
horizontal flow is qualified for source-text fragments, complete shared columns
and neighboring whole atomic units. Spanning/missing columns and vertical/RTL
source fragmentation remain open. Completed-line trailing spaces and bounded
Ruby column reconciliation are qualified; hidden-annotation CSSOM exposure and
float exclusion for internally split Ruby remain open. Whole unbroken Ruby
float bands, relative-offset composition and block-axis annotation margin
envelopes are qualified. Inline margin contributions and source border-box
publication are also qualified. The objective is not complete.
Semantic line-over/under mapping and internal block-start padding are qualified
for ordinary Ruby across horizontal and both vertical writing modes.
First-line position inheritance is qualified for selected horizontal source
fragments, including retained line membership changes.
Ruby column completion also retains newly introduced leading base-float
exclusions.
Floats in a reading affect clearance, auto-height and same-line placement
in the containing block. Internally fragmented float bands remain partial.

## Objective and contracts

Repair the failures exposed by `make layout suite=wpt-css-ruby` through shared
CSS implementations. Preserve upstream fixtures, browser references,
comparison tolerances, and failure reporting. Scores are evidence, not an
accepted baseline.

[CSS Ruby 1](https://drafts.csswg.org/css-ruby-1/) governs box normalization,
pairing, placement, whitespace, line breaking, and formatting properties.
[CSS Display 3](https://www.w3.org/TR/css-display-3/) governs computed display,
blockification, and inlinification. Existing Lambda contracts remain unchanged:
**D10.1.4** for XHTML admission, **D5.1.4 / D5.5.1** for document and
layout-scratch ownership, **D5.5.2** for retained value ownership, and
**D6.3.3 / D6.4.1** for script roots and evaluator lifetime.

## Initial source findings

`layout_inline.cpp` currently identifies annotations by the `rt` tag, lays out
all bases as one run, and centers each annotation over that whole run. The
intrinsic-width probe repeats the tag classification. This loses computed
display roles and the segment/column pairing specified in CSS Ruby 1
sections 2.1–2.3. The current simple-pair geometry is a bounded implementation,
not a model that can be extended with per-fixture conditions.

The raw Chromium references also expose browser limitations: in
`rbc-rtc-basic-001`, authored `ruby-base-container` and `ruby-text-container`
compute to `inline`. In `ruby-annotation-pairing-001`, the source explicitly
records a Chromium pairing failure. Audit these independently against the
specification; an engine must not copy an incorrect browser result to improve
the raw score.

## Delivery sequence

1. **Execution and inventory (P0 prerequisite).** Build and run the suite in
   this worktree. Classify load/crash/readiness failures separately from
   computed-value, intrinsic-size, and placement disagreements. Isolate one
   document before assigning the cause of a batch failure.
2. **Computed roles and line metrics (P1).** Correct inlinification and
   blockification before layout, classify annotations by computed display, and
   keep annotation line-height out of the base metrics. Verify direct/nested
   markup and retained display changes independently of browser limitations.
3. **HTML ruby tree construction (P1 prerequisite).** Apply the HTML in-body
   start-tag rules for omitted `rb`/`rt`/`rp`/`rtc` end tags. Validate sibling
   order, annotation-container preservation, and scope boundaries before
   extending layout pairing.
4. **Ruby structure and horizontal columns (P1).** Use computed display roles
   and a shared normalized segment/level/column model for measurement and
   placement. Represent anonymous structure in layout scratch without changing
   source DOM parent/sibling links. Cover successive base/annotation pairs,
   annotation-only columns, nested inline bases, and arbitrary elements with
   ruby display roles. Reuse existing flow, text metrics, and view-tree shifts.
5. **Formatting and whitespace (P1).** Apply inherited ruby alignment and
   positioning, annotation hiding, and the normalization whitespace rules to
   the same model. Keep source text/DOM identity and paint geometry coherent.
6. **Flow integration (P1).** Address intrinsic contributions, line breaking,
   overhang, non-inline containers, positioning, bidi, and vertical axes in
   finite groups selected from the observed failures.
7. **Qualification.** Run the complete Ruby suite and required Radiant gates
   at stable milestone boundaries. Record spec/browser disagreements and
   unresolved feature families explicitly.

## Verification budget

Use a focused original WPT case and adjacent variants during an edit loop.
Add native assertions when they independently test pairing, geometry, or
retained reflow that raw Chromium cannot establish. At a layout milestone
boundary, run the dimension-cast lint and the Radiant baseline once; repeat
only for relevant new changes or unresolved failures. Keep builds separate
from running consumers. Use the worktree's own executable and source, and
store diagnostics under its `temp/` directory.

## M1: computed roles and annotation metrics

Confirmed causes:

- The base line merges an annotation's independent line metrics, then adds its
  inherited line-height to the base line a second time. A `64px/5` WPT base
  becomes 480px high instead of retaining its 320px line. CSS Ruby 1 §3.3
  excludes annotation line-height; §3.6 uses available leading. Replace the
  independent-line merge with the actual annotation-box contribution on its
  annotated side. Use a stable base baseline across every annotation so a
  preceding annotation cannot be counted again.
- Display fix-up checks only a directly-parenting internal ruby box, omitting
  the ruby container and recursive inline descendants. CSS Display 4
  [§2.7](https://drafts.csswg.org/css-display-4/#inlinify) passes inlinification
  through inline flow boxes and stops at atomic/independent contexts.
  Preserve inner flex/grid/table/ruby roles and list-item identity. Floats and
  positioned internal ruby boxes blockify to ordinary block flow.
- Layout and intrinsic lookahead identify annotations by the `rt` tag.
  Centralize computed-display classification and use it for placement,
  bounding-box exclusion, final alignment, and lookahead. Author changes from
  ruby-text to inline must remove annotation behavior on retained reflow;
  arbitrary elements with ruby-text must acquire it.

Acceptance checks:

- `RubyAnnotationsUseExistingLeadingWithoutTheirOwnLineHeight`: direct and
  nested bases, over/under annotations, inherited/zero/large annotation
  line-height, an ordinary-inline control, and retained reflow. Passes after
  the line-metric repair.
- `RubyDisplayFixupRecursesThroughInlineBoxesAndStopsAtFormattingContexts`:
  direct/recursive/contents/list-item cases, atomic/flex/grid boundaries,
  hidden/content boxes, out-of-flow internal roles, and live ancestor changes.
  Passes, including the final computed-role extension.
- `RubyFormattingFollowsComputedRolesAcrossRetainedDisplayChanges`: native
  versus arbitrary-element markup, an `rt` explicitly made inline, and live
  annotation-role removal/restoration. Passes.

The raw suite remains 19/212 after the metric-only change and reaches 20/212
after computed-role fixes. `ruby-justification-001` becomes a full match, with
no previously full cases lost. Recursive inlinification improves from 0% to
44.4% element matches, while separate normalization disagreements remain. Logs:
`temp/ruby-initial.log`, `temp/ruby-after-leading.log`,
`temp/ruby-after-computed-roles.log`, `temp/ruby-native-roles.log`.

The first Radiant gate is interrupted after denied macOS window-service
connections hang native graphics tests. Its layout component reports four
related regressions: three initial-letter/ruby cases and
`multicol-fill-balance-021`. Focused diagnosis finds that the initial's measured
annotation displacement must also affect its origin-line advance, subtracting
the raised-origin displacement already applied. Atomic annotation children
also retain their actual extent even when overflowing the annotation's font
box; their extent is independent of annotation line-height. The four focused
cases pass after these repairs. The gate also records a browser-global-profile
UI failure whose attribution is pending. Rerun the aggregate with native
graphics access after the parser prerequisite and focused checks are stable.
No test tolerance, upstream fixture, capture, or accepted score was changed.

The native-graphics rerun completes all 29 components. Every layout baseline
category passes with no recorded regressions (4973 full matches and 301
accepted partials), and all 441 text-query tests pass. The aggregate remains
red: `dom_browser_global_profile` fails two assertions, and seven slide UI
fixtures abort after their assertions pass. A separately rebuilt, unchanged
`c5e40c521` host reproduces all eight failures from this checkout's cwd. Six
slide failures reproduce in the initial seven-case control; reorder reproduces
on an isolated rerun with both hosts. Logs: `temp/ruby-m1m2-radiant-baseline.log`,
`temp/ruby-head-dom-control.log`, `temp/ruby-head-slide-control.log`,
`temp/ruby-head-reorder-control.log`, and `temp/ruby-current-reorder-control.log`.
These unrelated existing failures remain visible; no baseline exemption is
added. All edited sources are restored and the current host rebuilt after the
control experiment.

## M2: HTML ruby start-tag construction

`ruby-align-002a` exposes an earlier disagreement: `<rt>` remains inside an
implicitly closed `<rb>`, so styling/layout receive the wrong parent and child
sequence. The HTML tree builder already has ruby tags in its implied-end-tag
class, but has no dedicated in-body start-tag branch to use that class.

Follow the HTML Standard's
[in-body rules](https://html.spec.whatwg.org/multipage/parsing.html#parsing-main-inbody):
`rb`/`rtc` generate all implied end tags when ruby is in scope; `rp`/`rt` do so
except for `rtc`. Unexpected non-implied current nodes produce a parse error
without an extra stack pop. All four tags share the insertion path and existing
scope/closing helpers. XHTML admission remains governed by **D10.1.4** and
does not use these HTML recovery rules.

Acceptance: omitted-end-tag sibling ordering, sequential annotation containers,
uppercase HTML tokens, preservation of a non-implied formatting parent,
ordinary tags outside ruby scope, and an object scope boundary. Both new HTML
parser tests pass. The original Ruby suite remains 20 full matches and 192
mismatches, with no execution errors. Qualification also includes input parser
gates and the Radiant gate.

The input baseline passes all 2112 checks: HTML5 WPT parser 364, CommonMark
1343, YAML 391, ASCII Math 3, and LaTeX Math 11. The YAML cases now use the
tracked `lambda-test/yaml` snapshot (D9.1.1v4); the other tracked corpus links
resolve through the worktree's companion-corpus link. Log:
`temp/ruby-m2-input-baseline.log`.

The full input run executes 4621 checks but is not green. Its sandboxed PDF
component times out in four native WebGL cases, also marking unexecuted cases
in those batches failed. A bounded rerun of that component with native graphics
access completes all 470 cases: 465 pass and five fail; all four WebGL cases
pass. The remaining five concern inside-image list markers, a background image,
RTL line clamping, Ghent PDF import, and a tide-table PDF round trip. The ten
wiki-formatting failures and twelve script-format prose failures also remain.

Separately rebuilt unchanged `c5e40c521` native runners reproduce the same five
PDF failures and ten wiki failures; the unchanged host reproduces all twelve
prose failures. The combined component evidence therefore leaves 27 existing
input failures, with no new failure attributed to these Ruby repairs. This is
not a claim that the aggregate gate is green. Evidence:
`temp/ruby-m2-input-full.log`, `temp/ruby-m2-input-summary.json`,
`temp/ruby-m2-pdf-native-graphics.log`, `temp/ruby-m2-pdf-native-summary.json`,
`temp/ruby-head-pdf-control.log`, `temp/ruby-head-wiki-format.log`,
`temp/ruby-head-wiki-modular.log`, and `temp/ruby-head-script-formats.json`.
The edited sources are restored, and the current host/native runners rebuilt
after the control experiment.

## M3: normalized segment and column model

Priority: P1. Ordinary multi-pair ruby currently centers each annotation over
all bases. This breaks the common `<ruby>base<rt>reading</rt>base<rt>reading</rt>`
case, not just complex markup.

Build transient virtual structure from computed display roles, following CSS
Ruby 1 §2.2–§2.3. A segment owns one base level and its following annotation
levels. Each level owns explicit boxes or anonymous source-node ranges; no
source node is reparented. Consecutive annotations form one level, consecutive
annotation containers form separate levels, and a new base level starts the
next segment. Missing bases or annotations become empty virtual boxes. A
single anonymous annotation within an explicit annotation container spans its
segment; a single explicit annotation pairs only with the first base.

Use this structure for both intrinsic measurement and used placement. Size
each column from all participating boxes; distribute spanning excess across
its columns per §3.1.1. Retain the established base inline formatting context
and separate annotation contexts. Reuse the existing view-tree shifting and
inline bounding-box functions. Normalization lifetime is bounded by layout
scratch (**D5.5.1**); retained paint/query data belongs to the selected view
pool (**D5.1.4**).

Acceptance: successive simple pairs, consecutive explicit base/annotation
boxes, annotation-only and missing-annotation columns, two annotation levels,
one spanning anonymous annotation, computed roles on arbitrary elements, and
unchanged source sibling/parent links after retained reflow. Alignment,
auto-hiding, whitespace gap pairing, vertical-axis mapping, and fragmentation
remain subsequent finite deliveries against this shared structure.

A bundled Chromium 152 probe with Ahem records the column/query contract in
`temp/ruby-column-browser-probe.json`: a 20px base with a 40px annotation has a
40px base text range; a 40px base with a 10px annotation gives the annotation
text range 40px; successive 20/30px and 40/10px pairs occupy adjacent 30px and
40px columns, totaling 70px. Text ranges include allocated alignment space.
Preserve that geometry while arranging actual glyph advances; shifting only
the range rectangle to the glyph origin is insufficient. Center/start and
space distribution therefore need separate measured-content offsets when
column boxes expand. Reuse the existing text-justification machinery, including
its paint and source-range consumers, instead of adding a second glyph path.

The shared scratch model now supplies both intrinsic column measurement and
used placement. `RubyColumnsPairSegmentsLevelsAndAnonymousSpanningContent`
passes all eight cases, including retained reflow and preservation of source
parent/sibling links. The successive-pair case now measures and uses 70px;
changing its first annotation font from 10px to 20px and back changes both
used and max-content width from 70px to 100px and back. Unbroken Latin bases
retain their combined min-content width, using the existing inline boundary
and min-run helpers. Annotation-only ruby contributes its virtual base font
strut rather than a zero-height line.

Expanded column ranges retain separate glyph insets and alignment advances.
The existing glyph visitor, raster/export projections, caret geometry and
text justification consume that data; no second shaping or painting path is
introduced. The range/caret browser probes remain under `temp/`, including
`ruby-column-caret-browser-probe.json`.

Two prerequisites surfaced during integration. First, CSS Ruby §3.5 forces
`unicode-bidi` isolation on the container and internal roles. Computed CSSOM,
native style, explicit inheritance and the inline boundary classifier now use
the same value transform. An existing inheritance branch incorrectly copied
the parent's direction enum into `unicode-bidi`; it now uses the computed
property consumer. Isolate boundaries reset the existing kerning context, so
a preceding space cannot kern with the first base glyph and inflate its union.
Base bidi collection excludes annotation levels; their own isolate contexts
continue through the existing bidi resolver.

Second, justification expanded descendant advances without refreshing their
inline ancestors. The later block refresh deliberately skips isolates, so
the Ruby box retained its old width despite correct child positions. The
shared justification walk now finalizes changed inline bounds bottom-up,
reusing the same finalizer as line shifting and leader expansion.
`RubyAndIsolateBoundsIncludeJustifiedDescendantAdvances` exercises ordinary
inlines, isolates and Ruby with causal line-width changes.

Chromium 152 reports `unicode-bidi: normal` for Ruby and annotation roles,
unlike CSS Ruby §3.5's forced computed value. It also uses different
annotation-only line metrics in the independent probe
`temp/ruby-isolation-empty-browser-probe.json`. The implementation follows the
specified computation and virtual-base structure; the raw Chromium references
and comparison tolerances remain unchanged.

Qualification exposed a shared empty-inline whitespace defect in
`multicol-fill-balance-031`: the initial text trim removed line-leading spaces
but left the preflight's `had_leading_space` flag set. A first overlong word
therefore wrapped after an empty inline's allocation. The text path now clears
the consumed opportunity, following CSS Text 3 §4.1.2. The regression test
fails before the fix for ordinary decorated inlines, isolates and annotation-only
Ruby; all pass after the fix, including retained width changes and a nonempty
preceding-word control that must still wrap. The original multicolumn case
again fully matches. Logs: `temp/ruby-empty-inline-regression-before.log`,
`temp/ruby-m3-multicol-fixed.log`; independent ordinary-inline browser controls
are in `temp/ruby-empty-base-wrap-browser-probe.json`.

Focused validation passes all eleven Ruby/justification/empty-inline checks.
The raw WPT run has **31 full matches and 181 mismatches**, with no execution
errors and no lost matches relative to M1/M2's 20. Newly matching cases include
different-sized bases, four text-combine cases, text collapse and one line
breaking case. Logs: `temp/ruby-columns-native-8.log`,
`temp/ruby-after-columns-3.log`,
`temp/ruby-columns-final-score-delta.json`. The layout dimension lint and
`git diff --check` pass.

M3 qualification completes with **4973 full matches, 301 accepted partials,
and zero layout regressions** across the required layout baseline suites;
all **446 native text-query checks** pass. The complete Radiant gate still
fails the existing browser-global profile and ten slide teardown exits after
their assertions pass. The additional slide caret, table, editor and sidebar
cases reproduce with the saved unchanged `c5e40c521` executable, including the
intermittent sidebar-delete exit. This does not claim the aggregate gate is
green. Logs: `temp/ruby-m3-radiant-qualified.log`,
`temp/ruby-m3-head-extra-slide-controls.log`,
`temp/ruby-m3-head-slide-controls-2.log`,
`temp/ruby-m3-head-sidebar-delete-1.log`; gate artifacts are copied to
`temp/ruby-m3-qualified-gate/`.

All input native runners are rebuilt before `make test-input`. With native
graphics and bounded nested concurrency it completes **4594/4621 checks**,
retaining exactly the 27 pre-existing wiki/prose/PDF failures already confirmed
on the unchanged base during M2. Every CSS runner passes; no WebGL capture is
skipped or times out. Logs and summary:
`temp/ruby-m3-input-qualified.log`,
`temp/ruby-m3-input-output/test_summary.json`,
`temp/ruby-m3-input-failures.json`. The Ruby module's normalized types and
builder/column helpers remain private to its implementation; its header
exposes only measurement, placement and line-finalization entry points.
After that interface cleanup, the host/native runner rebuild, all eleven
focused checks, the 31/212 raw WPT result, the dimension lint and diff checks
remain unchanged (`temp/build-ruby-m3-private-model.log`,
`temp/ruby-m3-final-focused.log`, `temp/ruby-m3-final-wpt.log`).

This milestone does not complete whitespace-gap normalization, annotation
auto-hiding, break suppression, synchronized wrapping within or across columns,
vertical/RTL placement, anonymous ruby outside a container, or overhang.
Complex parallel min-content breaks and spanning wrap opportunities remain
part of that flow work. These are subsequent finite deliveries against the
shared model, not exceptions in the fixture harness.

## M4: hidden annotation participation

Priority: P1. Redundant readings and explicitly collapsed annotations must not
widen columns or raise lines, while subsequent readings must keep their base
pairing. CSS Ruby 1 §2.4 defines that difference from ordinary `visibility:
hidden` and from removing an annotation before pairing.

Compute hiding on normalized paired boxes before measuring columns. Compare
untransformed source text content, ignoring element boundaries; retain the
normalization model's source links and pairing. Layout, intrinsic measurement,
paint and text queries must agree on the annotation's absent participation.
Do not overwrite authored style or source text. Keep paired flags in the
existing scratch scope and comparison buffers call-scoped (**D5.5.1**).

Acceptance: an identical reading with a larger annotation font contributes no
size; changing the reading to different text and back reverses that effect;
nested markup compares equal text; source whitespace and text transformation
are compared before rendering; `visibility: collapse` removes size while
`visibility: hidden` reserves it; a later reading retains its original base;
and a spanning anonymous annotation uses its full paired base content.
The engine does not implement `ruby-merge`; M4 covers default separate
annotations. Add that property in a later delivery together with its sizing
and alignment behavior, including its disabling of hiding.
Use focused native layout, intrinsic, query and glyph checks during editing;
run the raw Ruby suite and required gates at the milestone boundary.

The bundled Chromium 152 probe does not hide identical annotations and does
not remove a collapsed annotation's column contribution
(`temp/ruby-hiding-browser-probe.json`). Preserve those browser references;
native assertions follow the specification for this unsupported behavior.
The separate plain-text probe also checks small/large annotation fonts and a
Japanese kana reading (`temp/ruby-autohiding-plain-browser-probe.json`); none
auto-hide in Chromium 152.

The normalized model now computes hiding after pairing and before intrinsic
measurement. It compares source text with the shared `dom_collect_text_content`
helper, promoted from the DOM adapter into the source-DOM layer and reused by
textarea initialization as well. Two reusable native buffers are released
before normalization returns; no text or source node is copied into retained
view state. Hidden boxes keep their unit indices but contribute zero width.

Used layout suppresses the hidden source range's geometry and text rectangles.
A selected-view `ruby_annotation_hidden` output distinguishes that result from
authored visibility. The ordinary flow clears it when a node participates
again; lifecycle reset, temporary measurements and retained flow replay all
save/reset it with the corresponding view geometry. The common visibility
classifier applies it to paint, focus and hit queries without allowing a
descendant's authored `visibility: visible` to restore a hidden reading.
Rendered Range text excludes it while raw Range text retains the source.
These remain selected-view outputs under **D5.1.4 / D5.5.1**.

`RubyHiddenAnnotationsRetainPairingWithoutContributingSize` fails before the
implementation: the identical-reading case measures/uses 110px rather than
70px, and a nested identical reading uses 80px rather than 40px. It now passes
the nine geometry cases, source whitespace/transform comparisons, spanning and
empty text, preserved later pairing, initial/retained layout, and text,
display-role and visibility mutations. Range rectangles disappear/reappear,
raw text remains `XX`, and the shared paint walk visits the three visible text
nodes without visiting the hidden reading. All nine focused Ruby/whitespace
checks pass (`temp/ruby-m4-native-4.log`); the dimension lint passes.

The earlier atomic annotation line-metric fixture gave both its base and its
reading empty text. That must auto-hide under §2.4, so its reading now contains
distinct text to keep the independent metric control visible. A separate
empty-content case explicitly requires auto-hiding and a 50px base-only line;
the visible atomic controls still require a 100px line.
The terminal-space fixture had the same issue with identical whitespace-only
source text. Its distinct 5px reading plus 10px atomic box now requires a 15px
annotation, excluding the trailing collapsible space. This preserves that
independent whitespace assertion while the new empty-content test covers
mandatory auto-hiding.

The raw Chromium comparison currently has **30 full matches and 182
mismatches**. Its only lost match is `ruby-text-collapse`: Chromium retains
collapsed annotation sizing, contrary to §2.4. The native collapse/hidden/
visible mutation control checks the required 70px/190px distinction. References
and tolerances remain unchanged. Logs: `temp/ruby-m4-reproducer-before.log`,
`temp/ruby-m4-final-wpt.log`, `temp/ruby-m4-wpt-delta-1.json`. The shared text
content helper also serves the DOM adapter, requiring both Radiant and Lambda
baseline qualification.

The Radiant aggregate completes with **4973 full layout matches, 301 accepted
partials and zero layout regressions**. It reports the known browser-global
profile and the twelve slide teardown exits already reproduced on the base,
plus the terminal-space control's old visible-annotation expectation. After
correcting that fixture, the entire native text-query component passes
**447/447** checks. The engine implementation is unchanged between that
aggregate and the component replay. The updated focused run also verifies
that a descendant's explicit `visibility: visible` cannot restore a collapsed
annotation, while it still overrides ordinary inherited `visibility: hidden`.
Logs: `temp/ruby-m4-radiant-baseline.log`,
`temp/ruby-m4-radiant-output/`,
`temp/ruby-m4-focused-final.log`,
`temp/ruby-m4-text-query-qualified.log`. This does not claim the raw aggregate
gate exited successfully. The pure hidden-ancestor query is inline in the view
header so Range-only/native state-store consumers do not acquire a graphics
pool linkage dependency.

The required Lambda baseline completes **8501/8502** checks: all **2112/2112**
input baseline checks and **6389/6390** runtime checks. Its sole failure is
`proc_mir_mvp_roots`, whose final subnormal boxed-value comparison prints
`false` instead of the golden `true`. Both the current host and saved unchanged
`c5e40c521` host reproduce exactly that output, so the unrelated failure is
retained rather than changing its golden or runtime during Ruby work.
Logs: `temp/ruby-m4-lambda-baseline.log`,
`temp/ruby-m4-lambda-output/`,
`temp/ruby-m4-core-roots-head.txt`,
`temp/ruby-m4-core-roots-current.txt`.

The full input gate is rebuilt and completes **4594/4621** checks, with the
exact same 27 wiki/prose/PDF failures as M3 and no new failure. All CSS runners
pass, and no PDF/WebGL case is skipped. Logs and summary:
`temp/build-ruby-m4-input-runners.log`,
`temp/ruby-m4-input-qualified.log`,
`temp/ruby-m4-input-output/test_summary.json`.
The native host is restored after Lambda's debug-host gate; the final raw Ruby
run remains 30/212. Dimension lint and diff checks pass. This closes default
annotation hiding; merge behavior, whitespace boundaries between hidden and
visible annotation sequences, and general wrapping remain later flow work.

## M5: annotation forced-break normalization

Priority: P1. Annotation `<br>` and preserved source newlines currently create
extra lines. CSS Ruby 1 §2.2 step 7 instead converts forced annotation breaks
using collapsible segment-break rules, irrespective of authored `white-space`.
Their source DOM and computed style remain intact. HTML's rendering model
describes `<br>` as a newline control; its used break behavior must therefore
follow this normalization as well as ordinary text processing.

Use one computed-role policy for layout, intrinsic measurement, bidi and text
projection. Extend the existing collapsible-space ownership/trim path to a
break-marker box rather than creating fake DOM text or a separate glyph path.
Retain the source marker's used geometry in its existing view ownership domain
and journal it with the corresponding view state (**D5.1.4 / D5.5.1**).

Acceptance: direct/nested annotation BRs and preserved newlines; leading,
repeated and trailing converted breaks; surrounding collapsed spaces;
preserved ordinary spaces; arbitrary elements with annotation display roles;
text/range and glyph positions; intrinsic/used size agreement; retained role
changes. Ordinary text and base independent formatting contexts must retain
their forced breaks. Annotation breaks inside nested formatting contexts
follow §2.2's annotation rule. Full synchronized wrapping remains subsequent
work against the shared column model.

Chromium 152's Ahem probe confirms a converted BR has a space allocation and
that an independent inline-block in the base still breaks
(`temp/ruby-br-inlinification-browser-probe.json`). Some pinned WPT references
expect all Ruby-related BRs to disappear without a separator; use the current
specification and independent normalization controls, preserving the raw
references. Base-only BR/newline handling requires its own audit rather than
blanket suppression based on a tag name.

Verification budget: focused native normalization and existing Ruby/whitespace
checks in the edit loop; raw Ruby suite and dimension lint; required Radiant
and input gates at the stable milestone boundary. Add other required gates if
the owning stage expands beyond layout/CSS projection.

### M5 implementation and evidence

`layout_ruby_annotation_content` derives annotation membership from computed
roles, including descendants inside independent formatting contexts. Used LF
processing overrides the break policy without changing authored spaces or
computed `white-space`. Converted BRs retain their own source element/view and
space advance. The existing trailing-space trim accepts that box as an owner;
`Linebox::clear_trailing_space` clears both the advance and owner together.
The existing view snapshot already journals the marker's geometry, while its
line-context borrow remains pass-local (**D5.1.4 / D5.5.1**).

Intrinsic collectors and the generic inline-run aggregation recognize converted
BRs as separators. The shared normalizer takes explicit inline-edge context so
it does not discard a separator merely because it crosses a source-node
boundary. Annotation formatting contexts bound that lookup. Bidi receives
U+0020 instead of a paragraph boundary; repeated source LFs retain their source
ownership with zero advance. Paint export, raster/shadows and reversed-cluster
measurement use the same space-survival decision. This fixes a mixed Hebrew/
Latin control where treating each raw LF independently displaced glyphs by
20px even though the annotation's total width was correct.

`layout_ruby_break_normalization.html` covers direct/nested BRs, repeated and
line-edge breaks, preserved spaces/newlines, split inline owners, arbitrary
annotation roles, independent annotation/base contexts, RTL and mixed bidi.
The native test checks used/intrinsic agreement, glyph placement against a
single-space control, LF Range geometry, unchanged source/computed style and
retained role changes. The focused Ruby/whitespace selection passes 11/11.
The complete native text-query component in the Radiant aggregate passes
448/448. Logs: `temp/ruby-m5-reproducer-before.log`,
`temp/ruby-m5-bidi-control-before.log`,
`temp/ruby-m5-focused-final.log`, `temp/ruby-m5-radiant-output/`.

The raw suite remains **30 full matches / 182 mismatches**, with no lost full
match or execution error. Annotation normalization improves the element match
rates of `ruby-line-break-suppression-001` (6.3% to 18.8%) and `-003` (0% to
17.6%); their remaining failures include base-level behavior. Raw references
and comparison tolerances are unchanged. Logs:
`temp/ruby-m5-wpt-first.log`, `temp/ruby-m5-wpt-delta.json`.

Qualification finishes with **4973 full layout matches, 301 accepted partials
and zero layout regressions**, including **448/448** native text-query checks.
The aggregate reports nine slide teardown exits, all among the cases already
reproduced on unchanged `c5e40c521`; no new failing case appears. This run's
browser-global profile and the other previously failing slide cases pass.
The gate remains red; no exemption is added. Logs and summary:
`temp/ruby-m5-radiant-baseline.log`,
`temp/ruby-m5-radiant-output/test_summary.json`.

The rebuilt full input gate completes **4594/4621**, with exactly the same 27
wiki/prose/PDF failures as M4, no new or resolved failing case and no skipped
case. CSS runners pass. Logs: `temp/build-ruby-m5-input-runners.log`,
`temp/ruby-m5-input-qualified.log`,
`temp/ruby-m5-input-output/test_summary.json`.
Dimension lint and diff checks pass. The generated CSS support inventory is
refreshed because source/test line references moved; its registrations and
qualification fields are unchanged, and the generator's check passes.

The next diagnostic target is textless inline annotation geometry. In the
saved `ruby-align-001` output, all text and base-column geometry match, while
each visible annotation containing a 160px-wide zero-height atomic child has
zero height. Chromium exposes its 8px font box. Inspect the shared inline
font-box/strut path and preserve descendant overflow independently before
changing placement; do not add a per-fixture annotation height.

## M6: inline font boxes around atomic content

Priority: P1. Diagnose the textless-inline content-area path shared by ordinary
inlines and Ruby annotations. CSS 2.2 §10.6.1 defines the inline content area's
height from its font, while child atomic boxes can overflow it. CSS Ruby
§3.1.2/§3.3 uses the annotation's inline content box, and §3.6 excludes its
authored line-height from Ruby line spacing. Keep annotation font-box geometry
and descendant overflow/line contributions distinct.

First qualify a native reproducer against Chromium for zero-height and taller
atomic descendants, nested inline owners, inherited and differing fonts,
zero/large annotation line-height, over/under placement and computed role
changes. Reuse the existing inline font/strut/fragment helpers; preserve source
identity and selected-view ownership (**D5.1.4 / D5.5.1**). Include zero
font-size and hidden annotations as controls. Run focused checks during the
edit loop, then raw Ruby, dimension/inventory/diff checks and the required
Radiant milestone gate when stable. Broaden input qualification only if
source/interface changes or unresolved concerns require it.

The Chromium control confirms 20px font boxes for ordinary atomic-only
wrappers, 10px boxes for the annotation owners, and zero font boxes at zero
font size. Zero and large annotation line-height do not change those content
heights (`temp/ruby-inline-font-box-browser-probe.json`). The native
reproducer narrows the failures to zero line-height and zero font size.

The existing content-area helper is promoted from `layout_text.cpp` and shared
by inline construction, final line alignment and collapsed-span fixup. It
keeps a resolved zero font size at zero instead of falling back to leading.
Construction and final alignment both normalize a real inline extent even
when its line-height is zero. This also removes a duplicated font-height
fallback in final alignment. The first edit fixed annotations but the
ordinary controls exposed final line alignment overwriting their geometry;
both phases now use the same content-area policy. Focused adjacent font/Ruby
checks pass 14/14; final qualification is recorded below.

The new native test preserves the ordinary atomic baselines and descendant
heights, checks nested owners and differing child fonts, and exercises
retained font/display/visibility changes without changing source identity.
Logs: `temp/ruby-m6-reproducer-before.log`,
`temp/ruby-m6-focused-first.log`, `temp/ruby-m6-focused-second.log`.

The corrected font boxes exposed a second root cause: Ruby spacing compared
preliminary box coordinates with a finalized paragraph baseline, adding the
paragraph's leading twice. Three alignment cases lost their previously
matching text positions in that intermediate build. Spacing now accumulates
the complete over/under stack and reserves only its shortfall against the
existing line height (CSS Ruby §3.6). Additional leading goes to the sides
whose annotation extents exceed the available half-leading. This allows
annotations to overflow their own line box while keeping equivalent successive
Ruby lines apart. The existing initial-letter adjustment is retained.

A visible zero-font annotation still establishes an annotation level, even
though a tall atomic descendant overflows its zero-height font box. The
Chromium control gives that row a 20px base extent, while a base-only Ruby at
zero line-height leaves a zero-height line. The model distinguishes these
cases by visible annotation geometry and reuses the shared font/atomic baseline
queries for the base extent. Native retained controls reproduce both.

The raw suite improves to **33 full matches / 179 mismatches**, with no lost
full match or execution error. New matches are `nested-ruby-pairing-001-ref`,
`no-break-opportunity-at-end-ref` and `ruby-autohide-001`. The three intermediate
alignment regressions are recovered; other partial mismatches remain recorded
without changing references or tolerances. Logs:
`temp/ruby-m6-wpt-spacing.log`, `temp/ruby-m6-wpt-spacing-delta.json`,
`temp/ruby-m6-focused-spacing-rebuilt.log`.

The Radiant gate's text-query component passes **449/449**. Every layout
baseline category passes: **4974 full matches, 300 accepted partials and zero
regressions**. One CSS Text baseline case improves from partial to full. The
aggregate remains red on the same twelve slide teardown cases already
reproduced on the unchanged base; the browser-global profile passes. Logs:
`temp/ruby-m6-radiant-baseline.log`,
`temp/ruby-m6-radiant-output/test_summary.json`,
`temp/ruby-m6-radiant-output/test_radiant_layout_baseline_results.json`.
The rebuilt input gate completes **4594/4621**, with the same 27 failures as
M5 and no new/resolved failure, skip or timeout. Logs:
`temp/build-ruby-m6-input-runners.log`, `temp/ruby-m6-input-qualified.log`,
`temp/ruby-m6-input-output/test_summary.json`.
Dimension lint and diff checks pass. The generated CSS inventory is refreshed
and its check passes; only source/test references change. This closes M6's
font-box and spacing scope. No core runtime or formal ruling is changed.

## M7: nested Ruby block-axis envelopes

Priority: P1. CSS Ruby §3.1.2 requires a base container to include the base and
annotation containers of descendant Ruby participating in its inline
formatting context. The saved `nested-ruby-pairing-001` output now matches
15/16 elements and 13/14 text nodes. Its outer `Southeast` reading is 10px too
low; the outer base bounds include the inner Ruby's font box but omit its
annotation level. Evidence: `temp/ruby-m6-nested-pairing-differences.json`.

Extend the shared normalized-box bounds using the existing bounded view walk,
including participating nested Ruby boxes while stopping at independent
formatting contexts and out-of-flow descendants. Preserve each source box's
own font/content geometry and DOM identity; the container envelope is layout
structure (**D5.1.4 / D5.5.1**). Do not add a separate nested-Ruby placement
algorithm or a per-test offset.

Acceptance: inner/outer over and under combinations, multiple nested levels,
hidden inner annotations, retained font/role changes, glyph positions and
source identity. Verify the focused native Ruby controls and raw Ruby suite,
then run the required Radiant gate at a stable boundary. General wrapping,
non-inline containers, overhang and vertical layout remain open families.

### M7 implementation and focused evidence

The shared bounded box walk now has a container-measurement policy. Alignment
and baseline collection retain their existing atomic treatment of nested Ruby;
container bounds descend through inline Ruby structure and include its internal
boxes and direct base/annotation roots. The walk stops at independent formatting
contexts and excludes out-of-flow/undisplayed content. Only the scratch bounds'
block-axis envelope expands; source inline font boxes and horizontal column
allocation do not change. No new retained payload or normalization path is
introduced (**D5.1.4 / D5.5.1**).

`NestedRubyContainersIncludeParticipatingAnnotationLevels` reproduces same-side
overlap before the fix and passes afterward. It covers all four inner/outer
position combinations, three nested levels, nesting inside a reading, an atomic
formatting-context boundary, a larger base font, initial/retained geometry,
collapse/restore, font and display mutations, source identity and painted glyph
baselines. Three compact Ahem lines each reserve 40px for their contiguous
20px base and two 10px readings; adjacent stacks do not overlap. The roomy-line
controls keep their authored 100px spacing and each Ruby inline's own 20px font
box. All eleven focused controls pass: `temp/ruby-m7-focused-final.log`.

The Chromium probe agrees on the position combinations, larger base, nested
readings, font/role mutations and compact Ahem spacing (except the already
recorded collapse behavior and a 5px font cell raster-metric difference).
Probe: `temp/ruby-nested-envelope-browser-probe.js` and `.json`.

The raw suite remains **33/212 full matches, 179 mismatches**, with no new/lost
full match or execution failure. Two block-Ruby partial text scores improve;
`nested-ruby-pairing-001` falls from 15/16 elements and 13/14 text nodes to 1/16
and 2/14. Its annotations now stack without overlap relative to their base,
but reserving the complete physical stack expands the line from 26px to 35px
and moves the base down. The saved Chromium reference reserves 24px in that
CJK/font-fallback case. A fresh browser probe with the harness's Liberation
Serif and Noto faces reproduces the reference's geometry; the Ahem controls
reserve the complete stack. This browser spacing discrepancy remains visible;
there is no CJK/font-specific suppression of the CSS Ruby §3.6 spacing rule.
Evidence: `temp/ruby-nested-envelope-wpt-browser-probe.json`,
`temp/ruby-m7-nested-pairing-first-differences.json`,
`temp/ruby-m7-wpt-first.log`, `temp/ruby-m7-wpt-first-delta.json`.

### M7 qualification

The required Radiant gate finishes with **450/450 native text-query tests**,
**4974 layout full matches, 300 accepted partials and zero regressions**.
The aggregate remains red: eleven previously documented slide teardown cases
fail, while `slide_editor` passes this run. `slide_spelling_blocks` has one
assertion failure under aggregate load; all nine assertions pass in isolation
on the saved unchanged-base executable and in both repeats on the current
executable. This transient assertion failure remains a qualification limit,
without a fixture/harness change or an unrelated spelling repair. Logs:
`temp/ruby-m7-radiant-baseline.log`,
`temp/ruby-m7-radiant-output/test_summary.json`,
`temp/ruby-m7-radiant-output/test_radiant_layout_baseline_results.json`,
`temp/ruby-m7-spelling-head-control.log`,
`temp/ruby-m7-spelling-current-control.log`.

Dimension lint, generated CSS inventory checks and diff checks pass; the
inventory changes only source/test references. The implementation is private
to Ruby layout, with no input/runtime change. This closes M7's nested-envelope
scope; the broader objective remains active.

## M8: non-inline Ruby formatting

Priority: P1. Blockified Ruby (including floated, positioned and grid-item
Ruby) retains its Ruby inner display but `layout_block_inner_content` has no
Ruby dispatch. Its content bypasses the shared normalized formatter. CSS Ruby
§2.1.2 requires a block container with an anonymous inline Ruby containing the
original content, inheriting the non-inline container's formatting values.

Reuse the existing Ruby model and formatter for that anonymous formatting role,
while retaining the source block's width, margins, padding, border and used
position. Keep its source DOM identity and the selected-view ownership rules
(**D5.1.4 / D5.5.1**). Do not add a second column or annotation algorithm.

Acceptance: a simple authored block Ruby, arbitrary-element Ruby, floated and
positioned Ruby, blockified grid item, annotation-only content, paired bases,
padding/border and width preservation, plus retained font/display changes.
Use native geometry/paint controls and the original block-Ruby WPT documents.
General within-base wrapping, vertical Ruby and multicol fragmentation remain
separate families. Verify focused controls and raw suite during the edit loop,
then dimension lint, inventory and the required Radiant gate at the boundary.

The raw suite also includes testharness documents whose browser snapshots have
a reporting UI that native layout deliberately omits. For example,
`line-break-around-ruby-001` has a 605.72px browser `#log` with two report
sections, while the native `#log` is empty. Its six layout rows therefore have
a common vertical origin difference even where their geometry agrees.
`temp/ruby-m7-line-break-around-ruby-001-differences.json` records this capture
limitation; no reporting shim, fixture, reference or tolerance is changed.

### M8 implementation and focused evidence

`layout_block_inner_content` dispatches non-inline Ruby to the existing Ruby
formatter. The source block keeps its principal geometry; scratch normalization
represents its anonymous inline Ruby. Both paths share column resolution,
annotation positioning and final block-axis alignment. The anonymous inline is
finalized while that model is alive, then the ordinary block finalizer owns
used dimensions, overflow and baselines. Annotation-only Ruby contributes an
anonymous base strut without writing the source block's content height.

The grid control exposed a second owning-stage defect: the generic intrinsic
height estimator stacked a base and its annotation as two block siblings,
producing a 136px minimum instead of the 76px natural border-box height.
`layout_ruby_intrinsic_height` now measures with the same formatter. Existing
`LayoutMeasureScope`, full flow capture/replay and a counter checkpoint preserve
selected scalar geometry, text fragments, generated effects and caller state
(**D5.1.4 / D5.5.1 / D5.5.2**). This is an exact flow measurement, without a
second font/column-height estimator. The ordinary intrinsic-height cache owns
the scalar result.

Retained block-to-inline changes also exposed the Ruby publication path
omitting the ending decoration. Its border-box publication now obtains both
decoration edges from the shared inline-edge helper and leaves margins outside
that box. The formatter no longer receives a margin-inclusive starting edge
from its caller.

`NonInlineRubyRetainsItsBlockBoxAndFormatsPairedContent` fails before dispatch
is added and passes afterward. It covers authored and arbitrary-element block
Ruby, float/position/grid blockification, generated base content, annotation-only
content, paired columns, grid stretch, centered/right alignment, border/padding,
painted glyph positions, initial/retained layout, font/display changes and
external margins. Repeated intrinsic queries with different available widths
preserve the selected readings' rectangles and paint positions and the caller's
active line, view and sizing state. The existing nested-Ruby paint checks share
the same single-glyph assertion helper. All twelve focused controls pass:
`temp/ruby-m8-focused-final.log`.

The browser agrees on the non-inline boxes, grid stretch, generated base and
center/right controls: `temp/ruby-non-inline-browser-probe.json`. Its known
annotation-only empty-base and unsupported explicit-base-role behavior remains
different from the CSS model; those results do not replace native spec checks.

The raw suite remains **33/212 full matches, 179 mismatches**, with no new/lost
full match or execution error. Block-Ruby 002 and 005 improve substantially;
005 reaches 95.8%/96.6% element matches in the test/reference documents.
Block-Ruby 003/004 partials and the decorated intrinsic-width case also expose
remaining failures. Scores and all changed partials are retained in
`temp/ruby-m8-wpt-final.log` and `temp/ruby-m8-wpt-final-delta.json`.

### M8 qualification

The required Radiant gate finishes with **451/451 native text-query tests**,
**4974 layout full matches, 300 accepted partials and zero regressions**. The
aggregate remains red on ten of the previously reproduced slide teardown
failures. There are no new failing cases compared with M6; direct-text and
home-ribbon teardown cases pass this run, as does the transient spelling case
observed in M7. Logs: `temp/ruby-m8-radiant-baseline.log`,
`temp/ruby-m8-radiant-output/test_summary.json`,
`temp/ruby-m8-radiant-output/test_radiant_layout_baseline_results.json`.

The freshly rebuilt input gate completes **4594/4621**, with the exact same
27 failures as M6 and no new/resolved failure, skip or timeout. Logs:
`temp/build-ruby-m8-input-runners.log`, `temp/ruby-m8-input-qualified.log`,
`temp/ruby-m8-input-output/test_summary.json`. Dimension lint, inventory
generation/check and diff checks pass; the inventory changes only source/test
references. This closes M8's non-inline formatting scope. The isolated-inline
margin defect below and broader Ruby flow integration remain open.

## M9: isolated inline margins during bidi placement

Priority: P1. The decoration publication correction exposes an existing shared
bidi defect when text precedes a decorated Ruby. `bidi_append_atomic_fragment`
adds external margins for atomic inline boxes, but not isolated inline boxes.
The latter already supply complete border-box widths, and therefore must also
supply their separate margin advances. Without them, placement moves a Ruby
backward across its starting margin and loses its ending margin before the
following text. The same path serves ordinary isolated inlines.

Keep this repair in the shared bidi fragment construction. Acceptance: ordinary
isolated inline and Ruby controls after a text prefix, matching border boxes,
base/glyph positions and following-text advances; decorated/margin first-item
controls and retained changes. Use CSS Writing Modes §2 bidi isolation and
CSS 2.1 §8.3 inline margin-box rules. Preserve source geometry ownership
(**D5.1.4 / D5.5.1**), without Ruby-specific offsets or width inflation.
Verify focused bidi/Ruby controls, the raw Ruby suite and required Radiant
baseline at the stable boundary. Full parallel Ruby wrapping remains open.

### M9 implementation and qualification

The shared bidi atomic-fragment builder now includes external margins for
isolated inline boxes as well as atomic inlines. Complete border-box widths
continue to include padding/border and exclude margins; no Ruby-specific
placement branch or width inflation is added. Isolated fragments reuse the
existing physical source-edge ownership and slice/clone policy for their
starting/ending margins. A contents proxy contributes no margin advance.

`IsolatedInlineMarginsKeepBorderBoxesAndFollowingTextAdvances` reproduces the
same lost advances for Ruby and ordinary isolated inlines before the repair.
It covers positive/negative margins, text prefixes, first-item placement,
atomic/contents controls, RTL paragraphs, initial/retained layout, live margin
changes, source identity and Ruby glyph positions. Border boxes remain 56px
while external advances change. Chromium agrees with all control positions:
`temp/ruby-isolated-margin-browser-probe.json`. The contents check uses its
descendant positions and computed role, since its internal view retains a
descendant union rather than a principal CSS box.

All **35 focused bidi/Ruby controls pass**:
`temp/ruby-m9-focused-final.log`. The raw suite remains **33/212 full matches,
179 mismatches**, without a lost full match or execution error. Decorated
intrinsic-size and block-Ruby 004 partial scores improve, with no worse partial
score. Logs: `temp/ruby-m9-wpt-qualified.log`,
`temp/ruby-m9-wpt-qualified-delta.json`. Wrapped Ruby still has a separate
fragment-layout disagreement, retained in
`temp/ruby-m9-ruby-intrinsic-isize-003-differences.json`.

The required Radiant gate passes **452/452 native text-query tests** and all
layout categories: **4974 full matches, 300 accepted partials, zero regressions**.
Its aggregate remains red on nine of the previously reproduced slide teardown
cases; all belong to the known M6 failure set, including the direct-text and
home-ribbon cases that happened to pass in M8. Logs:
`temp/ruby-m9-radiant-baseline.log`,
`temp/ruby-m9-radiant-output/test_summary.json`,
`temp/ruby-m9-radiant-output/test_radiant_layout_baseline_results.json`.
Dimension lint, inventory generation/check and diff checks pass; only generated
source/test references change in the inventory. This closes M9's margin-advance
scope. No parser, runtime, public measurement API or paint emitter changes in
this milestone; the input qualification recorded under M8 is not claimed as a
fresh M9 input run.

## M10: base-only Ruby inline fragmentation

Priority: P1 prerequisite for parallel annotation wrapping. A minimal Ahem
control with `word-break:break-all`, a text prefix and a decorated Ruby without
readings exposes three owning stages. The generic text-node adapter copies only
min/max widths and omits computed wrap policy and edge-segment metadata, so a
direct-text Ruby base loses its internal opportunities. `span_has_line_filled`
then always probes Ruby's max-content width even when its normalized result
does carry a legal leading-segment opportunity. After base flow wraps, the Ruby formatter treats
the union of several lines as one column, shifts every fragment to the original
starting cursor and subtracts cursors belonging to different lines. Native
ordinary/isolated inline controls occupy 180px; Ruby occupies 240px and moves
its base fragments. Probe: `temp/ruby-fragment-probe.html`,
`temp/ruby-fragment-native-probe.json`,
`temp/ruby-fragment-browser-probe.json`.

Preserve the computed text measurement's full segment protocol through the
generic node adapter, reusing the existing text-line measurement/options path.
Use the normalized leading unbreakable segment for lookahead rather than the
whole Ruby when parallel break opportunities exist. When normalization produces
no annotation levels, there is no parallel column-sizing constraint: retain the
ordinary base-level flow and its per-line cursors instead of realigning the
multi-line union. Preserve normalization/discarding, computed roles, source
identity and the common inline fragment/bidi machinery
(**D5.1.4 / D5.5.1**). This is the degenerate Ruby formatting model, not a
tag-name exception or an alternate column solver.

Acceptance: base-only Ruby and ordinary isolated inline controls at constrained
widths, text prefixes/suffixes, margins/borders/padding, split inline owners,
initial/retained geometry and width changes; unbreakable annotated Ruby keeps
its existing leading-unit constraint. Verify normalized intrinsic prefix data,
source text rectangles and glyph positions. Chromium's ordinary and isolated
controls select different soft breaks in the diagnostic; keep that evidence
visible rather than making a per-browser packing rule. General parallel
annotation fragmentation, overhang and vertical Ruby remain separate families.
Run focused Ruby/bidi checks, the raw suite, lint/inventory and the required
Radiant gate at the stable boundary.

### M10 implementation and focused evidence

The text-node intrinsic adapter now retains the shared line measurement's
computed wrap policy and complete edge-segment result. Three measurement
consumers share one options constructor, preserving selected fonts and the
annotation-only segment-break normalization. Ruby lookahead consumes that
leading-segment protocol with external margins; decoration edges remain in
the intrinsic result. A model without annotation levels keeps ordinary base
flow instead of applying parallel alignment to a multi-line union. Non-inline
Ruby still finishes its anonymous last line, including intrinsic height trials.

`layout_ruby_base_fragments.html` covers direct text, a nested inline and an
arbitrary element with `display:ruby`, widths 90/100px, then retained mutations
to 80/140/90px. The native check compares source rectangle chains, following
advances and all four painted glyphs with isolated inline controls, while
retaining source identity. Min-content is 28px and max-content is 96px for the
decorated breakable item; the annotated nowrap control remains 96px for both.
The original reproducer failed at all three owning stages:
`temp/ruby-m10-reproducer-before.log`. The focused checks pass 36/36:
`temp/ruby-m10-focused-final.log`. Repeated bounded glyph collection is now a
shared test utility rather than another local callback variant.

The raw suite remains **33/212 full matches, 179 mismatches**, with no lost full
match. The decorated intrinsic-size 003 case improves from 63.2% to 71.1% of
elements and from 63.3% to 73.3% of text. Block Ruby 005 also improves. Some
internal-box element ratios and the within-base wrapping case worsen slightly;
those cases still apply the single-column solver to parallel fragments. The
new intrinsic lookahead exposes the latter's earlier legal start without
repairing its subsequent annotation fragmentation. Logs:
`temp/ruby-m10-wpt-final.log`, `temp/ruby-m10-wpt-final-delta.json`,
`temp/ruby-m10-basic-differences.json`.

### M10 qualification

The required Radiant gate passes **453/453 native text-query tests** and
**4974 full layout matches, 300 accepted partials, zero regressions**. Its ten
slide teardown failures all belong to the previously reproduced M6 control
set; there is no new failing name. Logs: `temp/ruby-m10-radiant-baseline.log`,
`temp/ruby-m10-radiant-output/test_summary.json`. After the test-utility
extraction, a freshly rebuilt native runner again passes **453/453**:
`temp/ruby-m10-build-native-final.log`, `temp/ruby-m10-native-qualified.log`.

Freshly rebuilt input runners pass **4594/4621**, retaining exactly the same
27 previously reproduced failures and no skips or timeouts. All CSS runners
pass. Logs: `temp/ruby-m10-build-input-and-native.log`,
`temp/ruby-m10-input-qualified.log`,
`temp/ruby-m10-input-output/test_summary.json`. Dimension lint, inventory
generation/check and diff checks pass; the inventory changes only generated
layout/source and native-test references. This closes the base-only fragment
scope. Parallel annotation fragmentation remains open.

## M11: unbroken parallel Ruby units

Priority: P1 common annotation prerequisite. A 40px container with an 80px
break-all base and a nowrap reading has no legal internal Ruby break under
[CSS Ruby §3.4.2](https://drafts.csswg.org/css-ruby-1/#break-within).
The normalized intrinsic protocol already records this, but ordinary base
flow still splits into two lines before the column solver runs. The resulting
multi-line union becomes a 150px-tall row; Chromium and an ordinary unbroken
inline control occupy one 60px line, overflowing horizontally. A real
`display:block ruby` reproduces the same defect. Probes:
`temp/ruby-unbroken-unit-probe.html`,
`temp/ruby-unbroken-unit-native-probe.json`,
`temp/ruby-unbroken-unit-browser-probe.json`.

Share normalized model measurement between intrinsic and used layout. When
the parallel model has no internal opportunity, constrain soft breaks in its
base flow without changing computed white-space/text-wrap or source boxes.
Use an IFC-scoped, stack-borrowed constraint so independent formatting
contexts retain their own wrap policy (**D5.1.4 / D5.5.1**). Preserve forced
base breaks and the existing annotation-only segment-break normalization.
The enclosing inline's leading fit must consume the same complete-unit width.

Acceptance: direct/nested/explicit bases and arbitrary computed Ruby roles,
inline and non-inline roots, a preceding collapsible separator, initial and
retained widths, source rectangles and painted glyphs; a nested atomic IFC
continues wrapping internally. Intrinsic break metadata and computed styles
remain unchanged by used flow. This milestone covers models without an
internal parallel opportunity; general coordinated fragments within and
between columns remain subsequent work. Budget: one meaningful before/after
native reproducer, focused Ruby/bidi checks during implementation, raw Ruby
suite, lint/inventory and the required Radiant gate at the stable boundary.
Broaden input checks only for new shared consumer changes or unresolved concerns.

### M11 implementation and focused evidence

`ruby_measure_model` now shares normalized measurement between intrinsic and
used layout. Its column storage is reset and reused when transitioning from
intrinsic constraints to used bounds. The base formatter borrows
`LayoutInlineKeepScope` only when the model has no used-layout break. Text
flow, inline lookahead and boundary checks honor that scope within its owning
IFC; independent flow boxes keep their computed policies. The common computed
white-space/text-wrap readers remain independent of this used-flow constraint.
The enclosing inline's unbroken-fit check consumes the same model permission.

CSS min-content metadata alone cannot establish that permission:
[CSS Text 3 §5.4](https://drafts.csswg.org/css-text-3/#overflow-wrap-property)
excludes `overflow-wrap:break-word` opportunities from min-content sizes.
`has_used_content_break` therefore travels beside the minimum's edge protocol
through text and inline-run measurement. Ruby intersects the parallel boxes'
permissions separately for intrinsic sizing and used layout. Emergency
availability reuses the existing scalar-or-grapheme unit helper promoted from
`text_metrics.cpp`; a single combining cluster remains indivisible. Atomic
inline contributions hide their internal opportunities from the outer IFC.
The text-line options also retain computed `text-wrap-mode`, independently of
space preservation, including both wrap/nowrap overrides.

The original native reproducer fails with split source rectangles, shifted
glyphs and a **150px row versus 60px**:
`temp/ruby-m11-reproducer-before.log`. The implementation passes all **84
focused Ruby, bidi, wrapping, grapheme and intrinsic controls**:
`temp/ruby-m11-focused-qualified-final.log`. The new fixture covers direct/nested/explicit
bases, arbitrary roles, a real block Ruby, prefix separators, retained width
changes, glyphs, independent atomic flow and both text-wrap overrides. Its
emergency checks prove an 80px minimum remains 80px while used breaks stay
available when every parallel level allows them; a nowrap reading forbids
that internal split. A normal parent keeps its 40px minimum between two
nowrap children (80px maximum), while an anonymous base made of two ordinary
inline pieces plus a space stays a 100px unit when its reading forbids an
internal break. Both pieces' source rectangles and glyphs match an ordinary
unbroken inline control. These checks qualify break availability, not coordinated
placement of breakable annotation fragments, which remains open.

The raw suite remains **33/212 full matches, 179 mismatches**, with no lost full
match. Three existing whitespace partial scores decline; their comparisons
remain visible in `temp/ruby-m11-wpt-qualified.log` and
`temp/ruby-m11-wpt-qualified-delta.json`. In the intra-level 002 case, ordinary
inline `rb` children form one anonymous base under the current computed roles;
the unbroken parallel reading now keeps that base together. This does not
qualify the test's intended explicit-base wrapping. Trailing-space and general
multi-fragment alignment remain flow work, as do emergency boundaries joining
different source boxes.

### M11 qualification

The required Radiant gate passes **454/454 native text-query tests** and
**4974 full layout matches, 300 accepted partials, zero regressions**. Its ten
slide teardown failures all belong to the previously reproduced M6 control
set. The insert-ribbon case fails again while sidebar-delete happens to pass;
there is no newly failing name against that reproduced set. Logs:
`temp/ruby-m11-radiant-baseline.log`,
`temp/ruby-m11-radiant-output/test_summary.json`.

After adding the grouped-anonymous-base check, the freshly rebuilt focused
runner passes **84/84** again: `temp/ruby-m11-build-input-and-native.log`,
`temp/ruby-m11-focused-qualified-final.log`. Dimension lint, inventory
generation/check and diff checks pass; only generated source/test references
change in the inventory. Fresh input runners pass **4594/4621**, with exactly
the same 27 failures as M10 and no skips or timeouts; every CSS runner passes.
Logs: `temp/ruby-m11-input-qualified.log`,
`temp/ruby-m11-input-output/test_summary.json`. This closes the unbroken-unit
core scope. General paired fragments and source-boundary emergency breaks
remain subsequent flow work; the overall objective remains active.

## M12: line flow between unbroken Ruby segments

Priority: P1 common Japanese mono-Ruby flow. In a 40px row, a 20px base with a
30px reading followed by a second 20px unit needs two lines. The grouped Ruby
currently consumes only 60px of block space and overflows to 50px inline;
the same units in separate Ruby containers, and Chromium's grouped Ruby,
correctly use two 60px lines. The base formatter chooses breaks before
annotation width is reserved, and the later solver puts every segment on one
linear cursor. Probe: `temp/ruby-segment-flow-probe.html`,
`temp/ruby-segment-flow-native-probe.json`,
`temp/ruby-segment-flow-browser-probe.json`.

Plan a flow unit for each segment that has no internal parallel break.
Preserve its source-node window in the scratch model, including out-of-flow
source positions and normalization's discarded nodes. Choose legal boundaries
and reserve the complete unit width before base placement; keep its parallel
levels together, contribute its line metrics before line finalization, and
align each reading with that unit's actual line. Reuse the existing column
solver, spacing, nested-envelope and inline-fragment helpers rather than
creating a second placement algorithm. Preserve borrowed model lifetimes and
selected fragments (**D5.1.4 / D5.5.1**).

Boundary permission must distinguish ordinary minima from used emergency
opportunities across source boxes and use the correct common style owner.
Reuse/promote the existing boundary helpers. A sequence with no legal boundary
stays one unbroken group; never force a break merely because a segment ends.
[CSS Ruby §3.4](https://drafts.csswg.org/css-ruby-1/#line-breaks) requires each
fragment's alignment to be independent after its legal break.

Acceptance: grouped Ruby versus the same units in separate containers at
narrow/wide and retained widths; equal and annotation-expanded units;
direct/nested bases and arbitrary computed roles; explicit level containers;
prefix/suffix boundaries; compact lines with unequal annotation heights and
over/under positions. Compare source rectangles, glyphs, following advances
and source identity. Keep independent IFCs and unbroken groups intact.
Coordinated internal splits within a segment and broader whitespace/vertical
contexts remain later flow work. Budget: one failing native reproducer, focused
Ruby/bidi/intrinsic checks during implementation, raw Ruby comparisons,
lint/inventory and required Radiant qualification at the stable boundary;
fresh input qualification for shared boundary/measurement changes.

### M12 implementation and focused evidence

Normalized segments now retain their original flattened source windows. For a
sequence of internally unbroken segments, the formatter reserves each paired
column width before committing its base, keeps that unit's parallel levels
together, and contributes annotation spacing before the selected line closes.
Ordinary and emergency break groups cache their total and remaining advances
in linear passes; a fitting word uses an ordinary opportunity before the word
instead of an emergency split within it. The shared column solver,
`ruby_place_segment`, annotation positioning and line-spacing contribution
serve both formatting paths. Segments with internal parallel or forced base
breaks retain the existing partial fragmentation path.

A stack-owned selected-model scope exposes only committed segments on the
current line to line-final annotation alignment. Annotation fragments receive
their base's outer line membership, stopping at independent formatting
contexts. The scope unwinds before its scratch model is released, preserving
**D5.1.4 / D5.5.1** ownership. Source DOM parents, text and box associations
remain unchanged across retained width changes.

The intrinsic boundary helper is shared with used flow and resolves the common
source style owner. Used emergency seams preserve grapheme boundaries without
changing CSS min-content widths ([CSS Text §5.4–§5.5](https://drafts.csswg.org/css-text-3/#overflow-wrap-property)).
The existing break-candidate recorder also carries legal closing-inline seams
to following normal text, including the candidate's line metrics. A parallel
keep now suppresses soft `<wbr>` opportunities; forced base breaks remain
forced. Text-edge and adjacent-source scans keep the originating annotation
context, so reading text cannot create or preserve a base separator.

An isolated inline's bidi contribution now uses the current line's fragment
bounds and shifts only that line. Shared inline fragment collection and the
existing current-line shift/source-edge helpers supply these operations;
empty inline anchors move with their chosen line. Published single-column
geometry retains alignment space around atomic bases. `display:contents`
contributes no own decoration, and misparented readings retain their anonymous
Ruby advance in ordinary flow.

`RubyUnbrokenSegmentsUseTheirPairedWidthsAndChosenLines` compares grouped Ruby
with separate-unit controls in 12 initial/retained/narrow/wide cases, including
centered lines, over/under readings, unequal heights, explicit levels, arbitrary
roles, direct text, unbroken words and emergency seams. It checks base/reading
rectangles, paint glyphs, source identities, following advances, outer line
membership and intrinsic sizing. `RubyParallelKeepSuppressesSoftWbrWithoutChangingComputedWrapping`
checks an overflowing complete unit with a soft base break and a nowrap
reading. Browser evidence: `temp/ruby-m12-fixture-browser-qualified.json`.

The first broad qualification found a separator regression in
`TerminalSpacesCollapseBeforeEmptyInlineDecorations`: adjacent-source lookup
entered a reading's separate inline context. Its scope is now anchored at the
originating source. The run was stopped after the native failure; it is not
qualification evidence. The focused old isolate/decorated-empty controls also
caught and resolved missing empty-anchor translation and `display:contents`
decoration in the shared fragment query. Qualification below must use the
corrected build.

The prefix control also exposed the difference between an overhanging painted
column and its consumed advance ([CSS Ruby §5.1](https://drafts.csswg.org/css-ruby-1/#ruby-overhang)).
A paired 30px column starts 5px inside the preceding space while consuming only
25px after that space. A line-local `LayoutInlineAdvance` records the chosen
content advance independently of ink bounds. Values live in `pass_arena`, are
cleared by line reset, and follow current-line translation; they do not borrow
the formatter's shorter-lived model. Existing `Linebox` save/restore preserves
this line state (**D5.1.4 / D5.5.1**). The initial prefix check pins the
browser-observed 35px source origin in addition to comparing equivalent forms.

The corrected native binary passes **456/456** text/query tests; dimension lint
and inventory generation/check pass. Logs: `temp/ruby-m12-native-qualified-final.log`,
`temp/ruby-m12-lint-final.log`, `temp/ruby-m12-inventory-final.log`. Only reference
columns 13/14 change in the generated inventory. The corrected raw Ruby run
remains **33/212** full matches, with no full match lost. Its former
`ruby-whitespace-002-ref` and text-collapse partial losses are resolved.
Logs: `temp/ruby-m12-wpt-qualified-final.log` and
`temp/ruby-m12-wpt-qualified-final-delta.json`.

The still-failing internal-fragment case
`break-within-bases/no-break-opportunity-at-end` has a lower partial score.
Its base formatter splits the base before its reading is available, then the
old global column placement translates already-finalized lines. The former
whole-isolate bidi translation incidentally compensated for part of that
invalid placement; correct current-line translation cannot repair older line
positions. This remains the next coordinated-fragment milestone, not a reason
to move other lines during bidi. It is not claimed as repaired.

A completed aggregate run additionally flagged `wpt-css-text`'s existing
partial `word-space-transform-008`: the WBR guard had incorrectly suppressed
ordinary explicit opportunities in `pre`/`nowrap`. Current Chromium confirms
those opportunities remain active, whereas a parallel Ruby keep suppresses a
base WBR when its reading forbids the split. The guard now queries the shared
physical-flow keep separately from computed wrapping; normal text still uses
both. The native WBR check includes normal/pre/nowrap controls. Probe:
`temp/ruby-wbr-wrap-policy-browser-probe.json`. This corrects the owning policy
without adding fixture/property exceptions or changing baseline scores.
The aggregate with that new policy regression is also not final qualification;
the corrected build must rerun its affected text and aggregate checks.

The block Ruby score review exposed a separate M12 caller error: after
`ruby_finish_block_line`, the context already names the next line. The shared
annotation alignment helper now receives its owning line explicitly; the
block caller captures that line before finalization. The expanded
`NonInlineRubyRetainsItsBlockBoxAndFormatsPairedContent` adds a grid-block Ruby
using normal line-height and checks the annotation envelope and paint baseline
in initial/retained flow. It fails before the repair with an 8px gap:
`temp/ruby-m12-normal-block-before.log`. Existing Ahem/60px-leading cases
retain their coverage. This uses completed fragment ownership rather than a
fresh cursor (**D5.5.1**).

### M12 qualification and wrap-up

The final build passes **87/87** focused checks and **456/456** complete native
text/query checks, including the normal-line-height block regression.
Dimension lint, generated inventory/check and whitespace checks pass. Only the
generated inventory's source-reference columns change. Final native evidence:
`temp/ruby-m12-focused-completed-line.log`, `temp/ruby-m12-wrapup-native.log`,
`temp/ruby-m12-lint-completed-line.log`,
`temp/ruby-m12-inventory-completed-line.log`.

After the completed-line repair, all 16 layout baseline categories again
qualify: **4974 full / 300 partial / 0 regressions**, with no skips.
Fresh input executables pass **4594/4621**, with exactly the same 27 failures
as M11, no skips, and no new failures. Logs:
`temp/ruby-m12-wrapup-build.log`, `temp/ruby-m12-wrapup-layout.log`,
`temp/ruby-m12-wrapup-input.log`,
`temp/ruby-m12-input-wrapup-output/test_summary.json`;
`temp/ruby-m12-wrapup-checks.json` records stage exits. The preceding complete
Radiant aggregate (`temp/ruby-m12-radiant-verified.log` and its output summary)
has exactly the 12 UI failures already reproduced in M6 and no new failures;
that aggregate precedes the final block-line repair. The final native, full
layout baseline and fresh input checks above follow that repair.

The final raw Ruby run remains **33/212**, with no full match gained or lost.
The block-related partial-score changes are restored. The only remaining score
delta against M11 is the already-failing within-base punctuation case described
above. Evidence: `temp/ruby-m12-wrapup-wpt.log` and
`temp/ruby-m12-wrapup-wpt-delta.json`. Browser references, comparison tolerances,
upstream fixtures and qualification thresholds are unchanged.

This closes the unbroken-segment core scope. At the user's wrap-up request,
work stops here; coordinated breaks within a base/reading pair and the broader
Ruby suite remain unfinished. No subsequent feature milestone has started.
The minimal next-case probe is retained only under `temp/`.


## M13: finalize annotation content baselines

P1 prerequisite for coordinated fragment layout: annotation levels currently
return from inline flow without vertically aligning their children. The
existing `ruby-align-001` capture has a zero-height annotation child at -5px
while its 8px reading box starts at 16px. The native font-box fixture also
places a zero-height child 45px above its reading under `line-height:0`.
This is an internal baseline error before Ruby column stacking, independent
of browser differences in the final annotation envelope.

[CSS Ruby §3.1](https://drafts.csswg.org/css-ruby-1/#interlinear-layout)
requires the readings to form an annotation-level inline formatting context;
§3.3 excludes annotation/annotation-container line-height from their own box
geometry. Finalize its selected roots with the shared vertical alignment path
before measuring/placing columns. Base-line callbacks must continue to skip
reading boxes belonging to their separate context. Reuse an explicit active
level scope and retain selected-view/style ownership (**D5.5.1 / D5.1.4**).

Acceptance: inherited, zero and very large annotation leading; zero/tall atomic
children, nested inline children, differing child fonts, computed-role readings,
over/under positions, initial and retained reflow, and the existing text-only
and nested Ruby controls. Verify child baselines using independent ordinary
inline controls and Chromium evidence. Do not replace normative font-box
stacking with browser-specific offsets. Budget: focused native reproducer and
Ruby/inline metrics coverage, raw Ruby scores, dimension lint/inventory, and
one required Radiant aggregate when stable. Internal source-range fragmentation
remains next; no copied/NUL-modified DOM source is introduced.


The baseline regression fails before the change and passes after adding the
shared vertical-alignment phase to the active annotation level. The normal
base-line callback still skips those boxes. Annotation font-box positioning
uses its font content height rather than authored leading, per §3.3.
A placeholder for an empty reading is not a rendered annotation line; only
levels with committed line content enter the finalization phase. This restores
the two dynamic-removal partial scores changed by the initial prototype.

The expanded existing fixture checks baseline-aligned zero/tall atomic
children against their reading's loaded font baseline, including nested and
computed-role readings, unequal child fonts, zero/large leading, over/under,
and initial/retained layout. Empty/decorated-empty controls check that an empty
level adds no line height while a decorated empty reading retains its font
box. A provisional assertion that an undecorated empty reading has zero DOM
height exposed an older independent mismatch: the existing native empty box
retains its font height while Chromium reports zero. That assertion is outside
the baseline-phase acceptance; no existing assertion or browser reference changed.
The empty-level line-height check remains. Evidence: existing empty RT geometry
in the before/after dynamic-removal captures, and
`temp/ruby-m13/font-box-browser-with-empty.json`.


M13 is qualified on main-workspace base `6d4bed9df`. All **474/474** native
text/query tests pass. The complete required Radiant aggregate exits zero:
**9071 passed / 304 partial / 0 failed / 2 skipped** of 9377 checks, including
752 UI checks and all 16 layout baseline categories (**4974 full / 300 partial /
0 regressions**). Dimension lint, generated inventory/check and whitespace
checks pass; inventory changes are test-reference line numbers only.

The raw Ruby suite improves **33 → 36 / 212**: `ruby-align-001`,
`ruby-align-001a`, and `ruby-autohide-003` become full matches. No full match or
partial score decreases; three other partial scores improve. Evidence:
`temp/ruby-m13/{reproducer-before,focused-boundaries-final,radiant}.log`,
`temp/ruby-m13/radiant-output/test_summary.json`,
`temp/ruby-m13/wpt-content-line.log`, `temp/ruby-m13/wpt-delta.json`, and
`temp/ruby-m13/qualification-result.json`. Source hashes stay unchanged through
the gate. The goal remains active with 176 Ruby mismatches; coordinated source
fragments and other recorded limits are not claimed as implemented.


## M14: preserve column allocations through zero-area bounds

P1 shared geometry invariant: a 30px reading paired with a zero-size atomic
base loses its Ruby container's allocated width during bounds recomputation.
The current native probe reports Ruby width 0px and reading width 30px;
Chromium reports 30px for both. The zero-area early return in
`compute_span_bounding_box` skips the existing column-geometry application
used by its other exit paths. [CSS Ruby §3.1.1](https://drafts.csswg.org/css-ruby-1/#interlinear-inline)
sizes each column by its widest content, independent of its base's ink area.

Reuse `layout_apply_ruby_column_geometry` at the missing exit, preserving the
shared selected geometry contract (**D5.5.1 / D5.1.4**). Acceptance: explicit
and anonymous zero-area bases, zero-area readings, explicit level containers,
following text advance, ordinary zero-area controls, initial/retained reflow
and live atomic-width changes. Check used and intrinsic widths and retain DOM
source identity. Do not change the separate zero-height base-envelope policy.
Budget: one failing native reproducer, focused Ruby/bidi/intrinsic controls,
raw Ruby score comparison, lint/inventory and the required Radiant gate after
this invariant is stable.


Implementation separates the existing natural/content bounds calculation from
one shared column-allocation step. Empty, zero-area and collapsed-content
returns now all reach that step; existing helper calls are consolidated rather
than copied into additional branches. The native reproducer fails before the
repair; all **88** focused Ruby/bidi/wrapping/intrinsic checks pass after it.
Used/intrinsic widths, source identity and following advances survive retained
layout and 60px → 0px → 20px atomic-width mutations.

The browser controls use atomic following text to avoid its optional 5px
end overhang from changing the consumed Ruby advance. These horizontal column
checks do not qualify the separate vertical envelope differences. Saved M13
and current captures of the identical fixture show three zero-area containers
changing from width 0px to 30px, without changing their block extents.
Evidence: `temp/ruby-m14/{columns-before,columns-after,columns-browser-atomic}.json`
and `temp/ruby-m14/{reproducer-before,focused-final}.log`.

The structured raw-suite run remains **36/212** with no full match lost.
`ruby-align-space-around-ref` improves **42.9% → 57.1%** element matches with
100% text retained. No partial score decreases. Evidence:
`temp/ruby-m14/wpt-qualified.log` and `temp/ruby-m14/wpt-delta.json`.
Dimension lint, inventory generation/check and whitespace checks pass; only
reference columns 13/14 change in the inventory.


M14 is qualified on local base `8a7b76f8b`. The complete required Radiant gate
passes: **9072 passed / 304 partial / 0 failed / 2 skipped** of 9378 checks,
including **475/475** text/query checks and **752/752** UI checks. All 16 layout
baseline categories retain **4974 full / 300 partial / 0 regressions**.
Source inputs remain unchanged through qualification. Evidence:
`temp/ruby-m14/radiant.log`, `temp/ruby-m14/radiant-output/test_summary.json`,
and `temp/ruby-m14/qualification-result.json`.

A separate controlled-prefix capture also verifies the same 30px allocation
at x=40px. Atomic text on both sides excludes optional overhang; native and
browser geometry agree. Captures: `temp/ruby-m14/columns-prefix-{native,browser}.json`.
The goal remains active with **176 Ruby mismatches**. Next priority is
coordinated within-base/reading fragments; source-range design findings are
retained in `temp/ruby-m14/next-fragment-plan.json`. Browser references,
upstream fixtures, thresholds and baselines remain unchanged.


## M15: coordinated text fragments within a base/reading pair

P1 common Japanese paragraph flow. `break-within-bases/no-break-opportunity-at-end`
currently wraps the base before its reading is available, then moves already
finalized lines during global column placement. CSS Ruby §3.4/§3.4.2 requires
opportunities inside all parallel boxes and independent alignment of each
chosen fragment; use live line availability and shared tail lookahead so a
following nonbreaking punctuation run stays with the final fragment.

Introduce bounded original-source text flow with append-only selected
TextRects, and collect measured opportunities through the existing intrinsic
scanner and normalizer. Reuse the column solver, placement, line metrics and
selected-model callbacks. Shared helpers retain source indices, whitespace,
clusters and text transformation; no copied/NUL-modified DOM source is used.
Preserve selected snapshots and borrowed scope lifetimes (**D5.5.1 /
D5.1.4**). The first formatter capability is one inline horizontal LTR segment
with a direct text run in each single-column parallel box, collapsing whitespace
and ordinary interior opportunities. Preserved whitespace, mixed/atomic or forced
content, nested ruby/independent formatting contexts, source floats/positioned
children, generated children, decorated units, block ruby, multiple columns/segments,
vertical/RTL or first-line-styled flow, conditional
hyphens and `overflow-wrap: break-word` contexts retain their existing paths.
This is one flow milestone, not a claim that the remaining Ruby family is done.

Acceptance: the Japanese punctuation case against independently split controls,
wide/narrow and retained flow, different base/reading lengths, nowrap controls,
unchanged source identities and byte ranges, and glyph/range geometry. Budget:
focused source-range and Ruby/bidi/whitespace/intrinsic checks during the edit
loop, raw Ruby score comparison, lint/inventory and required Radiant
qualification on stable production inputs; broaden only for affected consumers.

`LayoutTextSliceScope` now supplies original-source byte intervals to the shared
text scanner. Continuations append rectangles and retain the source node and
indices. The existing intrinsic scanner collects measured ordinary opportunities;
its normalizer optionally maps processed byte boundaries back to source bytes.
Paint and layout share source-aware word-start handling. No source strings are
copied or temporarily terminated.

The Ruby formatter selects approximately proportional cuts using the live line
availability, lays out both sides, and applies the existing column solver before
closing the base line. Shared boundary/tail lookahead reserves a forbidden
following run. Collapsed separators are trimmed in every selected parallel
fragment before alignment, retaining their source ownership. Selected-line
bounds and shifts exclude rectangles on completed lines; allocated advances live
on each rectangle rather than in a single whole-box column offset.

A scalar selected-view flag on the Ruby root lets the final line callback rebuild
and select the relevant line. Flow snapshots capture that flag, while prefix
plans and borrowed source scopes remain in scratch/stack storage
(**D5.5.1 / D5.1.4**).

M15's inline plain-text milestone is implemented. The original
`no-break-opportunity-at-end` case now matches the browser. Native controls cover
source identity/byte intervals, range and painted glyph geometry, retained
wide/narrow reflow, three successive lines and repeated leading/interior/trailing
collapsed separators. Independent browser captures agree on 88 element geometry
coordinates/dimensions. Unsupported formatting protocols retain their prior flow;
Ruby support remains partial.

Qualified on unchanged production inputs:

- Raw Ruby: **37/212 full matches**, up from 36; **175 mismatches** remain.
  No lost full matches or partial-score changes.
- Required Radiant gate: **9,380 total**, **9,074 passed**, **304 partial**,
  **0 failed**, **2 skipped**. Native text/query **477/477**, UI **752/752**;
  layout **4,974 full + 300 partial**, **0 regressions**.
- Dimension lint, diff checks and CSS inventory checks pass. Inventory remains
  421 registered names/IDs; only source/reference columns changed.
- Ancillary module-boundary validation still rejects six deferred imports
  (`view_get_client_matrix`, `doc_state_request_repaint`,
  `view_geometry_block_viewport_origin`,
  `editing_geometry_text_control_for_each_selection_rect`,
  `dom_boundary_from_source_pos`, `radiant_dom_m4b_src_get`). Strict validation
  DSOs link. The associated source files are unchanged by M15; the allowlist is
  unchanged.
- A fresh full input build stops at `test_input_pdf_gtest`: its local static
  `read_binary_file` redeclares the external `lib/file.h` function under
  `-fms-extensions`, producing a duplicate symbol with `lib/file.c`. Those files
  are unchanged by M15. No fresh full input pass is claimed.

Evidence: `temp/ruby-m15/qualification-result.json`, `source-inputs.json`,
`radiant-stable.log`, `radiant-stable-output/test_summary.json`, `wpt-stable.log`,
`browser-comparison.json`, `boundary-final.log` and `build-input.log` under the
same task directory. `lambda-qualified.exe` retains the tested CLI. Earlier
interrupted qualification logs are not the aggregate evidence above.

The goal remains active. Next core priority is coordinated text fragments across
multiple simple segments, reusing between-base group/boundary policy and the
selected-line protocol. The finite next plan is retained in
`temp/ruby-m15/next-fragment-plan.json`. Browser references, upstream WPT fixtures,
thresholds and baseline floors remain unchanged.


## M16: coordinated breaks across inline text runs

P1: the failing `break-within-bases/basic` and `nowrap` documents contain several
ordinary inline text runs in one base/reading pair. Ahem loads with the expected
50px advances, ruling out the font/asset hypothesis. The base wraps before the
reading is available, and whole-box placement subsequently moves completed
lines. Extend M15's source-backed fragments across those inline sources before
extending multiple Ruby segments; this follows the observed failures rather
than the earlier tentative segment order.

Keep ordinary break selection and source offsets in the shared text scanner.
Compose its plans with the existing common-owner inline boundary policy, and
flow only the selected source intervals through the existing Ruby level-child
hook. Reuse selected-line bounds, alignment, column placement and line metrics.
Clear retained source views once before rebuilding selected fragments; never
reparent DOM nodes or concatenate copied text for layout. Scratch plans and
borrowed scopes preserve **D5.5.1 / D5.1.4**. CSS Ruby §3.4.2 permits an
interior split only when every parallel box permits it, including seams between
nowrap child spans whose common owner permits wrapping.

Acceptance: normal child spans with a cut inside a later source; nowrap child
spans with coordinated seam breaks; three lines with wider readings; retained
wide/narrow flow, original source parents/identities, byte intervals, glyph and
range geometry; the original M15 punctuation case; and the imported basic/nowrap
families. Verification budget: focused native controls and minimal browser
captures in the edit loop, raw Ruby delta and relevant wrapping/whitespace/bidi
neighbors, then one required Radiant gate on stable inputs plus lint/inventory.
Multiple Ruby segments, mixed/atomic/decorated/generated content, conditional
breaks and preserved-space protocols remain separate work; do not mask failures
or claim the complete suite is supported.

M16 implements composed opportunity plans for plain inline text leaves within
one parallel box. The existing scanner supplies normalized-to-source offsets,
leading separators and terminal advances; the common-owner boundary helper
supplies seams. Intrinsic sizing and used fragment selection share that plan,
so duplicate span-edge spaces collapse with the surviving source's font.
Selected paths flow through the existing level-child hook; unselected sources
stay absent from the current line. Retained views reset once before emission,
and original DOM parents, text storage and byte intervals remain intact.
Break elements still require the full-flow protocol: annotation `<br>` produces
a separator that is absent from a plain text-leaf plan.

Two shared causes also needed repair. Inherited `overflow-wrap` and `word-break`
now resolve independently through the existing declaration-aware helper,
including CSS-wide and substituted values. Ruby lookahead stops once its first
parallel opportunity fits, rather than treating nowrap descendants as one
unbroken sequence and probing into the following suffix. Tail fitting starts
from the live Ruby container while selected descendant views are not yet built.

Six focused checks pass, including the previous M15 cases and annotation break
normalization. The complete text/query gate passes **480/480**. Independent
Chromium captures match **504** row/source-rectangle coordinates for the new
fixtures. Native controls also verify initial/retained flow, wide/narrow CSSOM
changes, mixed source fonts, nowrap seams, glyph positions and character ranges.
Evidence: `temp/ruby-m16/focused-5.log`, `browser-comparison.json`, and the native
and browser `*-final.json` captures.

The unchanged raw WPT comparison remains **37/212** full matches; no full match
is lost. `nowrap` element matches improve **47.1% → 58.8%**. `basic` and
`basic-ref` text matches decrease **5.6% → 0%**: the initial prefix now shares
the correctly split base line, exposing the existing 25px first-line leading
shift. In the ordinary `basic` paragraph all horizontal cuts match the browser,
but its height is 150px versus 125px. Multi-column placement is also incomplete.
These documents remain failed; the milestone does not claim whole-document
conformance. Evidence: `temp/ruby-m16/{wpt-3.log,delta-3.json,basic-final.json}`.

Next priority is the shared Ruby/line-spacing metric owner under CSS Ruby §3.6,
with baseline and block-extents checked before extending multi-segment or
multi-column fragmentation. The finite plan is
`temp/ruby-m16/next-milestone.json`. References, upstream WPT documents,
comparison thresholds and baseline floors remain unchanged. The goal stays
active with 175 mismatches.

M16 is qualified on base `c3405c2a3`. The required Radiant gate passes:
**9077 passed / 304 partial / 0 failed / 2 skipped** of 9383 checks, including
**480/480** text/query and **752/752** UI checks. Layout baselines retain
**4974 full / 300 partial / 0 regressions**. Dimension lint, inventory check
and whitespace checks pass; only inventory reference columns 14/15 change.
Frozen production/test inputs remain unchanged through qualification.
Evidence: `temp/ruby-m16/radiant.log`,
`temp/ruby-m16/radiant-output/test_summary.json`, `source-inputs.json`, and
`qualification-result.json` in the same task directory.

The fresh module-boundary build links the strict DSOs, then rejects the same
six pre-existing deferred imports recorded by M15 (140 current imports,
165-entry baseline). No boundary allowlist changes are included. The unrelated
input/PDF duplicate-symbol build limit from M15 was not rerun or changed.
See `temp/ruby-m16/boundary.log` and `qualification-result.json`; neither
ancillary gate is claimed as passing.

## M17: Ruby annotations use available block-start space

P1: after M16 fixes the horizontal cuts in `break-within-bases/basic`, the
ordinary first paragraph is 150px tall versus Chromium's 125px; its first base
line is shifted down by the 25px reading height. Trace `ruby_contribute_line_metrics`,
generic baseline alignment and line advancement. CSS Ruby §3.6 separates
ordinary base alignment from additional spacing needed to keep repeated Ruby
lines apart, and permits annotations outside their line box. Preserve selected
view/style ownership and stack/scratch lifetimes (**D5.5.1 / D5.1.4**).

Acceptance: minimal Ahem over/under Ruby lines with preceding text, three-line
spacing, plain neighboring lines, ample leading, and initial/retained/live
line-height changes; compare baseline and block extents with independent browser
captures. Recheck the original ordinary/indented WPT paragraphs. Multi-column
fragmentation and multi-segment text splitting stay separate work. Budget:
focused native/browser geometry during diagnosis, affected Ruby/line-height
neighbors and raw Ruby delta, then one required Radiant gate on stable inputs
and dimension lint/inventory. Do not encode first-line offsets or fixture guards.

Minimal browser controls narrowed the cause to available block-start space,
not fragmentation itself. With no margin/padding, an over-annotation reserves
leading normally; a 20px top margin or padding can host the same 10px reading
without raising its base. The original WPT's 50px collapsed paragraph margin
similarly hosts its 25px reading. [Chromium's June 2026 annotation-space change](https://chromium.googlesource.com/external/github.com/web-platform-tests/wpt/+/4a010dd92dac7b0cf8220edde084718403b67a5a)
confirms that policy; [CSS Ruby §3.6](https://drafts.csswg.org/css-ruby-1/#line-height) permits annotations to overflow line boxes.
Carry the available space in the transient block context, initialized by block
placement from padding and resolved adjoining margins. Borders and clipping
bound access to outside margins. Consume the space only for the first formatted
line's over-leading; retain the ordinary repeated-line metrics otherwise.
Evidence: `temp/ruby-m17/spacing-browser-3.json`,
`basic-browser-live.json`, and the failing `reproducer-before.log`.


M17's horizontal block-start-space path is implemented. The regression covers
ordinary over/under and ample-leading lines, coordinated source fragments,
positive/negative collapsed margins, live line-height changes, nested adjoining
margins, padding, border/overflow limits and independent inline-block/flow-root
contexts. All **51** Ruby/leading/margin neighbors pass. Independent browser
captures match **860** minimal-fixture coordinates. The ordinary and indented
paragraphs of the original `basic` WPT match all **56** paragraph/text coordinates;
its multi-column paragraph remains incorrect. Evidence:
`temp/ruby-m17/neighbors-1.log`, `browser-comparison.json`,
`basic-paragraph-comparison.json`, and `spacing-browser-4.json`.

Raw WPT results improve **37 → 51/212** full matches, with **14** new matches
and no full match lost. Both `nowrap` documents now fully match. `basic` improves
to 78.9% element / 75% span / 72.2% text matches; `basic-ref` improves to
83.3% / 75% / 72.2%. Three partial scores decrease: `block-ruby-005`,
`pseudo-first-line` and `ruby-float-handling-001`. The latter captures still
show unsupported annotation-float placement; the first-line case still places
its reading above the first line despite the `::first-line` under-position rule.
Do not treat those documents as passing. Evidence:
`temp/ruby-m17/{wpt-2.log,delta-2.json,pseudo-after.json,floats-after.json}`.
No browser reference, upstream WPT document, comparator threshold or baseline
floor is changed. Vertical annotation-space transfer, block-end padding space,
multi-column fragmentation and remaining conditional styling/float behavior
remain partial. Required aggregate qualification is recorded below.


M17 is qualified on base `0d8c749dc`. The required Radiant gate reports
**9077 passed / 305 partial / 0 failed / 2 skipped** of 9384 checks, including
**481/481** text/query and **752/752** UI checks. Layout baseline floors pass
with **4973 full / 301 partial / 0 regressions**. One CSS Text case,
`letter-spacing-212`, changes from full to partial: its saved reference expects
30px Ruby lines while current Chromium and this implementation both use 20px
lines after borrowing collapsed margin space. A focused predecessor comparison
isolates that document; all **44** relevant current-browser element coordinates
match. The saved reference remains unchanged. Evidence:
`temp/ruby-m17/{text-ruby-delta.json,letter-spacing-browser-comparison.json}`.

Dimension lint, inventory and whitespace checks pass. The 421-row inventory
changes only reference columns 14/15. Frozen source/test inputs remain unchanged
through qualification. The fresh strict module DSOs build, then boundary
validation rejects the same six pre-existing deferred imports (140 current,
165-entry baseline); no allowlist change is included. The unrelated input/PDF
symbol build failure from M15 was not rerun or changed. Aggregate and boundary
evidence: `temp/ruby-m17/radiant.log`,
`temp/ruby-m17/radiant-output/test_summary.json`, `boundary.log`,
`source-inputs.json`, and `qualification-result.json` in the same task directory.

The goal remains active with **161 Ruby mismatches**. Next priority is paired
Ruby projection through CSS columns, starting with the remaining middle
paragraph of the original `basic` WPT. The source-line/annotation ownership
findings and finite acceptance plan are in `temp/ruby-m17/next-milestone.json`.

## M18: completed outer lines own column projection

P1: the remaining middle paragraph of `break-within-bases/basic` counts every
base text rectangle as a separate line during column distribution, and leaves
readings at their original positions. CSS Ruby §3.4 keeps annotations paired
with their bases; CSS Break §4.1 breaks outer inline flow between line boxes.
Column projection must consume completed line geometry rather than infer it
from the top edges of glyph runs or annotation-level content.

Capture completed outer line boxes in a borrowed stack scope while the multicol
formats its narrow first pass. Nested formatting contexts cannot append to the
outer scope. Reuse source line membership and the generic selected-line shift
to project all base/readings rectangles once. Keep this transient data out of
retained views (**D5.5.1 / D5.1.4**). Share existing fragmentation/bounds
helpers and computed Ruby role checks; do not introduce tag-specific traversal.

Acceptance: original basic/basic-ref, multiple text runs on one line, a source
split across columns, CSS display Ruby roles, an unsplit neighboring Ruby, and
initial/retained plus column-count/width mutations with unchanged source parents,
byte intervals, glyph and range geometry. Begin horizontal inline-only column
flow; mixed block-flow, vertical/RTL and independent fragmentation protocols
remain separately tracked. Budget: focused native/browser controls, Ruby and
multicol neighbors, unchanged-reference Ruby delta, then one stable required
Radiant gate, lint/inventory and boundary validation for the new borrowed scope.


The original `basic` and `basic-ref` documents now fully match. Capture is
scoped to the outer IFC during the narrow formatting pass; nested contexts
cannot become outer lines, and records do not escape into retained views.
Column planning uses those records' actual start/extent instead of counting
source rectangles or estimating Ruby leading from glyph tops. The existing
selected-line shift projects all parallel text and atomic content together.
The recorded line list removes the old 512-rectangle truncation for this path.
When a fragment cannot hold the requested orphan lines, the break policy uses
CSS Break §4.4's relaxation rather than forcing a whole paragraph to overflow.

Six focused source/spacing/column checks and 66 Ruby/multicol neighbors pass.
The raw Ruby suite improves **51 → 53/212**, gaining `basic` and `basic-ref`,
with no lost full match or partial-score change. Independent minimal-fixture
captures match 424 coordinates. Evidence: `temp/ruby-m18/focused-2.log`,
`neighbors-1.log`, `wpt-1.log`, `delta-1.json`, and `browser-comparison.json`.

The neighboring column baseline exposed a separate cursor-frame requirement:
`multicol-nested-006` keeps BR cursors in local inline coordinates while text
moves to later columns. Current Chromium confirms the saved reference.
The generic fragment shift now lets its column caller retain that paragraph
frame: its first-column inline origin is zero for LTR, and the rightmost column
for RTL. A live `getclientrects-001` capture confirms that RTL leading BR remains
at the paragraph's right edge. Normal inline shifts apply one translation to
all content. No baseline/reference change is included. The neighbor gate is
rerun after this shared correction.

M18 is qualified on main-workspace base `2c42c6514`. The final raw comparison
retains **53/212 full matches**, **159 mismatches**, and no partial-score
regression. The required Radiant gate passes **9,078 passed / 305 partial /
0 failed / 2 skipped** of 9,385 checks, including **482/482** native text/query
and **752/752** UI checks. Layout baselines retain **4,973 full / 301 partial /
0 regressions**; the multicol category retains **334 full / 28 partial**.
The source hashes and candidate CLI remain unchanged through qualification.
Dimension lint, whitespace checks and the generated CSS inventory check pass;
the inventory retains 421 names/IDs with changes only in reference columns
14/15. Evidence: `temp/ruby-m18/radiant.log`,
`radiant-output/test_summary.json`, `source-inputs.json`, `neighbors-3.log`,
`wpt-2.log`, `delta-2.json`, `browser-comparison.json`, and
`qualification-result.json` in the same task directory.

Fresh module-boundary validation links the strict DSOs, then rejects the same
six pre-existing deferred imports recorded by M15–M17 (140 current imports,
165-entry baseline). The allowlist remains unchanged. The unrelated input/PDF
duplicate-symbol build limit from M15 is unchanged and was not rerun.
See `temp/ruby-m18/boundary.log`; neither ancillary gate is claimed as passing.

The goal remains active. Coordinated fragments across multiple Ruby segments,
mixed/atomic and preserved-space source protocols, and vertical/RTL Ruby flow
remain open. The next finite investigation is retained in
`temp/ruby-m18/next-milestone.json`. Browser references, upstream WPT documents,
comparison thresholds and baseline floors remain unchanged.

## M19: shared inline seams retain Unicode opportunities

P1 prerequisite found while investigating multi-segment flow: the imported
`ruby-line-breaking-001` puts seven source boxes on its second overflowing line,
where current Chromium ends that line after `に、`. The same boundary mechanism
is used by ordinary source spans. The text-node preflight recognizes only
ID-to-ID adjacency, missing legal breaks after closing punctuation and at mixed
Latin/ideographic seams. CSS Ruby §3.4.1 uses ordinary inline base boundaries;
CSS Text §5/§5.5 requires Unicode opportunities across those source boundaries.

Repair the shared preflight with the existing Unicode seam helper and common
source-owner policy. Do not add Ruby/tag-specific packing or change source DOM,
selected-view ownership (**D5.1.4 / D5.5.1**) or browser references.
Multi-segment parallel placement remains the next independent flow protocol.

Acceptance: the original punctuation document; split ordinary and base-only
Ruby sources versus unsplit text; closing/opening punctuation and mixed Latin/
ideographic seams; nowrap, keep-all and a nowrap common owner with normal
children; initial/retained flow and wide/narrow mutations, source identities
and glyph geometry. Budget: prove the focused native failure, shared wrapping/
Ruby neighbors and live browser geometry, raw Ruby delta, then one stable
required Radiant gate and lint/inventory. General parallel-segment wrapping
and independent intrinsic-size disagreements remain open.

The focused test fails before the seam repair: the split punctuation row uses
240px instead of the unsplit control's 360px. Reusing the common-owner Unicode
helper repairs all its source glyph positions. The original Ruby shape also
contains an empty misparented reading: the existing contribution path adds its
inherited leading despite having no annotation line. Reuse the existing empty
strut classifier to exclude that absent annotation-line contribution, consistent
with CSS Ruby §3.3. Keep nonempty and decorated annotation behavior unchanged.

The original WPT additionally disables kerning. Its preflight incorrectly reads
the kerning pair's previous codepoint, which is conditional on kerning and can
be cleared by a font change. Read the existing unconditional text-character
state instead; combined text publishes its outer edge there too. The focused
fixture now disables kerning initially and mutates it with the row width, so
the original trigger is covered. No new retained payload or scratch ownership
is introduced.

The 42 focused Ruby/wrapping/punctuation checks pass. The raw suite retains
**53/212 full matches** and improves 12 partial documents, with no lost full
match or partial-score decrease. `ruby-line-breaking-001` improves from
33.3% to **100% text** and 23.5% to **88.2% elements**; its empty RTC/RT element
boxes remain different from the browser, so this is not a whole-document pass.
Dynamic insertion/removal cases also gain correct line contributions from the
empty-strut classification. Evidence: `temp/ruby-m19/neighbors-2.log`,
`wpt-1.log` and `delta-1.json`.

The eight comparable fixture rows and their controls match **276** live-browser
coordinates for row sizes and source text rectangles relative to their row.
The common-owner control intentionally requires 60px while Chromium uses
120px: CSS Text §5.5 assigns the seam's white-space to the nearest common
ancestor, which is nowrap here. Keep this normative assertion and the browser
capture separate; neither references nor tolerances change. Empty annotation
element boxes are outside those source-coordinate checks. Chromium computes
the misparented RT as inline at the parent's font size; HTML §15.3.4 specifies
the RT ruby-text UA role, which remains the engine's computed role.
Evidence: `temp/ruby-m19/browser-comparison.json`,
`seams-{browser,native}-final.json`,
[CSS Text §5.5](https://www.w3.org/TR/css-text-3/#line-break-details),
and [HTML phrasing defaults](https://html.spec.whatwg.org/multipage/rendering.html#phrasing-content-3).

The first aggregate exposes two new Text baseline regressions,
`trailing-ideographic-space-013/014`: an emergency seam before U+3000 bypasses
its required hanging placement. Share the existing line-end space policy
between preflight and glyph overflow/accumulation, so CSS Text §4.1.3 hanging
still precedes overflow-wrap. Add both emergency modes to the existing mixed
hanging-space regression without altering those upstream documents or floors.
The aggregate also has four UI child exits with code 137 and no machine result,
while another worktree runs UI tests concurrently; their attribution remains
pending isolated replay. Neither this failed aggregate nor that concurrency
observation proves successful qualification.

The corrected 013/014 documents fully match their unchanged references on both
the saved M18 CLI and the new candidate. All 43 focused checks pass, including
the added native full-width hanging character Range controls. The complete
Text category returns to **894 full / 86 partial / 0 regressions**. The final
review keeps preserved ASCII/native-whitespace handling separate from the
shared ideographic-space predicate, preserving its existing policy.

All four UI fixtures pass three isolated repetitions on each of the saved M18
and corrected M19 binaries with four jobs. This does not attribute the earlier
code-137 exits or turn the first aggregate green. Retain that aggregate and
those controlled replays separately, and run the required aggregate again on
the final frozen inputs after the hanging-space correction. Evidence:
`temp/ruby-m19/space-probe.log`, `neighbors-4.log`, `text-probe-2.log`,
`ui-{base,candidate}-{1,2,3}.{log,json,status}`, and `ui-control-inputs.json`.

M19 is qualified on main-workspace base `52c1ff264`. The fresh required Radiant
aggregate passes **9,079 passed / 305 partial / 0 failed / 2 skipped** of 9,386
checks, including **483/483** native text/query and **752/752** UI checks.
Layout baselines retain **4,973 full / 301 partial / 0 regressions**, including
the corrected Text category. Final production/test hashes and the candidate
CLI remain unchanged through this aggregate. Dimension lint, whitespace and
inventory checks pass; the inventory retains 421 names/IDs and changes only
reference columns 14/15. Final Ruby results retain **53 full / 159 mismatches**
with 12 partial documents improved and no score regression.

Evidence: `temp/ruby-m19/radiant-stable.log`,
`radiant-stable-output/test_summary.json`, `source-inputs-final.json`,
`neighbors-final.log`, `wpt-final.log`, `delta-final.json`,
`space-probe-final.log`, `browser-comparison.json` and
`qualification-result.json`. The earlier failed aggregate remains in
`radiant.log` and `radiant-output/`; it is not the final qualification.
No module API or ownership layout changes in M19, so boundary validation was
not repeated. M18's six deferred-import violations and M15's unrelated
input/PDF build limit remain documented; no fresh pass of either is claimed.

The goal remains active. A fresh three-segment probe still shifts the long
base's already-completed fragment and leaves its reading unsplit. The next
flow milestone is anchored to that failure in
`temp/ruby-m19/next-milestone.json`, reusing common emission and break-group
policy. References, upstream documents, tolerances and baseline floors remain
unchanged.

## M20: coordinated fragments share flow with neighboring segments

P1 common annotated-paragraph flow. The verified three-segment probe formats
the long base before the parallel reading, then moves its already completed
rectangles as a whole. Source identity is intact, but the first base fragment
starts at 40px instead of 20px and the reading remains on the first line.
The selected-source formatter accepts only one segment with interior breaks
in every level, while the whole-unit formatter rejects a model containing
any such break. Mixed models therefore lose the chosen-line protocol.

Prepare applicability before emitting sources. Compose breakable text pairs
with indivisible neighbors, sharing the existing column, annotation-baseline,
placement and line-contribution stages instead of adding another formatter
copy. Reuse base seam policy and linear cached break groups, including the
first legal paired prefix and any forbidden following tail. CSS Ruby §3.4.1
and §3.4.2 require paired levels and independent alignment of each fragment.
Plans and normalized boxes remain scratch-owned; selected outputs and borrowed
callbacks retain **D5.5.1 / D5.1.4**.

Acceptance: original short/long/short failure, unequal-width neighbor readings,
ordinary Japanese seams and forbidden Latin seams/tails; initial/retained and
wide/narrow flow; original source parents, data, glyph and character-range
geometry against independent explicitly split controls. Begin plain horizontal
LTR inline one-column segments. Mixed/atomic/generated/decorated, conditional
or preserved-space protocols, block Ruby and vertical/RTL flow remain separate.
Budget: focused native reproducer/browser controls and existing Ruby/source
neighbors, unchanged-reference raw Ruby delta, then one stable required Radiant
gate and dimension lint/inventory; boundary validation only for API/ownership
changes. The 159 remaining raw mismatches are not an accepted baseline.

The formatter now prepares every participating text level before clearing any
selected output. One loop commits eligible fragments and indivisible neighbors;
the existing whole-unit and selected-source paths share column resolution,
baseline placement and line contribution. Cached forbidden groups stop at the
first legal paired prefix, so a final piece reserves its following tail without
rescanning the whole model. Unsupported models still use their existing flow
protocol before any source is emitted.

The Latin control exposed a second shared defect: isolate-edge trimming read
raw source bytes after CSS Text §4.1.3 had already suppressed the fragment's
separator. Alignment first allocated 40px correctly, then a later isolate trim
removed another 10px. Both the trim and Ruby Range edge resolver now use the
existing painted-source interval. Suppressed reading separators share the
visible end's allocated column edge; original source lengths and parents stay
intact. Temporary trace logging was removed.

Focused verification passes all 33 selected Ruby/isolate/whitespace neighbors,
including initial/retained and wide/narrow paint and per-character Range checks.
The five actual/control row pairs match Chromium on all 356 checked coordinates
(0px maximum delta). The unchanged-reference imported suite remains **53/212
full matches**, with no partial-score changes or regressions. These imported
documents do not exercise the selected mixed-segment case; this milestone
repairs the independently reproduced common flow without claiming a WPT gain.
The selected-source path retains M15's deferred overhang scope.

The stable required Radiant gate passes: **9387 checks; 9080 passed, 305 partial,
0 failed, 2 skipped**. Native text/layout passes 484/484 and UI 752/752. Layout
retains **4973 full / 301 partial / 0 regressions**; CSS Text retains **894 full /
86 partial / 0 regressions**. Dimension lint, diff and generated-inventory checks
pass; the inventory still has 421 names/IDs, with changes only in reference
columns 14/15. All six frozen source/test inputs and the qualified CLI hash
remain unchanged. No module API, import or ownership placement changed, so the
previous boundary audit was not repeated. Qualification:
`temp/ruby-m20/qualification-result.json`.

The M20 core is complete; the goal remains active. The next investigation is
an existing RTL atomic-reading defect in `ruby-bidi-003-ref`: its text acquires
an x coordinate of `-FLT_MAX`. The same explicit-font probe reproduces this
with both qualified M19 and M20, while ordinary text has matching advances.
Trace the independent annotation line's unbounded edge and its RTL/atomic
placement before modifying the owning stage; do not clamp the output. The
finite diagnostic plan and controls are retained in
`temp/ruby-m20/next-milestone.json`. References, upstream fixtures, comparison
tolerances and baseline floors remain unchanged.

## M21: finite coordinates for independent RTL Ruby content

P1 shared placement defect. `ruby-bidi-003-ref` and an explicit-font control
publish an atomic reading at `-FLT_MAX`, with the base losing its right-side
placement. Both the qualified M19 and M20 executables reproduce this. Ordinary
text in the explicit ProbeSerif control agrees with Chromium on advance, so
the separate default-font disagreement is not evidence for this cause.

Trace source flow, the independent annotation line, bidi placement and column
translation to locate the first invalid coordinate before editing the owning
algorithm. The current annotation line uses an unbounded right edge; verify
which consumer treats that edge as a finite origin. Reuse existing measurement
and coordinate-frame services. Do not clamp the final coordinates or substitute
fixture offsets. CSS Ruby §2.1.1 / §3.1 / §3.5 retain independent annotation
contexts and paired columns. Scratch and selected-view ownership remain
**D5.5.1 / D5.1.4**.

Acceptance: the imported reference and horizontal LTR/RTL ordinary, direct-text
and inline-block base/reading controls; initial/retained and direction/width
mutations; finite right alignment, source identities, paint and character Range
geometry. Begin the shared atomic-reading placement path; defer independent
default-font metrics, vertical flow and optional overhang refinements.
Budget: focused failing native/browser controls, relevant bidi/Ruby neighbors
and unchanged-reference Ruby scores, then one stable required Radiant gate
plus dimension lint/inventory. Run boundary validation for actual module API,
import or ownership changes. The raw Ruby failures remain open.

The trace confirms two ownership errors. Atomic RTL placement uses the
annotation's `FLT_MAX` edge as a finite alignment origin, losing its width to
float precision. Column translation then moves both the atomic box and its
local text. The annotation line now uses its measured column frame and an
explicit keep scope for the selected parallel interval. Whole-flow translation
shares the fragment shifter, preserves inline font boxes and fragment unions,
and stops at independent atomic coordinate frames. Single-line shifts retain
their previous selection and bounds-recomputation behavior.

Qualification exposed a related UA-style prerequisite: atomic reading children
inherited the paragraph's leading. The shared HTML default table now supplies
`rt` with local `normal` leading, also serialized into secondary-view UA CSS.
This is a browser-compatible UA policy following the annotation-local leading
intent of CSS Ruby Appendix A.1; its sample value `1` is informative. Explicit
author leading, inheritance, font shorthand and resets still take precedence.
`all:initial` now materializes initial normal leading so a descendant cannot
fall through its parent to an older ancestor. No view-specific property copy
or source mutation is introduced (**D5.5.1 / D5.1.4**).

The earlier forced-break regression's atomic reading now expects one 20px line
of normal Ahem leading, replacing its previous 100px inherited paragraph line.
Its width/source assertions remain strict. CSS Ruby §2.2 step 7 still suppresses
annotation segment breaks inside independent descendants; Chromium's two-line
40px result for that authored control is recorded without copying it.

All 66 focused Ruby/UA/bidi/fragmentation neighbors pass, including source,
paint and per-character Range checks through retained direction/width edits.
The raw suite reaches **55/212 full matches**: `ruby-bidi-003-ref` and
`ruby-text-combine-upright-002-ref` become full matches, with none lost. Four
other partial documents improve. `ruby-align-space-around-ref` text drops from
100% to 50%: the old invalid local translation canceled an existing empty
zero-font-base anchor mismatch. Atomic height and local text origin now agree
with the ordinary-box control, but the parent annotation remains at 104px
instead of 88px in the first example. That separate parent-anchor mismatch
stays open; the raw failure and unchanged reference retain it. Evidence:
`temp/ruby-m21/geometry-trace-1.log`, `geometry-trace-2.log`,
`space-ref-native-ua.json`, `space-ref-browser.json`, and `delta-ua-2.json`.

The explicit-font browser comparison covers 160 row/source coordinates. All
but one agree exactly: Chromium leaves a 10px block-axis gap for the mixed
direct-base/atomic-reading RTL row, while native controls keep the stacked
containers adjacent under CSS Ruby §3.1.2. The difference remains visible in
`temp/ruby-m21/browser-comparison.json`. Zero-leading atomic boxes agree on
local text origins; that check does not claim their parent anchors agree.

The stable required Radiant gate passes: **9389 checks; 9082 passed, 305 partial,
0 failed, 2 skipped**. Native text/layout passes 486/486 and UI 752/752. Layout
retains **4973 full / 301 partial / 0 regressions**; CSS Text retains **894 full /
86 partial / 0 regressions**. Dimension lint, diff and generated-inventory checks
pass; all 421 names/IDs remain, with changes only in reference columns 13–15.
All eight frozen source/test inputs and the qualified CLI hash remain unchanged,
so the stable raw Ruby run applies to this qualified candidate without replay.
Qualification: `temp/ruby-m21/qualification-result.json`.

The strict module DSOs link; the boundary checker rejects the same six deferred
imports recorded by M18, with no additions or allowlist edits. That audit remains
a qualification limit, not a passing gate. The unrelated M15 input/PDF build
limit was not rerun. Evidence: `temp/ruby-m21/boundary-comparison.json` and
`boundary.log`.

M21's coordinate-ownership core is complete; the goal remains active with 157
raw Ruby mismatches. The next diagnostic milestone verifies an embedded CJK
Ruby min-content discrepancy against current Chromium and explicit-font controls
before assigning its owning stage. That common shrink-to-fit flow precedes the
rare empty-zero-font parent-anchor tail. The saved comparison and finite plan
are in `temp/ruby-m21/intrinsic-embedding-saved-comparison.json` and
`next-milestone.json`. References, upstream fixtures, comparison tolerances and
baseline floors remain unchanged.

## M22: paired flow across columns in a shared segment

The planned intrinsic investigation confirms the saved 18px/34px discrepancy
in current Chromium. Explicit-font controls isolate it to min-content sizing:
at a fixed one-character width, Chromium wraps the same embedded base-only
Ruby without overflow, exactly like native flow. Native retains the smaller
minimum allowed by those opportunities; do not inflate widths to reproduce
the browser's inconsistent intrinsic result. Evidence:
`temp/ruby-m22/{intrinsic-original-browser,intrinsic-probe-browser,fixed-width-browser}.json`.

P1 shared pairing defect: the coordinated source formatter rejects segments
with multiple columns. Its fallback emits all base sources before annotation
placement, allowing bases to wrap independently from their readings. Extend
the existing formatter with scratch-owned per-column units, preserving the
normalized model for intrinsic measurement and source parents/data under
**D5.5.1 / D5.1.4**. CSS Ruby §3.4 requires paired levels to fragment
together; §3.4.1 retains the base text's real seam opportunities.

Acceptance: complete non-spanning columns with text breaks or indivisible
readings, anonymous/explicit level containers, multiple annotation levels and
ordinary neighbors; compare source paint and character Range geometry with
independently segmented controls through initial/retained and wide/narrow
reflow. Begin horizontal LTR text flow. Spanning/missing columns, generated or
decorated sources, vertical/RTL and forced-break protocols remain separate.
Budget: failing focused controls, existing Ruby/intrinsic/fragment neighbors,
unchanged-reference raw Ruby delta, then one stable required Radiant gate and
dimension lint/inventory. No module API/import change is planned.

The formatter now prepares complete, non-spanning columns as scratch-owned
flow units and uses its existing fragment-selection and placement loop. Each
unit borrows only its own source range; source identities, parents and text
remain intact. Shared annotation-container baseline alignment excludes already
placed sibling columns. Fully collapsed units emit no line or placement and
cannot translate the shared container of earlier visible readings (CSS Ruby
§2.4). The trace isolates an unwanted 80px translation before the fix:
`temp/ruby-m22/hidden-translation-stages.log`.

Independent browser controls exposed a related selected-interval defect. The
leading probe correctly chose 40px at x=40 in a 90px line, but wrapper pre-wrap
and the text scanner's nowrap restart still made their own decisions. A selected
`AA ` interval temporarily advanced 60px before its trailing separator was
trimmed. Both paths now respect the existing IFC-scoped keep constraint, so the
formatter's chosen interval stays together; independent atomic contexts retain
their own wrapping. Evidence: `temp/ruby-m22/{leading-stages,emission-stages,kept-overflow-stages}.log`.
Temporary trace logging was removed.

All 100 Ruby/intrinsic/bidi/fragmentation neighbors pass. The regressions compare
paint, every character Range, source ownership and min/max-content through
initial/retained and wide/narrow flow, including multiple levels, collapsed
readings and a fitting ordinary prefix. The supported independently segmented
browser controls agree on all 86 checked coordinates, with 0px maximum delta
under the harness's font policy. Chromium rejects `ruby-base`,
`ruby-base-container` and `ruby-text-container`, so explicit-level role behavior
is verified natively rather than claimed as a whole-fixture browser match.
The unchanged-reference raw suite remains **55/212 full matches**, with no full
or partial score changes.

The first stable Radiant gate passed **9390 checks; 9083 passed, 305 partial,
0 failed, 2 skipped**, including 487/487 native text/layout and 752/752 UI.
Layout retains 4973 full / 301 partial and CSS Text 894 full / 86 partial, both
with zero baseline regressions. However, an adversarial check added after that
gate exposed a regression: breakable columns with 10px and 30px reading fonts
no longer share their original annotation-level baseline. The smaller reading
moves 4px; the qualified M21 binary and an equivalent unwrapped control retain
the common baseline. That first qualification does not cover the correction.

`RubySharedColumnLevelsKeepCommonBaselinesAcrossUnequalFonts` reproduced failures
for unequal reading fonts and a crossed tall-base/tall-reading envelope. CSS Ruby
§3.1 requires readings within one level to share an inline formatting context.
Flow units now retain that original level and finalize its current-line baseline,
stacking and contribution together. Existing baseline and placement stages are
shared by ordinary and coordinated flow. Only the current line's fragment
rectangles participate; a wrapped smaller reading cannot inherit the preceding
line's larger font metrics. Line cursors and break opportunities remain owned by
the selected columns. The source links stay scratch-owned under
**D5.5.1 / D5.1.4**. Evidence: `temp/ruby-m22/{shared-baseline-reproducer.log,
shared-baseline-breakable-before.json,shared-baseline-breakable-candidate.json,
qualification-run1.json}`.

The corrected wide and wrapped controls pass through retained reflow. Ordinary
browser inline controls independently confirm all 24 relative baseline/font-box
coordinates, with 0px maximum delta, without relying on unsupported Ruby display
roles. Evidence: `temp/ruby-m22/{neighbors-helper-final.log,
ordinary-baseline-comparison.json,browser-control-comparison-shared-final.json}`.

The final stable required Radiant gate passes **9391 checks; 9084 passed,
305 partial, 0 failed, 2 skipped**, including 488/488 native text/layout and
752/752 UI. Layout retains 4973 full / 301 partial and CSS Text 894 full /
86 partial, with zero baseline regressions. Dimension lint, diff and generated
inventory checks pass; all 421 names/IDs remain, with changes only in reference
columns 14–15. The seven frozen source/test inputs and CLI hash remain unchanged.
The final raw Ruby run stays **55/212 full matches**, with no full or partial
score changes relative to M21. Evidence:
`temp/ruby-m22/{qualification-result.json,radiant-shared.log,delta-shared-final.json}`.

M22's complete-column core is qualified. Mixed atomic/text composition is the
next diagnostic milestone; its static applicability gap still needs a dynamic
reproducer before implementation. Spanning/missing columns and vertical/RTL
source fragmentation remain open. No module API/import or ownership placement
changed, so the M21 boundary audit's six deferred imports remain recorded rather
than rerun. The unrelated M15 input/PDF build limit was not rerun. The full goal
remains active with 157 raw Ruby mismatches; references, upstream fixtures,
comparison tolerances and baseline floors remain unchanged.

## M23: mixed atomic and breakable text units

Four before-build controls reproduce lost pairing when an atomic base or
reading precedes or follows a breakable text pair: native rows are 150px rather
than the 120px shared by Chromium and independently segmented native controls.
The reading stays on one line while its base wraps. Changing only the atomic
neighbor's display selects the failing fallback. Evidence:
`temp/ruby-m23/{mixed-atomic-pairs.html,mixed-atomic-comparison.json}`.

The text formatter requires text-leaf plans in every segment; the whole-unit
formatter requires every segment to lack interior paired opportunities. Their
applicability gap sends this ordinary composition to the all-bases-first
fallback. CSS Ruby §3.4 requires paired fragments to stay together and §3.4.1
preserves real base-text seams. Atomic descendants retain their own formatting
context under CSS Display §2.6–§2.7.

P1 outcome: prepare whole and text units before source reset, then select and
emit both through the existing coordinated loop and shared placement stages.
Reuse the ordinary level walker and unbroken-unit predicate; do not add a third
formatter or force the whole group onto a fresh line. Plans stay scratch-owned
and source identities/parents/data remain under **D5.5.1 / D5.1.4**.

Acceptance covers atomic prefix/suffix bases and readings, independent internal
atomic wrapping, a fitting ordinary prefix, paint and every character Range,
and initial/retained plus wide/narrow reflow. Existing shared-column and seam
neighbors must remain strict. Spanning/missing columns and vertical/RTL source
fragmentation stay open. Verification budget: failing native/browser controls,
focused neighbors and raw Ruby delta, then one stable required Radiant gate,
dimension lint and inventory.

Whole units and text fragments now use one selection/emission loop. The
existing unbroken-unit predicate determines whether a source without a text
plan can participate; a real unsupported interior opportunity still rejects
preparation before any source reset. Ordinary level walking, keep scopes,
break-group caching and final placement remain shared. Selected-line envelopes
now include atomic leaf boxes in their parent line's frame, while their local
descendants remain independent. The first native run exposed that missing
envelope after pairing was repaired; no coordinate offsets were added.

All 101 focused Ruby/intrinsic/fragment/bidi neighbors pass, including strict
paint, every character Range, source identities and internal atomic wrapping
through retained wide/narrow flow. The forbidden Latin seam probe matches
Chromium on all 84 coordinates. The broader explicit-font browser comparison
checks 500 coordinates: two reading positions differ by 20px. Native keeps
the reading adjacent to its corresponding 20px base; Chromium leaves the same
20px gap even in the independently segmented control beside a tall atomic
base. Native retains CSS Ruby §3.1.2 adjacency, and the browser discrepancy
stays visible. Evidence: `temp/ruby-m23/{reproducer.log,focused-flow-2.log,
neighbors-flow-1.log,browser-comparison-flow-2.json,browser-gap-analysis.json,
forbidden-comparison.json}`. A final native cross-check also pairs an atomic
column with fragmentable text inside a shared segment: all 29 source/row
coordinates agree with independently segmented controls, including internal
atomic wrapping (`shared-atomic-column-comparison.json`).

The stable required Radiant gate passes **9392 checks; 9085 passed, 305 partial,
0 failed, 2 skipped**, including 489/489 native text/layout and 752/752 UI.
Layout retains 4973 full / 301 partial and CSS Text 894 full / 86 partial, with
zero baseline regressions. Dimension lint, diff and generated inventory checks
pass; all 421 names/IDs remain, with changes only in reference columns 14–15.
All four frozen source/test inputs and the qualified CLI hash remain unchanged.
Raw Ruby stays **55/212 full matches**, with no full or partial score changes.
Evidence: `temp/ruby-m23/{qualification-result.json,radiant.log,delta-flow-2.json}`.
No module API/import or ownership placement changed; the M21 boundary and M15
unrelated input/PDF limits remain recorded without redundant reruns.

The mixed whole/text core is qualified. The next diagnostic starts from the
imported `collapse-trailing-whitespace`: the saved native `n ` rectangle is
0px rather than 20px, while its reading retains a 40px column rather than 20px.
Following text agrees with the browser. Verify the first trimming/allocation
disagreement with fresh source controls before changing its owning stage;
`temp/ruby-m23/next-milestone.json` records that finite plan. The full goal stays
active with 157 raw mismatches. References, upstream fixtures, tolerances and
baseline floors remain unchanged.

## M24: line-owned trailing spaces and completed Ruby columns

P1, completed with the boundary-check limit below. The imported
`collapse-trailing-whitespace` gave `n ` a 0px native rectangle rather than
Chromium's 20px, while its reading retained an earlier 40px allocation. Wide
ordinary isolates and Ruby also lost a valid internal space. Explicit-font
captures with the qualified M23 binary reproduce the defect; forced breaks and
NBSP distinguish the affected paths.

Debugger evidence isolates the first incorrect write: the line formatter
correctly trims 40px to 20px, then `trim_isolated_inline_text_edge` removes
another 20px. That post-line pass also trims spaces away from line edges. It is
removed; CSS Text **§4.1.2 Phase II** owns line-edge removal, and CSS Ruby §2.5
keeps base-level whitespace in that common processing context. The initial
native fixture omitted the harness's `result` wrapper and stopped before
assertions; that load failure is excluded from verification.

Late trimming also reconciles already allocated columns. A scratch-owned
normalized model snapshots their current-line allocation before the source
trim. Existing alignment additions are removed, then the existing measurement,
column solver and placement stages allocate the surviving content. The owner
reports the actual consumed advance to the line formatter: a wider reading can
absorb the removed base space without shortening the column. Old-line geometry,
source identities/parents/data and atomic local frames retain their ownership
(**D5.5.1 / D5.1.4**). No source re-emission or retained scratch pointer is
introduced. This core covers horizontal LTR flow and undecorated internal Ruby
levels; nested Ruby, decorated internal boxes and other axes retain their
existing paths pending independent work.

The dominant-reading control exposed a separate range boundary: Ruby end
padding belongs to the last surviving character, while a consumed source space
maps to the allocated column end with zero width. The existing suffix scanner
is shared by explicit paint suppression and that query boundary. Consuming a
space's advance does not remove its logical bytes. An intermediate candidate
unconditionally suppressed soft-wrap separators in exports, causing seven
strict paged-media failures; it was rejected. Restoring the existing export
policy while sharing the suffix calculation repairs those regressions.

Acceptance covers ordinary isolates, soft/forced breaks, internal spaces and
NBSP; a dominant reading preserving line consumption; character ranges, visible
glyph positions and original source identity through retained wide/narrow
reflow. All **148 focused neighbors** and **504 paged-media tests** pass. The
seven controls agree with Chromium on **198 coordinates, 0px maximum delta**.
The final capture has the identical complete layout tree as that browser
comparison. Dimension lint and the 421-name inventory check pass; only inventory
source/test reference columns change, with no coverage claims changed.

The final required Radiant aggregate passes: **9,086 passed, 305 partial,
2 skipped, 0 failed / 9,393 checks**, including **490 native text-query** and
**752 UI automation** checks. Nine frozen inputs and the saved candidate CLI
remain unchanged after the gate. Evidence and exact qualification inputs:
`temp/ruby-m24/{source-inputs.json,qualification-result.json,
neighbors-export-contract.log,paged-export-contract.log,
radiant-qualified-candidate.log}`.

The unchanged-reference Ruby suite remains **55/212 full matches**, with none
gained or lost. Twenty-five partial documents change. The original whitespace
case improves from **71.4% to 100% text** and **77.8% to 88.9% elements**. Its
remaining mismatch is the auto-hidden `hon` annotation: native excludes its
layout/serialized rectangle, while Chromium retains a 60×10px `rt` rectangle.
All other source and element rectangles agree; hidden-annotation CSSOM exposure
remains unresolved.

`ruby-bidi-002` text improves from 29.7% to 31.6%, while its element report falls
from 9.1% to 7.7%. The actual harness at its 5.5px tolerance finds the same two
geometric matches before/after. Reported matches change from 5/55 to 4/52 because
three forgiven whitespace/type mismatches become two. The lower raw percentage
stays visible; explicit Ruby-role/tree differences remain open. Fresh final
captures of this and the original whitespace document retain the identical
complete layout trees used by these audits. Evidence:
`temp/ruby-m24/{delta-qualified-candidate.json,remaining-original-difference.json,
bidi-percentage-explanation.json,raw-capture-transfer.json,
browser-comparison-qualified-candidate.json}`.

The strict boundary DSOs link. The checker rejects the same six recorded
deferred imports as M21, with no additions or allowlist changes (140 current /
165 baseline imports). This remains a qualification limit. Evidence:
`temp/ruby-m24/boundary-export-contract-comparison.json`.

The goal remains active with 157 raw mismatches. Next is the imported
`ruby-with-floats-003`: saved captures place the base/under-reading 50px too far
left beside stacked floats while vertical coordinates agree. Verify the line's
occupied exclusion band and source interval selection before changing code;
under/over Ruby and ordinary tall-inline controls must distinguish the cause.
The finite diagnosis plan is `temp/ruby-m24/next-milestone.json`.

## M25: whole-Ruby float bands before source selection

P1, qualified with the recorded boundary-check limit. Fresh captures of
`ruby-with-floats-003` reproduce the 50px horizontal error with the qualified
M24 binary: the base and under-reading begin at 58px rather than Chromium's
108px. Float geometry and vertical Ruby coordinates agree. Read-only debugger
breakpoints show ordinary queries using an 18px band, then Ruby increasing the
line requirement to 26px without another query at that height. The second,
wider float intersects the grown line. Under/over Ahem controls reproduce the
same cause, while an ordinary tall inline-block already avoids that float.

[CSS 2.2 §9.5](https://www.w3.org/TR/CSS22/visuren.html#floats) defines float
adjacency through the line's vertical extent; [CSS Ruby §3.6](https://drafts.csswg.org/css-ruby-1/#line-height)
requires additional leading when annotations exceed the specified line-height.
A line now retains its selected float query height independently of final line
advance. Nested wrappers cannot replace a taller selected band with their
smaller strut; a line reset and independent annotation IFC clear the band.

Before emitting a complete Ruby run without an internal used/forced break,
the formatter reuses the existing scoped height measurement. Its assigned BFC
isolates float placement, the existing counter checkpoint rolls back generated
effects, and selected fragments restore under **D5.5.1 / D5.1.4**. The shared
float service updates the band and shifts already committed preceding content.
The existing traversal can include enclosing non-atomic inlines, preserving
atomic descendants' local frames. Existing boundary/lookahead and float-Y
search services choose a legal break or clearance before actual source emission.
The original CSSOM sources are neither reparented nor re-emitted to retry a line.

Core scope is horizontal LTR whole Ruby runs. Internally split Ruby needs a
band measured for each selected source interval; it retains its existing path.
Vertical/RTL Ruby and shape-outside remain separate. No formal ruling changes.

The regression covers under/over annotations, a tall-inline control, fitting
and wrapping prefixes, adjacent unbreakable Ruby, a nowrap Ruby with a legal
outer boundary, nested prefixes, clearance, and a generated counter. Initial,
retained and width-mutation checks pin source identity, character rectangles,
visible glyph positions, float geometry and a counter value of 1. All **214**
affected neighbors pass. Three browser control states agree on all **924**
element/source coordinates with 0px maximum delta; the qualified M24 binary
differs on 64 coordinates in the initial state. Evidence:
`temp/ruby-m25/{float-metrics.log,browser-comparison-3.json,
browser-comparison-before-3.json,neighbors-band-3.log,source-inputs.json}`.

The frozen raw suite reaches **56/212 full matches**: `ruby-with-floats-003`
newly passes, no full match is lost, and no partial score changes. Dimension
lint and the 421-name inventory check pass; only source/test reference columns
change. Strict boundary DSOs link, but the checker rejects the same six recorded
deferred imports as M24 (140 current / 165 baseline), with no additions or
allowlist changes. The required Radiant aggregate passes: **9,087 passed, 305 partial, 2 skipped,
0 failed / 9,394 checks**, including **491 native text-query**, **504 paged-media**
and **752 UI automation** checks. Layout retains 4,973 full / 301 partial and
CSS Text 894 full / 86 partial, with no baseline regressions. All seven frozen
inputs and the qualified CLI hash remain unchanged after the gate. Evidence:
`temp/ruby-m25/{wpt-final.log,delta-final.json,lint.log,boundary-comparison.json,
radiant.log,qualification-result.json}`. The goal remains active with 156 raw
mismatches. Whole-Ruby float composition is qualified; per-selected-fragment
float bands remain open.

The next diagnosis extracts the three relative-positioning behaviors asserted by
`position-relative.html` into causal native/browser controls, separating them
from its generated test-report UI before assigning a root cause. A probe of
`ruby-overhang:none` did not demonstrate the suspected layout violation: its
direct/inherited geometry agrees with Chromium, and current CSS Ruby §5.1
aliases `none` to `spaces`; `auto` overhang amount remains UA-defined. No patch
is made from that older-spec hypothesis. Evidence and next plan:
`temp/ruby-m25/{overhang-none-comparison.json,next-milestone.json}`.

## M26: relative offsets survive Ruby column and line placement

P1, qualified. The three causal
behaviors asserted by imported `position-relative.html` are checked separately
from its test-report UI. Ruby and ordinary ancestor motion already work, but
column/late annotation placement cancels the reading's own `left`/`top`. The
relative-descendant walk also enters atomic local content, translating glyphs
again. Fresh explicit-font controls and completed read-only debugger callbacks
prove these owners; the first trace stops on an optimized-out variable and is
excluded. Evidence: `temp/ruby-m26/{relative-comparison-before.json,
relative-trace-2.log}`.

[CSS Position §3.3](https://www.w3.org/TR/css-position-3/#relative-positioning)
keeps relative movement separate from normal-flow sizing. Ruby now derives its
column and annotation-level constraints from normal-flow rectangles while
publishing the corresponding visual offsets. The existing applied inline-Y
accumulator is generalized to a scoped offset pair, shared by Ruby and generic
inline bounds. Ordinary ancestor offsets stay in the shared Ruby frame; only
internal offsets are removed from constraints. The shared descendant walk stops
at independent atomic frames.

An atomic base exposes a second stage dependency: declared offsets can still be
deferred, so they cannot be subtracted as though already applied. PositionProp
records both applied components. Fresh inline/atomic placement resets them;
repeated vertical alignment retains the already shifted X while rebuilding Y.
The generic inline-bounds path reads those facts too, converting source-axis
facts after vertical publication. Full flow results already copy PositionProp
by value. Scalar measurement scopes now preserve both applied components beside
the restored geometry (**D5.5.1 / D5.1.4**). No formal ruling changes.

The strict regression covers root/ancestor/annotation accumulation, an atomic
reading and a relatively positioned atomic base, unaffected following siblings,
negative/reset offsets, original source identity, per-character Range and visible
glyph positions through initial/retained CSSOM edits. Glyph captures use their
documented local origin; document-coordinate assertions add the resolved text
frame origin. A real percentage-inset trial changes the containing dimensions,
then verifies restoration of the original position and column bounds.

All five rows agree with Chromium on **432 element/source coordinates** across
initial, accumulated and negative states, with 0px maximum delta. The qualified
M25 build differs on 15 coordinates in the shifted state, up to 100px. All **154
affected neighboring tests** pass after the scalar-snapshot completion, including
the focused restoration regression. All **492 native text-query tests** also pass
in the final aggregate.
Evidence:
`temp/ruby-m26/{browser-comparison-final.json,browser-comparison-qualified-before.json,
neighbors-final.log,focused-relative-final.log}`.

The raw Ruby suite remains **56/212 full matches**, with none gained or lost.
`position-relative` improves from **66.7% to 100% text** and **33.3% to 50%
elements**, with no other score changes. Its source container, Ruby, reading and
all text rectangles now agree exactly. The remaining element mismatch is the
browser's generated 642.67px report panel and its effect on document dimensions;
no reporting shim or reference change conceals it. Optional default overhang
in an earlier unequal-width control stays separate from the exact equal-width
controls. Evidence: `temp/ruby-m26/{wpt-qualified-candidate.log,delta-qualified-candidate.json,
original-remaining-difference.json}`.

The required Radiant aggregate passes: **9,088 passed, 305 partial, 2 skipped,
0 failed / 9,395 checks**, including **504 paged-media** and **752 UI automation**
checks. Layout retains 4,973 full / 301 partial matches. Dimension lint and the
421-name inventory check pass; only source/test reference columns change.
Strict boundary DSOs link, but the checker rejects the same six recorded
deferred imports as M25, with no new import or allowlist change. All eleven
frozen source inputs and the qualified CLI hash remain unchanged after the
gate. Evidence: `temp/ruby-m26/{source-inputs.json,radiant.log,
qualification-result.json,boundary-comparison.json,lint-final.log}`.

The goal remains active with 156 raw mismatches. The next finite milestone
addresses block-axis annotation margins: explicit-font over/under controls
show that an 11px separating margin is ignored while padding and borders agree
with Chromium; repeated lines advance 30px instead of 50px. CSS Ruby §3.1.2
requires margin-box level envelopes. Hidden-annotation CSSOM exposure stays
deferred: Chromium's collapse probe retains layout effects contrary to §2.4,
so its geometry alone cannot justify a repair. Diagnosis and acceptance cases:
`temp/ruby-m26/{margin-comparison-before.json,margin-multiline-browser.json,
next-milestone.json}`.

## M27: block-axis margin envelopes for interlinear levels

P1, qualified. Imported
`ruby-annotation-with-margin` and `interlinear-block-margin-box` expose an
ordinary reading/base separation defect. Explicit-font over/under controls
reproduce an ignored 11px separating margin while padding/border controls
agree. With 9px/11px outer margins, successive 20px base lines advance only
30px instead of 50px. The qualified M26 binary differs from Chromium on 48
coordinates in the strict fixture. Evidence:
`temp/ruby-m26/{margin-comparison-before.json,margin-multiline-browser.json}`
and `temp/ruby-m27/{focused-before.log,browser-comparison-before.json}`.

[CSS Ruby §3.1.2](https://drafts.csswg.org/css-ruby-1/#interlinear-block) sizes
base/annotation containers around their units' margin boxes. The shared
normal-flow bounds adapter now includes block-axis margins for computed
ruby-base/ruby-text roles, using the existing line-relative boundary-edge
mapping. Column width and published source border boxes retain their existing
owners; level stacking and line-leading contribution consume the corrected
envelope. No tag exception, new storage, module API or formal ruling is added
(**D5.5.1 / D5.1.4**, **D9.4.3–D9.4.4**).

The strict regression checks two successive lines for over/under readings,
plain and padding/border decorations, following atomic tails, source identity
and first/last character rectangles. Initial, retained, zero-margin and changed
margin states pass. Three browser states agree on all **588 element/source
coordinates**, with 0px maximum delta. The first capture attempt used external
normal-priority overrides that lost to the document stylesheet; recaptures
explicitly give both engines the same override precedence. The native live
CSSOM regression does not need that capture adapter. Evidence:
`temp/ruby-m27/{focused-margin.log,browser-comparison.json,plan.json}`.

All **182 affected neighboring tests** pass. The frozen raw suite reaches
**57/212 full matches**, gaining `interlinear-block-margin-box` with no lost
match. `ruby-annotation-with-margin` improves from 0% to 48.4% elements and
44.4% text; no other partial score changes. Dimension lint and the 421-name
inventory check pass, with only source/test reference columns changed. No
module API/import changes require a new boundary audit; the recorded M26
six-import checker limitation is not claimed resolved. Evidence:
`temp/ruby-m27/{neighbors.log,wpt-final.log,delta-final.json,lint.log,
inventory-check.log,source-inputs.json}`.

The required Radiant aggregate passes: **9,089 passed, 305 partial, 2 skipped,
0 failed / 9,396 checks**, including **493 native text-query**, **504 paged-media**
and **752 UI automation** checks. Layout retains 4,973 full / 301 partial
matches. All four frozen source inputs and the qualified CLI hash remain
unchanged after the gate. Evidence:
`temp/ruby-m27/{radiant.log,qualification-result.json}`.

The goal remains active with 155 raw mismatches. The next finite milestone
addresses inline-axis annotation margins. Fresh left/right/asymmetric controls
show lost column width and reading offsets; 5px/15px margins contribute 80px
instead of 100px to a minimum, and 90px instead of 110px to a maximum with a
10px tail. A padding-only control already agrees with Chromium and can reuse
the existing source-range/glyph comparison helper. Investigate both normalized
intrinsic outer contributions and the conversion from column margin-box
allocations to published border boxes before editing. Evidence and acceptance:
`temp/ruby-m27/{inline-margin-comparison.json,inline-margin-intrinsic-comparison.json,
inline-margin-control-comparison.json,next-milestone.json}`.

## M28: inline margin contributions and source border-box publication

P1, qualified. The
remaining horizontal geometry in imported `ruby-annotation-with-margin` loses
reading start/end margins from column sizing and placement. Fresh asymmetric
controls also show 80px/90px parent min/max contributions where 100px/110px
are required. Ordinary inline content in an anonymous base exposes the same
owner. The qualified M27 binary differs on 40 of 396 initial element/source
coordinates, up to 20px. Evidence: `temp/ruby-m28/{focused-before-base.log,
browser-comparison-before.json}`.

[CSS Ruby §3.1.1](https://drafts.csswg.org/css-ruby-1/#interlinear-inline) and
[CSS Sizing §2.2](https://www.w3.org/TR/css-sizing-3/#intrinsic-contribution)
require outer contributions. Ruby's normal-flow unit bounds now include inline
margins, including ordinary inline sources inside anonymous units. A shared
computed-role/line-relative adapter retains the existing special block-axis
margins for ruby bases/readings. Column publication converts its allocated
margin box back to a source border box, then applies the existing relative
offset. Margins therefore affect constraints and flow advance without inflating
the source border box or canceling its inset.

Normalized intrinsic measurement now uses the ordinary inline parent's margin
contribution calculation. That calculation is extracted into a shared layout
helper rather than copied; existing segment-edge and length-resolution helpers
retain their owners. Ordinary callers keep their existing policy for an
unsegmented minimum that already consumed used margins. No new persistent
state, source reparenting or formal ruling is added (**D5.5.1 / D5.1.4**);
the helper remains inside the layout module (**D9.4.3–D9.4.4**).

The strict regression covers left/right/asymmetric margins, padding/border
controls, preferred min/max-content widths, a computed `ruby-text` span and
an ordinary inline base. Initial/retained, zero and swapped margins preserve
source identities, every character rectangle and visible glyph positions,
using the existing source-pair comparison helper. All **183 affected neighbors**
pass. Three browser states agree on **1,188 element/source coordinates**, with
0px maximum delta. Initial test expectations incorrectly treated preferred
min/max-content parent widths as unconstrained contributions; they now reflect
the existing CSS Sizing preferred-size normalization, without an engine change
for that contract. Evidence: `temp/ruby-m28/{focused-final.log,neighbors.log,
browser-comparison-final.json}`.

The frozen raw suite remains **57/212 full matches**, with none gained or lost.
`ruby-annotation-with-margin` improves from 48.4% to **90.3% elements** and
44.4% to **83.3% text**. `ruby-bidi-002-ref` also improves, with no other score
change. Dimension lint and the 421-name inventory check pass; only source/test
reference columns change. The shared declaration triggers a fresh boundary
audit: strict DSOs link, while the checker rejects exactly the same six
recorded deferred imports as M26, with no added import or allowlist change.
Evidence: `temp/ruby-m28/{wpt-final.log,delta-final.json,lint.log,
inventory-check.log,boundary-comparison.json,source-inputs.json}`.

The required Radiant aggregate passes: **9,090 passed, 305 partial, 2 skipped,
0 failed / 9,397 checks**, including **494 native text-query**, **504 paged-media**
and **752 UI automation** checks. Layout retains 4,973 full / 301 partial
matches. All six frozen inputs and the qualified CLI hash remain unchanged
after the gate. Evidence: `temp/ruby-m28/{radiant.log,qualification-result.json}`.

The goal remains active with 155 raw mismatches. All six horizontal readings
in the original margin document now agree exactly. Its last three vertical-lr
readings have matching sizes and inline positions, but lie on the opposite
physical side of their bases. Fresh horizontal/vertical-rl/vertical-lr controls
confirm that Ruby placement confuses semantic line-over/under with block-start/end;
the ordinary inline formatter already has the required direction helper.
The next milestone promotes and reuses that policy while tracing placement,
line metrics and after-line alignment together. CSS Ruby §3.6 permits annotation
overflow and requires sufficient spacing for equivalent repeated Ruby; a
separate 41px/51px loose-line difference alone does not justify forcing
Chromium's line-height choice. Evidence and bounded acceptance cases:
`temp/ruby-m28/{original-remaining-difference.json,line-side-comparison.json,
next-milestone.json}`.

## M29: semantic Ruby sides use the line's source-axis mapping

P1, qualified with the recorded BR/boundary limits below. The
last three readings in imported `ruby-annotation-with-margin` have correct
inline positions/sizes but appear on the wrong side in vertical-lr. Fresh
horizontal/vertical-rl/vertical-lr controls reproduce the side reversal; the
qualified M28 binary differs on 29 coordinates in the final initial fixture,
up to 50px. Evidence: `temp/ruby-m29/{focused-before.log,
browser-comparison-before.json}` and M28's original-case audit.

[CSS Ruby §4.1](https://drafts.csswg.org/css-ruby-1/#rubypos) places annotations
line-over/under, while [CSS Writing Modes §6.3](https://www.w3.org/TR/css-writing-modes-3/#line-directions)
distinguishes those sides from block-start/end. The ordinary inline formatter's
existing direction helper is promoted through the layout header and reused.
Ruby alternation stays semantic; placement and extent measurement map that
side into the owning flow's source block coordinates. Ascent/descent
contributions retain their line-over convention. After-line placement uses
the same mapping, rather than adding a final visual correction.

Causal padding controls expose a second stage: M17's block-start-space adapter
returned zero for every vertical context. Internal padding now uses the shared
line-relative edge mapper, and the first line consumes that space from the
corresponding semantic leading side. The existing external adjoining-margin
protocol still uses physical Y; that separate vertical transfer remains open.
No new persistent state or formal ruling is added (**D5.5.1 / D5.1.4**);
the promoted helper stays inside the layout module (**D9.4.3–D9.4.4**).

The regression covers ordinary and top/bottom/all margins in all three writing
modes, three repeated Ruby lines, internal block-start padding, source identity
and every reading character rectangle. Initial/retained and live under/over
changes preserve physical side, separation and non-overlapping equivalent line
envelopes. The padding assertions initially fail without the owning-stage fix
and pass afterward without weakening expectations. All **230 affected neighbors**
pass. Evidence: `temp/ruby-m29/{focused-padding-final.log,
focused-padding-qualified-candidate.log,neighbors-final.log}`.

Two full browser comparisons retain all **1,352 element/source coordinate**
checks. Every remaining difference is one of **16 vertical BR rectangle
coordinates**; annotation/base/flow/source-text geometry agrees within the
existing 0.11px capture tolerance. Those BR failures remain in the artifact,
and the raw comparator/references are unchanged. A separate 41px/51px
loose-line example does not justify forcing Chromium's line-height policy:
[CSS Ruby §3.6](https://drafts.csswg.org/css-ruby-1/#line-height) permits
annotation overflow while requiring equivalent repeated Ruby not to overlap.
Evidence: `temp/ruby-m29/browser-comparison-final.json` and M28's line-side probe.

The frozen raw suite reaches **59/212 full matches**, gaining both
`ruby-annotation-with-margin` and its reference, with no lost match or changed
partial score. Dimension lint and the 421-name inventory check pass; only
source/test reference columns change. Strict boundary DSOs link; the checker
rejects the same six recorded imports as M28, with no added import or allowlist
change. Evidence: `temp/ruby-m29/{wpt-final.log,delta-final.json,lint-final.log,
inventory-check.log,boundary-comparison.json,source-inputs.json}`.

The required Radiant aggregate passes: **9,091 passed, 305 partial, 2 skipped,
0 failed / 9,398 checks**, including **495 native text-query**, **504 paged-media**
and **752 UI automation** checks. Layout retains 4,973 full / 301 partial
matches. All seven frozen inputs and the qualified CLI hash remain unchanged
after the gate. Evidence: `temp/ruby-m29/{radiant.log,qualification-result.json}`.

The goal remains active with 153 raw mismatches. The next milestone addresses
the imported `pseudo-first-line` case. Fresh explicit-font controls check 192
element/source coordinates; only the first reading box/text Y differs, with
the reading staying over instead of inheriting first-line under positioning.
Color-only, local Ruby position override, constant-under and later-line controls
agree geometrically. CSS Pseudo §2.1.2–2.1.3 permits `ruby-position` and defines
fragment-specific inherited values. Trace that inheritance at the source line
and retain the effective value through metric and after-line phases; avoid
coupling it to a dummy first-line font override or patching only final geometry.
The existing font resolver correctly declines rules with no font properties.
Evidence and bounded acceptance cases:
`temp/ruby-m29/{first-line-comparison.json,next-milestone.json}`.

## M30: first-line Ruby position follows the selected source fragment

P1, completed with the boundary-check limit below. Imported
`pseudo-first-line` ignores the applicable first-line `ruby-position`. An
explicit-font probe isolates two incorrect reading/text Y coordinates while
color-only, local Ruby override, constant-under and later-line controls agree
geometrically. The strict regression also demonstrates an incorrect tight-line
advance before the repair. Evidence: `temp/ruby-m29/first-line-comparison.json`
and `temp/ruby-m30/focused-before.log`.

[CSS Pseudo §2.1.2–2.1.3](https://drafts.csswg.org/css-pseudo-4/#first-line-styling)
applies `ruby-position` to first-line fragments through inherited style. The
shared native keyword consumer now accepts an optional originating pseudo in
its inheritance path. Local declarations resolve first; an inheriting child
then visits the originating pseudo before the normal block. The existing
substitution, validation, CSS-wide defaulting and initial-value consumer remain
shared. The existing three-argument API remains intact, and ordinary CSSOM
ancestry is unchanged. No dummy font is allocated to activate a non-font rule.

Ruby initial placement, metric contribution and after-line alignment pass the
explicit selected source line number. Existing segment membership and completed
line callbacks already retain that fact, including source-text fragments; no
new persistent style cache or source mutation is needed. The pseudo origin is
borrowed only for the synchronous read (**D5.5.1 / D5.1.4**), and the shared
API stays within the CSS/layout module (**D9.4.3–D9.4.4**).

Two regressions cover inherited position, color-only/local/ancestor overrides,
inherit/initial/unset/invalid substitution, normal under with first-line over,
soft/forced breaks, tight-line padding/advance, and live width/custom-property
changes. A single Ruby source also spans one, two or three selected lines;
only its first fragment inherits the pseudo. Source identities and reading
character geometry survive edits, and normal computed keyword reads stay
ordinary. All **150 focused neighbors** pass. Evidence:
`temp/ruby-m30/{focused-fragments.log,neighbors-final.log}`.

Five browser states agree on all **3,000 element/whole-source bounding coordinates**,
with 0px maximum delta. Native JSON exports separate text fragments, so the
local analysis helper groups them by their original source offsets and compares
source unions. A separate full fragment audit retains **3,072 checks**, including
six last-fragment width differences: native pairs two reading words with the
first two base words, while Chromium pairs one reading word with them and two
with the last base word. [CSS Ruby §3.4.2](https://drafts.csswg.org/css-ruby-1/#break-within)
permits different matching break opportunities. Those differences remain in
the artifact; no engine, upstream reference or raw comparator change forces
a particular UA partition. Evidence: `temp/ruby-m30/{browser-union-comparison-final.json,
browser-comparison-final.json,fragment-choice-audit.json}`.

The raw suite reaches **60/212 full matches**, gaining `pseudo-first-line`,
with no lost match or changed partial score. Dimension lint and the 421-name
inventory check pass; only source/test reference columns change. Strict boundary
DSOs link; the checker rejects the same six recorded imports as M29, with no
added import or allowlist change.
Evidence: `temp/ruby-m30/{wpt-final.log,delta-final.json,lint-final.log,
inventory-check.log,boundary-comparison.json,source-inputs.json}`.

The required Radiant aggregate passes: **9,093 passed, 305 partial, 2 skipped,
0 failed / 9,400 checks**, including **497 native text-query**, **504 paged-media**
and **752 UI automation** checks. Layout retains 4,973 full / 301 partial
matches. All six frozen inputs and the qualified CLI hash remain unchanged
after the gate. Evidence: `temp/ruby-m30/{radiant.log,qualification-result.json}`.

The goal remains active with 152 raw mismatches. Next is containing-block float
exclusion during Ruby column completion. A reduced source probe places the
same base at x22 for ordinary inline, unannotated Ruby and a disabled reading;
a visible reading moves it back to x8 across a 14px float margin box. LLDB
confirms that column alignment translates an already-flowed local x14 to the
obsolete x0 cursor. CSS Ruby §2.1.1 retains containing-block float ownership.
Chromium instead computes nested Ruby floats to `none` in the causal controls,
so that browser behavior cannot justify suppressing native floats. Trace the
source-origin/column-completion protocol, keeping ordinary and disabled-reading
controls and retained edits. Evidence and bounded acceptance cases:
`temp/ruby-m30/next-milestone.json` and
`temp/ruby-m31/{float-cause-coordinates.json,float-cause-debugger.log,float-browser.json}`.

## M31: Ruby columns retain newly introduced source float exclusions

P1, completed with the recorded limits below. A visible reading
causes the same base that clears a leading float without annotations to move
14px into its margin box. LLDB confirms the first incorrect translation:
source flow has already selected local x14, but column allocation uses the x0
cursor captured before the float was installed. Ordinary inline and disabled
reading controls retain the correct position. Evidence:
`temp/ruby-m31/{float-cause-coordinates.json,float-cause-debugger.log,
focused-before-corrected.log}`.

[CSS Ruby §2.1.1](https://drafts.csswg.org/css-ruby-1/#formatting-context)
keeps internal floats in the Ruby container's containing block. A shared
stack-owned source-origin descriptor now records the advance, exclusion edge
and selected line before source emission. If that same line gains a different
float exclusion edge, column completion reads the already-flowed base origin;
otherwise it retains the captured cursor, which includes decorations. Whole
and selected segment completion share this protocol. The descriptor owns no
retained pointer or allocation (**D5.5.1 / D5.1.4**); APIs and ownership
placement stay private to layout (**D9.4.3–D9.4.4**).

An intermediate implementation unconditionally inferred the origin from base
bounds. Raw qualification exposed block-Ruby decoration regressions; that
implementation was rejected. The final exclusion-change protocol restores
both documents' previous full text matches and preserves all existing full
Ruby matches. The suite remains **60/212 full matches**; only
`ruby-float-handling-001-ref` changes, improving **0% → 25% text matches**.
References, upstream fixtures, tolerances and baselines remain unchanged.
Evidence: `temp/ruby-m31/{delta-origin-1.json,delta-origin-2.json}`.

Two regressions cover direct/nested leading floats, shorter/longer readings,
padding, shared whole segments, ordinary/disabled-reading controls, left/right
mutations and retained width/reading removal. Source character ranges and tail
advance retain the occupied interval. A browser control independently confirms
that trailing Ruby alignment space belongs to the final character's range.
External-float browser controls retain **292 coordinate checks**: the twelve
remaining differences are Chromium's optional 5px end overhang on the four
long-reading examples. Their base/reading/source/float geometry agrees; those
differences remain visible. Chromium computes nested Ruby floats to `none`,
which is not used as justification to remove native floats. Evidence:
`temp/ruby-m31/{focused-final.log,no-float-browser.json,
float-external-comparison-final.json,float-browser.json}`. The frozen candidate's
native before/after audit retains all 468 coordinates: only 68 horizontal
coordinates move, each by the required 14px exclusion; other coordinates and
tree/source structure remain identical (`fixture-before-after-audit.json`).

Annotation-emitted floats remain partial. An initial padded unannotated-Ruby
probe appeared to retain an extra 10px origin discrepancy. M32's source audit
finds a diagnostic error: that case applied padding to both its row and Ruby,
while its control padded only the inline. Fresh explicit controls agree on
base and following-text positions; this is removed from the engine backlog.
Evidence: `temp/ruby-m31/float-cause-padding.html` and
`temp/ruby-m33/base-only-coordinate-audit.json`.

All **149 focused neighbors** pass. Dimension lint and the 421-name inventory
check pass; only source/test reference columns 14–15 change. The required
Radiant aggregate passes: **9,095 passed, 305 partial, 2 skipped, 0 failed /
9,402 checks**, including **499 native text-query**, **504 paged-media** and
**752 UI automation** checks. Layout retains 4,973 full / 301 partial matches.
All four frozen inputs and the qualified CLI hash remain unchanged after the
gate. No module API/import or persistent ownership placement changes, so M30's
same-six-import boundary limit remains recorded without a redundant audit.
Evidence: `temp/ruby-m31/{neighbors-final.log,lint-origin-2.log,
inventory-check-final.log,radiant.log,qualification-result.json,source-inputs.json}`.

The goal remains active with 152 raw mismatches. The next ownership milestone
starts from an annotation float whose 104px outer bottom disappears before
following `clear:both`: ordinary/external/base controls clear at 104px, while
the reading case clears at 40px. LLDB records the new count/extent, then
`LayoutContextScope` restores the empty BFC snapshot. An ordinary child context
preserves the owner, and an existing list hides the clearance symptom through
linked-node aliasing. Trace committed annotation ownership and speculative
measurement separately; keep first/seeded lists and current/ancestor BFC
controls. CSS Ruby §2.1.1 and [CSS 2.2 §9.5.2](https://www.w3.org/TR/CSS22/visuren.html#flow-control)
govern containing-block ownership and clearance. Evidence and finite acceptance:
`temp/ruby-m31/next-milestone.json` and
`temp/ruby-m32/{clear-coordinate-audit.json,annotation-float-clear-debugger.log,
owner-control-audit.json}`.

## M32: annotation IFCs retain their containing BFC's committed floats

P1, completed with the recorded limits below. A 100px float
with 2px margins must give following `clear:both` a 104px clearance edge. The
annotation case instead clears at 40px and gives a 50px containing auto-height,
while ordinary, external and base-level controls clear at 104px and give 114px
auto-height. LLDB observes the new float count/extent before
`LayoutContextScope` restores an empty block snapshot. An ordinary child block
preserves the ancestor BFC owner; a preexisting list hides the clearance symptom
through linked-node aliasing. Evidence:
`temp/ruby-m32/{clear-coordinate-audit.json,annotation-float-clear-debugger.log,
owner-control-audit.json,focused-before.log}`.

[CSS Ruby §2.1.1](https://drafts.csswg.org/css-ruby-1/#formatting-context)
establishes a separate annotation IFC while retaining the containing block's
float ownership. The annotation's temporary block now borrows the saved source
block through the existing context chain and declines BFC-root status. Float
registration therefore updates the real owner; scope restoration keeps those
updates while restoring the base line's cursor, font and metrics. No individual
float fields are copied back and no persistent state or allocation is added.
The synchronous parent borrow ends before the saved block's scope exits
(**D5.5.1 / D5.1.4**); the repair stays private to layout
(**D9.4.3–D9.4.4**).

Two native regressions cover current/ancestor BFCs, empty/seeded lists, both
float sides, retained width changes, reading removal and 100px/70px height
changes. Repeated intrinsic probes preserve live float heads/tails/counts,
links, extent and selected source identity/geometry. The existing height-probe
setup already supplies an isolated measurement BFC. Replay deliberately clones
text-fragment payloads, so the regression checks source identity and geometry
instead of requiring allocation identity. All **154 affected neighbors** pass.
External-float browser controls agree on **144 element/source coordinates**,
with 0px maximum delta. Chromium's nested-float suppression remains recorded;
it is not used to disable native floats. Evidence:
`temp/ruby-m32/{focused-probes-1.log,neighbors-owner-1.log,
external-clear-comparison.json}`.

The unchanged-reference raw suite remains **60/212 full matches**, with no full
or partial score changes. Dimension lint and the 421-name inventory check pass;
only test-reference column 15 changes. Annotation-float visual alignment remains
partial. The earlier padded-unannotated diagnostic limitation is corrected in
M31's note: its source applied an extra row padding, and fresh controls do not
reproduce a content-origin defect.
Evidence: `temp/ruby-m32/{delta-owner-1.json,lint.log,inventory-check.log,
source-inputs.json}` and `temp/ruby-m33/base-only-coordinate-audit.json`.

The required Radiant aggregate passes: **9,097 passed, 305 partial, 2 skipped,
0 failed / 9,404 checks**, including **501 native text-query**, **504 paged-media**
and **752 UI automation** checks. Layout retains 4,973 full / 301 partial matches.
All four frozen inputs and the qualified CLI hash remain unchanged after the
gate. No module API/import or persistent state placement changes; M30's
same-six-import boundary limit remains recorded without a redundant audit.
Evidence: `temp/ruby-m32/{radiant.log,qualification-result.json,source-inputs.json}`.

The goal remains active with 152 raw mismatches. Next is the intrinsic boundary
diagnosis for `ruby-intrinsic-isize-003`: explicit-font controls agree for Latin,
standalone CJK and every max-content width. CJK neighbors around decorated Ruby
give native/Chromium min-content widths of 62px/82px; an ordinary bidi isolate
gives 62px/77px, while ordinary wrapping spans agree at 62px. Trace shared
boundary classification, decoration accounting and existing first/last-run
facts; verify the relevant CSS Text/UAX14 rule before treating browser choices
as normative. The ordinary wrapping control also retains a separate standalone
height difference. The complete 144-coordinate element audit keeps all nineteen
differences; collapsed-whitespace/source-fragment capture discrepancies remain
explicit. Evidence and finite acceptance:
`temp/ruby-m32/next-milestone.json` and
`temp/ruby-m33/{intrinsic-element-comparison.json,intrinsic-control-audit.json}`.


## M33: explicit zero-size base envelopes remain present

P1 geometry invariant, qualified with the limitations below. A zero-font explicit `ruby-base` is present even when
its margin box has zero area. The old bounds query discarded that point, and
both initial placement and final line alignment treated the base as absent,
substituting the Ruby container's inherited-font empty base. An annotation
therefore failed to meet its actual base margin edge. The new native regression
fails before the repair for empty, text and zero-size atomic base contents, on
both annotation sides; nonzero-font controls remain correct. Evidence:
`temp/ruby-m33/focused-before.log`.

[CSS Ruby §3.1.2](https://drafts.csswg.org/css-ruby-1/#interlinear-block)
requires the base container to enclose its actual base margin boxes and stacks
annotation containers against that envelope. The shared box query now reports
whether bounds exist independently of their dimensions. Level aggregation keeps
an explicit zero-size box's point; one shared base-envelope query governs the
fallback in initial placement and final alignment. Anonymous zero-content bases
retain their inherited-font fallback. The change adds no source mutation,
allocation, persistent payload or module API (**D5.5.1 / D5.1.4**,
**D9.4.3–D9.4.4**).

The focused fixture checks explicit empty/text/atomic bases, anonymous and
missing bases, positive-font controls, over/under placement, initial/retained
layout and 0px → 10px → 20px → 0px font changes. Reading source identity,
parents/data, column advance and character Range endpoints survive. All **155
affected neighbors** pass. The refreshed merged baseline and repaired CLI both
retain **60/212 raw full matches**, without full or partial score changes;
references, fixtures in the imported corpus, thresholds and floors are unchanged.
Chromium 152 does not implement `ruby-base`; explicit-role assertions here are
spec-derived native coverage, not a browser-parity claim. Evidence:
`temp/ruby-m33/{focused-bounds-1.log,neighbors-bounds-1.log,
delta-bounds-1.json,source-inputs.json}`.

The earlier intrinsic probe remains unresolved, not an implementation change.
Literal Unicode isolate controls permit a line break after their opener in
ICU's line-break iterator; CSS Writing Modes' synthetic controls describe bidi
reordering and do not establish Chromium's larger minimum widths. No width
adjustment is introduced to force the 62px/82px Ruby or 62px/77px ordinary-isolate
results to match. The recursive inlinification base row agrees on all geometry
with explicit fonts. A standalone annotation retains a separate anonymous
container/IFC placement defect after equalizing its font and leading; a local
line-height adjustment would leave that structural defect. These remain scoped
follow-up work. Evidence: `temp/ruby-m33/{icu-isolate-break-audit.json,
fixed-width-browser-audit.json,inlinize-comparison.json,
inlinize-explicit-comparison.json,orphan-leading-probe.html}`.

The main checkout advanced to merge `a8e349182` before this milestone's edit.
Its generated makefiles were stale and omitted new audio objects. Regenerating
through `make build` restores a successful current-source build; neither build
configuration nor vendor sources are changed. The focused failure and raw
before/after runs use that refreshed build. Dimension lint and the 421-name
inventory check pass, with only reference columns 14–15 changed. The goal
remains active with 152 raw mismatches; no completion is claimed.


The required Radiant aggregate passes: **9,174 passed, 305 partial, 2 skipped,
0 failed / 9,481 checks**, including **519 native text-query** and **758 UI
automation** checks. Layout retains 4,973 full / 301 partial matches. All four
frozen inputs and the candidate executable hash remain unchanged after the
gate. Module APIs/imports and selected-state placement are unchanged; the
recorded M30 boundary and M15 input/PDF limits are not rerun or claimed resolved.
Evidence: `temp/ruby-m33/{radiant.log,radiant-output/test_summary.json,
qualification-result.json}`. The next finite milestone is shared anonymous
Ruby normalization for misparented annotation runs, with source/line ownership
and an independent annotation IFC resolved before changing placement. Its
acceptance and verification budget are in `temp/ruby-m33/next-milestone.json`.

## M34 — Standalone geometry and annotation defaults

**Checkpoint 2026-12-24.** Resumed the standalone comparison on the current
split checkout. The starting result remains 60 full matches and 152 geometry
mismatches in 212 documents, with no execution errors. Both test and reference
HTML files are scored. Several browser captures include generated WPT reports.
Keep all documents visible and use the existing capture settings and thresholds.

The native StateStore link is fixed independently in
[RI-300](<../Radiant_Issue_Ledger (fixed).md#ri-300>). Radiant owns layout and
host integration under **D9.1.1v4** and **D9.1.3v2**. The normalization model
still borrows source nodes in layout scratch, and retained geometry stays on
the existing views (**D5.1.4**, **D5.5.1–D5.5.3**).

### Repairs

- The 24px unpaired `rt` originally received a 12px font and started an
  annotation line. Apply [Chromium’s UA selector](https://raw.githubusercontent.com/chromium/chromium/main/third_party/blink/renderer/core/html/resources/html.css)
  `ruby > rt` consistently to the default display and size. This revises the
  M19 choice for malformed HTML. An unpaired `rt` defaults to an ordinary inline
  with inherited size, and author-specified `display:ruby-text` still works.
  Reparenting reruns the same selector. See `ua-before.log`.
- CSSOM and layout snapshots serialize the computed ruby roles together.
  A styled span previously reported `inline` even when it had annotation geometry.
- A positioned empty inline retains its aligned first fragment, including
  when all children are out of flow. A paragraph with only zero-width bidi
  isolates uses its first source origin.
- [CSS Text §6.4](https://www.w3.org/TR/css-text-3/#justification) governs
  justification across inline boundaries. Count a shared gap on the preceding
  text run when the next run belongs to the same line and formatting context.
- Inline readings use the typographic em within the face's cell for
  interlinear spacing. This preserves source rectangles and vertical
  decorations. A block ruby owns the complete base and reading envelopes.
  Refreshing the base from a text rectangle after alignment moved it by a
  pixel on the 64px Times control.
- [CSS Ruby §2.4](https://drafts.csswg.org/css-ruby-1/#autohide) preserves
  pairing for collapsed readings. Keep their zero-area position and exclude
  hidden text from line size, ranges and paint. The base line also stops
  restoring its font strut inside a reading with an independent line.
  This addresses the empty reading identified in M13.
- A text node separating two readings is a child of `ruby` in the DOM.
  Looking ahead along the base line skipped the next `rt` and trimmed
  the separator. Query the active annotation level for the next source
  character. This keeps the inter-annotation space described by
  [CSS Ruby §2.5](https://drafts.csswg.org/css-ruby-1/#white-space).
- The standalone executable previously failed to link 16 RTC symbols when
  the scripting runtime included its optional connectivity provider.
  The executable now links the installed connectivity archives. The
  runtime-free native archive and tests keep their own dependency list.

### Verification and remaining cases

**119 full matches and 93 mismatches in 212 documents**, with 59 new passes,
all 60 previous passes retained, zero errors and zero skipped cases. The
standalone Radiant executable and the Lambda host produce identical per-case
element, span and text scores. Thirteen still-failing files have a lower score
in at least one of those measures. Mean per-document scores change from
54.72% to 73.51% for elements, 84.05% to 93.78% for spans, and 75.80% to
87.51% for text in the original report. [RI-381](<../Radiant_Issue_Ledger (fixed).md#ri-381>)
explains why those legacy text scores overstate the measured matches.
The M34 replay gives 80.91% for text. M35 onward uses the corrected
measurements in [M42](#m42). The comparison includes `ruby-001.xht`
under the XHTML model in **D10.1.4**.

From the Lambda root, with the split runtime and input libraries built, run

```sh
make -C radiant INPUT_ROOT="$PWD/lambda-input" LAMBDA_ROOT="$PWD" ./radiant.exe
LAMBDA_HOME="$PWD/lmd" node test/layout/test_radiant_layout.js \
  --engine lambda-css --radiant-exe ./radiant/radiant.exe --host-cwd "$PWD" \
  --category wpt-css-ruby --baseline-only -j 4 --json
```

The command exits 1 while [RI-367](../Radiant_Issue_Ledger.md#ri-367) is open.
All WPT documents, browser references, thresholds and accepted-failure lists remain unchanged.
Comparing the native and browser trees produces three disjoint groups. They
describe differences in the inputs and output, without assigning every
geometry error to a single cause.

| Documents | Observed difference | Follow-up |
|---:|---|---|
| 19 | The capture includes WPT-generated `log`, `summary` and `results` nodes missing from the native tree. | Verify the same report scripts and resource roots before comparing page heights. |
| 42 | Native computed values include `ruby-base`, `ruby-base-container` or `ruby-text-container` absent from the browser tree. | Preserve supported CSS roles. Compare the layout of equivalent computed roles separately, especially block and root ruby. |
| 32 | No difference of either kind above. | Trace the geometry and scripting cases below. |

Work remaining in the last group includes the following.

- Five `ruby-align-002*` and `ruby-align-space-around*` cases put a reading
  above a zero-font anonymous base. The capture leaves 16px between
  the reading bottom and the ruby top. The equivalent gap in
  `empty-ruby-base-container` and the absolute and floated base cases is
  60px. These distances track the surrounding line's half-leading.
  Native uses zero in all eight cases. The M33 test
  `RubyZeroSizeExplicitBasesRetainTheirBlockAxisEnvelope` explicitly
  requires zero gap for the anonymous and missing base controls, also with
  positive parent leading. Applying the parent half-leading unconditionally
  would violate those checks.
- `ruby-intrinsic-isize-001` and `-003` still diverge with CJK neighbors
  around a bidi isolate. A bare base can measure 16px where the browser
  reserves 32px. M32 records the equivalent non-ruby controls.
- `ruby-autohide-004` and `ruby-text-collapse` expose text in the browser
  capture that the hidden-reading controls exclude. Preserve the visibility,
  pairing and paint tests when investigating these cases.
- `ruby-overhang` and `ruby-overhang-dynamic` expose different automatic
  advances. Authored controls need input property support in
  [LI-153](../Lib_Input_Issue_Ledger.md#li-153).
- Other cases include bidi, floats, wrapping, writing modes and scripted
  reflow. Each remains visible in the comparison.

The evidence directory is `temp/radiant-state-ruby/`. Compare
`ruby-baseline.json`, `rechecked.json` and `standalone-verified.json`.
`comparison.json` lists gains, unchanged passes, category evidence and
the 13 lower component scores. `raw-complete/` contains all 212 native
trees. The native dynamic suite passes all 167 tests, including eight new
controls. The inline, position and text comparison passed with 1,204 full
matches and 84 accepted partial matches out of 1,288. The integer-cast
lint reports zero unmarked casts.

The rebuilt hosted Radiant baseline completes with **8,267 passed,
297 accepted partials, 20 skipped and zero failures**, including 682/682
Scene3D unit tests. See `verified-results/test_summary.json`. The native
archive closure and both 39-case StateStore binaries pass. The separate
native aggregate still fails with the same seven test failures and one
crash reproduced on the unmodified commit. See
[RI-368](../Radiant_Issue_Ledger.md#ri-368).

**Resume at [RI-367](../Radiant_Issue_Ledger.md#ri-367).** Compare the
zero-font anonymous cases with explicit and missing bases first. Verify
the line strut, annotation origin and column dimensions independently,
including both layout passes and a normal-font control. Keep the current
119 full matches and review each lower component score.

<a id="m35"></a>

## M35 — Ruby spacing, line metrics and comparison controls

**Checkpoint 2026-12-28.** Keep CSS Ruby support and the native requirements
where Chromium differs. The [M34 command](#m34--standalone-geometry-and-annotation-defaults)
still runs all 212 documents. Substituting `./lambda.exe` for the standalone
executable gives identical scores for each document. Neither run changes
the references, exclusions, timing policy or tolerances (**D10.1.7**).

| Comparison | Full matches | Mismatches | Skipped | Runner errors |
|---|---:|---:|---:|---:|
| M34 saved references | 119 | 93 | 0 | 0 |
| M35 saved references | 128 | 84 | 0 | 0 |
| M35 fresh Chromium 152 controls | 145 | 67 | 0 | 0 |

All 119 passes remain. Mean per-document element, span and text scores
against the saved references are 75.00%, 94.07% and 81.97%. The nine new
full matches are `improperly-contained-annotation-001-ref`,
`intra-base-white-space-001`, `ruby-line-breaking-001` and its reference,
`ruby-overhang`, `ruby-overhang-dynamic`,
`ruby-text-combine-upright-001-ref`, `ruby-whitespace-001` and its reference.

### What changed

- Input registers the Ruby properties and four whitespace collapse values.
  Both glyph caches preserve the ink metrics needed on a second pass.
  See [LI-153](<../Lib_Input_Issue_Ledger (fixed).md#li-153-ruby>),
  [LI-156](<../Lib_Input_Issue_Ledger (fixed).md#li-156>) and
  [LI-157](<../Lib_Input_Issue_Ledger (fixed).md#li-157>) under
  **D9.1.1v4 / D9.1.2v2 / D9.1.3v2**.
- Overhang uses the unused edge of the aligned base, adjacent advance and
  reading size. A space can accept overhang only when more content follows
  on the same line. An inherited `none` disables it. Collapsed separators
  stay collapsed. An inline around a zero-area atom retains its distributed
  space, including through a `display:contents` ancestor.
  A preserved space and an empty strut each align to their source line.
- A Ruby that fits on one line reports the advance of all its columns.
  The last reading can extend past its base. In the failing Ahem control,
  the following inline started at 560 px while the Ruby reported 510 px.
  Both now measure 560 px on initial layout and relayout.
- A separator between readings belongs to the annotation line under
  [CSS Ruby §2.5](https://drafts.csswg.org/css-ruby-1/#white-space).
  Its DOM parent is still the Ruby. The base's alignment and font-box
  passes now respect that distinction. With a 20 px Ahem base and
  10 px readings, one space previously displaced the readings by 32 or
  52 px depending on the leading. Their tops now sit 12 px above the
  base in both cases. The 20 px separator shares their baseline.
- Ruby line metrics account for baseline shifts, atomic readings, end
  padding and break clearance. An author declaration can override the
  HTML `clear` hint. Text lookahead respects closing punctuation.
  Adjacent closing and opening punctuation retain pair spacing when an
  unbreakable run moves across a line boundary. The measured leading
  bearing also shifts the glyph origin in paint.

### Review of the 84 mismatches

These groups are disjoint. They record observed evidence. More than one
cause can affect a document.

| Count | Observation and controls |
|---:|---|
| 40 | Native computed roles include `ruby-base`, `ruby-base-container` or `ruby-text-container` absent in Chromium. M34 counted 42. Both `ruby-whitespace-001` pages now match despite the role difference. Keep all roles. |
| 17 | Saved report trees differ. The current browser extractor disables WPT report output. Temporary recaptures now agree, including the three `br-clear-all` pages, `line-break-around-ruby-001` and `ruby-overhang-no-overlap`. |
| 2 | Two more saved report trees also differ in fresh runs. See the script and float controls below. |
| 8 | The five `ruby-align-002*` and `ruby-align-space-around*` pages, `empty-ruby-base-container`, `ruby-base-container-abs` and `ruby-base-container-float` expose the M33 gap conflict. An independent Ahem 20/40 control leaves 10 px in Chromium. The native anonymous and missing base controls require zero. |
| 4 | Chromium exposes readings in `ruby-autohide-004`, `ruby-text-collapse` and both `collapse-trailing-whitespace` pages. Keep CSS Ruby §2.4 and `RubyHiddenAnnotationsRetainPairingWithoutContributingSize`. |
| 2 | Both `ruby-float-handling-001` pages expose the internal float exclusion. M31–M32 require the 14 px occupied band for the 10 px float with 2 px margins. |
| 2 | Both `ruby-bidi-004` pages use different fallback faces for U+06F1–U+06F3. The plain control also reaches 69 px with Geeza Pro. Chromium reports Times New Roman and a 58 px line. |
| 2 | `ruby-intrinsic-isize-001` and `-003` retain the M32 CJK isolate discrepancy. The first control reserves 16 px in native and 32 px in Chromium. M22 verifies that the same Chromium content wraps at 16 px when given a fixed width. |
| 2 | Both `ruby-intra-level-whitespace-002` pages break the base in Chromium. The first paired reading has no corresponding break opportunity. Preserve the native checks for shared opportunities under CSS Ruby §3.4. |
| 5 | `break-spaces-crash`, `empty-ruby-text-container-float`, `rbc-rtc-basic-001-ref`, `ruby-bidi-002-ref` and `ruby-inlinize-fieldset-crash` retain wrapping, float, font or separator differences. See the controls below. |

The [host setup error](../Lambda_Issue_Ledger.md#layout-wpt-setup) prevents
`line-spacing` from creating its samples despite a successful process exit.
Replaying the fixture with the pinned WPT scripts in a temporary copy yields
93 visible entries and all 12 block rectangles agree. The two shifted
controls measure 58 px. In `rt-display-blockified` the floated `rt` is
a block at x = 8 px in Radiant and an inline block at x = 311.2 px in
Chromium. The same display difference affects the floated `a` in
`empty-ruby-text-container-float` (x = 1176 px versus 68.4 px) and both
`ruby-float-handling-001` pages. Preserve the native float exclusions.
These diagnostics do not change the reported scores.

Three further controls isolate partial improvements.

- In `rbc-rtc-basic-001-ref`, the first width is now 142.5 px and the
  next origin is 165.5 px in both engines. The base still differs by
  6 px vertically. With a 60 px font and normal leading, a bordered
  Latin control is 92 px high in both. Replacing A with あ gives 92 px
  in Radiant and 101 px with Times New Roman or 97 px with Ahem in
  Chromium. All four controls measure 182 px at line-height 3.
- In `ruby-inlinize-fieldset-crash`, the inline and object now both
  measure 28.8 px. The next Ruby begins at 34.8 px versus 38.8 px.
  In a 20 px Ahem control with a space after the Ruby, the following
  inline starts at 56 px in both engines. Adding a space at the end
  of the base puts it at 41 px in Radiant and 61 px in Chromium.
- In `ruby-bidi-002-ref`, the width improved from 209.7 to 225.7 px
  against 233.8 px. All six Ahem variants with one or two readings
  per segment and no gap, a space or a newline match in width, reading
  origins and following inline position. With spaces flanking the
  readings and a final space, the two segments measure 580 px in
  Radiant and 620 px in Chromium. Removing the two extra separators
  brings both to 580 px. Keep M24's shared base whitespace processing
  under CSS Ruby §2.5 and CSS Text §4.1.2.

The separate native paint comparison covered 39 local `rel=match` pairs
selected before the separator fix. At 1200 × 800 and pixel ratio 1,
13 pairs have identical RGBA pixels, including `ruby-bidi-004`,
`ruby-intra-level-whitespace-002`, `ruby-text-collapse` and three
`block-ruby` pairs. The other 26 differ. The standalone score compares
each page with its own Chromium capture. It does not test equivalence
of the two authored pages. For example, the older line-break suppression
references remove base breaks too. M5 follows the annotation rule in
[CSS Ruby §2.2](https://drafts.csswg.org/css-ruby-1/#box-fixup).
Keep these two diagnostics separate.

Three previously failing documents have a lower component score.

| Document | Change | Evidence |
|---|---|---|
| `root-ruby-ref` | Text 50% → 37.5% | Collapsed separators no longer take alignment space between explicit Ruby levels. Chromium ignores those container roles. |
| `ruby-overhang-no-overlap` | Element 58.33% → 25%, text 63.64% → 27.27% | The fresh report-free capture fully matches. |
| `break-spaces-crash` | Element 40% → 0%, text 0% → 33.33% | The formerly dropped longhand now preserves both spaces. At zero available width, both engines produce five lines with a plain span or base-only Ruby. Adding an empty reading reduces Chromium to three lines. Native keeps five. Both directions and the shorthand reproduce this difference. |

### Verification and next steps

All 14 native dynamic Ruby controls and all 42 hosted Ruby document tests
pass. Radiant's native gate passes 1,281 tests, with the live MIDI test
skipped and two disabled performance tests. The integrated Radiant gate
reports 8,263 full passes, 296 accepted partials, 20 skips and zero failures.
The Input baseline passes 5,330 with one skip. The Lambda baseline passes
5,329 with six skips. The owner and host layout cast checks and generated
name check pass.

Evidence lives in `temp/ri-five/`. Compare `ruby-start.json`,
`ruby33.json`, `rubylambda33.json` and `ruby33-fresh.json`.
`raw33/` and `browser/wpt/` hold the native and fresh trees. The temporary
`capture.cjs` calls `extractLayoutFromFile` with a separate output directory.
`compare.cjs` points the standard tester at that directory. Running
`python3 -B temp/ri-five/report.py` records each file's roles and scores.
The M35 result is `comparison33.json`. The `adjacent.cjs`, `remainder.cjs` and `bidi.cjs`
probes vary the adjacent content, fonts and separators independently.
`controls4.cjs` varies reading separators and line height. See
`ref.cjs` and `reftest/results.json` for the native image comparisons.

**Resume at [RI-367](../Radiant_Issue_Ledger.md#ri-367).** Keep all 128
full matches and the native role, hidden-reading, float and zero-size
controls. Trace the remaining geometry against equivalent computed roles.
The unmodified standalone command still exits 1.

<a id="m36"></a>

## M36 — Font fallback, document roots and adopted nodes

**Checkpoint 2026-12-28.** Before the Lambda snapshot protocol change,
both executables matched **130 of 212** saved documents and returned the
same three scores for every file. The command exited 1 with 82 mismatches,
zero skips and zero errors. The Chromium 152 control matched 147. All 119
M34 matches and the nine M35 gains remain. The additional matches are
`ruby-bidi-004` and its reference. Mean element, span and text scores are
75.92%, 94.78% and 83.29%. See `temp/ri-five/comparison50.json`,
`ruby50.json`, `rubylambda50.json`, `ruby50-fresh.json` and `raw50/`.

### Repairs and checks

- **D9.1.1v4 / D9.1.2v2 / D9.1.3v2** assign font fallback to Input and
  the inherited family choice to Radiant. Chromium's platform font probe
  reported Times New Roman for U+06F1–U+06F3 where the macOS fallback
  selected Geeza Pro. Both pages now have 58 px lines. An explicit family
  change clears the inherited default preference. See
  [LI-158](<../Lib_Input_Issue_Ledger (fixed).md#li-158>) and `digit.cjs`.
- The base and reading use the em metrics of the faces that actually supply
  their glyphs. Normal leading can grow on the descent side while the reading
  still needs space above. The Ahem and Noto Sans SC control caught a 5 px
  baseline error. In `rbc-rtc-basic-001-ref`, the body is now 93 px high
  and the first base starts at y = 31 px in both engines. The reading above
  the nonbreaking space starts at y = 6 px in Radiant and 0 px in Chromium.
  Keep M23's adjacency rule for separate Ruby segments. See `cjk.cjs`,
  `cjks.cjs` and [Blink's font metric calculation](https://chromium.googlesource.com/chromium/src/%2B/763a1c8654fc9d892b0e9559e26c07a01969a125/third_party/blink/renderer/core/layout/inline/ruby_utils.cc).
- [CSS Ruby §5.1](https://drafts.csswg.org/css-ruby-1/#ruby-overhang)
  applies the overhang choice at the annotation level. Inline wrappers now
  expose the actual neighboring run and its font. A directional isolate,
  adjacent Ruby or changed float exclusion limits the available overlap.
  An empty reading at the end of a wrapped base no longer moves earlier
  lines. The zero-width RTL probe previously displaced them by 32 px.
- [CSS Display §2.8](https://drafts.csswg.org/css-display-3/#root) applies
  to the root's computed display. Document roots now expose `block ruby`
  and pair the levels through the block Ruby formatter. A direct level
  under an ordinary root also keeps its text. A detached style tree has
  no initial containing block. The CSSOM check for that tree and all
  187 CSS animation tests pass. See `root-pre.log`, `level-pre.log`,
  `cssroot-pre.log` and `css51.log`.
- The [HTML UA stylesheet](https://raw.githubusercontent.com/chromium/chromium/main/third_party/blink/renderer/core/html/resources/html.css)
  gives `rt` normal line height even outside `ruby`. A 20 px Ahem orphan
  inherited 10 px in both layout and CSSOM. The default, explicit inheritance,
  override and removal now agree. The preceding orphan in `block-ruby-004`
  now starts at y = 10 px in both engines. Total heights still differ by
  2 px. See `startspace.cjs`, `startmix.cjs` and `orphan-pre.log`.
- **D5.5.1 / D5.5.3 / D9.5.6v2** govern the
  [iframe ownership repair](<../Lambda_Issue_Ledger (fixed).md#dom-adoption-journal>).
  A source mutation pin can outlive the script cache. Releasing that pin
  needs the destination registry. The provisional document now travels
  with the main document's resources. `ruby-dynamic-removal-004-crash`
  crashed on the 16th direct run before the change. All 100 loads in
  `repeat50.cjs` completed after it. See `adopt-pre.log`, `adopt-post.log`
  and `repeat50.log`.

### Controls and remaining differences

The 40 saved mismatches with different computed roles include 39 documents
with comparable source tags. In a separate diagnostic, `roles50.cjs`
substituted Chromium's display values for the unsupported roles. Thirteen
then matched fully. This includes all three root documents, both
`block-ruby-003` documents and the two `ruby-dynamic-removal-001` documents.
The other 26 still differ. In `ruby-dynamic-removal-004-crash` even the
visible node lists differ. Keep the three native internal roles. The
diagnostic style sheets, scores and trees in `roles/` and
`role50-results.json` do not enter the gate.

The 19 saved report trees and the M35 groups for zero-font gaps (8),
hidden readings (4), internal floats (2), intrinsic widths (2), parallel
wrapping (2) and other geometry (5) remain. Of the original 39 local
`rel=match` pairs, 13 still paint identical pixels. See `ref50.cjs` and
`reftest50/results.json`. These probes do not establish that every
remaining discrepancy is a browser difference.

Six already-failing files have a lower component score than M34.
The previously missing descendants of `root-ruby` and `root-block-ruby`
are now present and the explicit levels stack. Both improve from 0% to
25% on text and match fully with the browser roles.

| Document | Saved score change | Control |
|---|---|---|
| `block-ruby-003` and reference | Element 91.18% → 70.59% | Both match under the browser's display roles. Their native images agree. |
| `root-ruby-ref` | Element 12.5% → 0%, text 50% → 25% | The same role control gives full agreement. |
| `ruby-box-generation-001` | Element 66.30% → 65.22%, text 82.57% → 81.65% | Fallback metrics and mixed roles affect several rows. The remaining displacement is unresolved. |
| `break-spaces-crash` | Element 40% → 0%, text 0% → 66.67% | The first origin now agrees. The native five lines and Chromium's three reproduce only with an empty reading in the zero-width control. |
| `ruby-overhang-no-overlap` | Element 58.33% → 25%, text 63.64% → 27.27% | Fully matches the report-free capture. |

The native gate passed 1,289 tests with one live MIDI skip and two disabled
performance tests. All 22 dynamic Ruby cases and all 43 hosted Ruby cases
passed. The host snapshot work continues separately under **D10.1.7**.

<a id="m37"></a>

## M37 — Script completion and independent browser captures

**Checkpoint 2026-12-28.** The [M34 command](#m34--standalone-geometry-and-annotation-defaults)
and the same command with `./lambda.exe` give identical per-document scores.
The full run still exits 1. All 119 original full matches remain. The 29
gains comprise 11 layout and font repairs and 18 updated report captures.
One of those 18, `line-spacing`, also required the host fix below.

| Input | Matched | Mismatched | Skips or execution errors |
|---|---:|---:|---:|
| M34 | 119 | 93 | 0 |
| Current code with original references | 130 | 82 | 0 |
| Current code with independent Chromium 152 captures | 148 | 64 | 0 |
| Current code with verified reference maintenance | 148 | 64 | 0 |

The saved element, span and text means are 82.60%, 95.25% and 85.98%.
Only `rt-display-blockified` has different saved and fresh scores. It
still fails both comparisons. Its saved report remains in place.

### Lambda host and Radiant layout

- **D9.5.6v2 / D10.1.7**. Previously the local snapshot host stopped at
  `setup` and returned a tree missing all 12 `line-spacing` samples.
  The [local harness](../../lambda/module/radiant/script_runner.cpp) runs
  setup callbacks, explicit completion, async steps and serialized promise
  tests. Cleanup runs after success or failure. Pending steps and promise
  cleanup keep the existing bounded readiness wait active. Only an actual
  reftest barrier requests `TestRendered`. The host does not add a report
  tree. Unconfigured pages keep the existing synchronous snapshot path.
  This is a local layout adapter with a subset of the WPT harness API.
- The [host regressions](../../test/test_radiant_document_gtest.cpp)
  exercise failed assertions, early `done()`, deferred steps, twelve
  animation frames, cleanups and a visibility cycle. Both existing explicit
  readiness tests, all five `LocalWptSetup*` cases and all 43 hosted Ruby
  controls pass. The three intentional failures reach the result callbacks.
  `text-input-block-size.optional` ran 28 steps without cleanup support
  before the fix. Each step previously threw after rotating the input.
  The writing-modes gate again accepts all 1,980 documents, including
  156 partials.
- **D9.1.1v4 / D9.1.3v2**. A space between two readings was flowing once
  as base content and again in the annotation line. With two hidden empty
  readings, the base line subtracted the space from the next 20 px Ahem
  glyph. Its width was zero. The normalized model now assigns the separator
  to the annotation level alone under [CSS Ruby §2.5](https://drafts.csswg.org/css-ruby-1/#white-space).
  The new native test verifies a 20 px advance on both layout paths.
  All 23 dynamic Ruby tests pass, including the visible reading control.

### All 18 CSS sizing changes

Enabling the missing setup protocol exposed later fixture mutations.
Each row below was compared with the original reference and a separate
Chromium capture. The approved reference update followed that investigation.

| Pages | Cause and control |
|---:|---|
| 16 | The `stretch` inline and block size cases switch to `border-box` on their second pass. This covers both axes for `001`, `002`, `003`, min and max, plus the tentative alias, alias min and alias max cases. All match the final browser rectangles. |
| 1 | `stretch/block-height-008` runs a second pass with RTL containers. The old capture shows the initial direction. The current element, span and text comparisons are all 100%. |
| 1 | `contain-intrinsic-size/auto-012` previously stopped at y = 8 px. After reaching `done()` the box was at y = 80,008 px but measured 52 × 53 px. Four assertions failed. Under the approved [CSSWG #7807 ruling](https://github.com/w3c/csswg-drafts/issues/7807) a visible size-contained box updates its memory. While skipped it retains the last committed inner size. The final border box now matches Chromium at 152 × 153 px. All four failures cleared. |

See [Cascade §3.16](../radiant/Radiant_CSS_Cascade.md) and
[`RememberedContainmentSizesBelongToCommittedSelectedViews`](../../test/test_css_animation_gtest.cpp).
All 187 CSS animation tests and all 776 sizing comparisons pass.

### Capture provenance and remaining work

With separate permission for `lambda-test` maintenance, ran
`extractLayoutFromFile` twice into separate directories using Chromium 152
at 1200 × 800. Each of the 36 updated full JSON files was byte-identical
between runs. The 18 Ruby captures remove generated report content.
The 18 sizing captures reflect final script state. The existing resolver
selected each original for only one WPT document. Regenerated its compact
sibling with `compactBrowserReference` where present (18 sizing files).
No Linux or standards overrides, test sources, thresholds, exclusions or
clock settings changed.

Under `temp/ri-five/`, `verified-references/manifest.json` records input,
capture and output hashes, with sibling `before/` and `after/` copies.
`sz54fresh/`, `sz57fresh/` and `sz57-solo.log` separate host readiness,
size containment and assertion results. Compare `comparison57.json`
with `comparison58.json` and the independent `ruby58-fresh.json`.

The 64 failures include 40 with differing computed roles, 1 with a report
and a floated reading, and the 23 M36 cases. The role substitution probe
still matches 13 of 39 comparable documents, and 13 of the original 39
local pairs still paint identical pixels. Neither control counts toward
the 148. Preserve CSS Ruby roles, hidden readings, native zero-size base
geometry, float exclusion and coordinated breaking where required. Other
differences remain unresolved.

Six files have a lower component score than M34. Five are in M36's
table. `ruby-overhang-no-overlap` now passes. The sixth,
`ruby-box-generation-002`, goes from 75% to 54.95% on elements and from
84.35% to 80.39% on text. The independent reading separator shifts the
first two base containers 8 px right to x = 37.5 and 59.7 px, within
1 px of Chromium. Later mixed-role columns still diverge. The paired image
differs in 11,645 pixels, previously 11,426. See `raw54/`, `raw58/`,
`role58-results.json` and `reftest58/results.json`.

<a id="m38"></a>

## M38 — Missing bases, replaced children and level containers

**Checkpoint 2026-12-28.** Both executables still match 148 of 212
documents. The standalone run against independent Chromium 152 captures
has the same total. All 119 original matches and the 29 M37 gains remain.
The comparator reports 64 mismatches, no skips and no execution errors.
The six documents with lower component scores than M34 remain visible.
No reference changed in this step.

### Layout and paint

- During bidi reordering, a column with no base text lost its advance
  before the next real base. For example, in a 20 px Ahem line with two
  10 px readings separated by a space, the next base started at 50 px
  instead of 60 px. The line now retains the missing base advances in
  its layout arena. A separator already placed on the annotation line
  stays out of the base bidi run (**D5.5.1 / D5.5.3 / D9.1.3v2**).
  The regression covers initial and retained layout. All 112 combinations
  of leading and intervening gaps and bidi contexts preserve both edges.
- [CSS Display §2.4](https://drafts.csswg.org/css-display-3/#layout-specific-display)
  separates computed internal roles from the inline boxes used by
  replaced elements. A text control styled as a table header group forced
  a full-width block inside a base. The first Ruby in
  `ruby-layout-internal-boxes` now measures 42.9 × 16 px, compared with
  1200 × 49 px before and 42.88 × 16 px in Chromium. Snapshots and CSSOM
  retain the computed keyword. The repair covers replaced Ruby internals
  and native widgets with table-internal display.
- Applying the table change to embedded content also moved an iframe
  onto the preceding text line. The baseline and two fresh Chromium
  runs put it at (8, 26) instead of (244.4, 8). A separate matrix of
  11 element types and seven display values reproduced the difference
  between controls and embedded content. Retain the existing table
  handling for the latter. This limits the scope of the Display §2.4
  repair. All 57 table comparisons pass.
- [CSS Ruby §3.3](https://drafts.csswg.org/css-ruby-1/#box-style)
  excludes margin, border and padding on base and annotation containers.
  The inline layout and paint paths now consult the same edge applicability
  rule. `ruby-box-model-001` reports 58 px for the first two level boxes,
  previously 258 px. The regression switches between the container and
  unit roles twice, checks computed padding and measures the painted border.
  Within each of PNG, SVG and PDF the styled level and the undecorated
  control have identical pixels. The individual units retain the red border.

The three new dynamic tests are
`RubyBidiPreservesColumnsWithAnonymousEmptyBases`,
`RubyReplacedChildrenUseInlineBoxesForInternalDisplay` and
`RubyLevelContainersIgnoreEdgesWithoutChangingUnitStyles`.
Under `temp/ri-five/`, see `r59pre.log`, `r62pre.log`, `r63pre.log`,
`r64pre.log`, `r65.log`, `bidi64.log`, `origin64*.log`, `table64.log`
and `edges64.log`. The diagnostic matrices and renders are separate from
the imported tests.

### Results and limits

| Document | Element match, M37 → M38 | Text match, M37 → M38 |
|---|---:|---:|
| `ruby-bidi-002` | 44.23% → 51.92% | 50% → 55.26% |
| `ruby-layout-internal-boxes` | 5.77% → 41.87% | 34.01% → 62.54% |
| `ruby-layout-internal-boxes-ref` | 4.80% → 41.90% | 37.97% → 62.54% |
| `ruby-dynamic-removal-004-crash` | 16.67% → 33.33% | 100% → 100% |

The mean element, span and text scores across all pages are 83.06%,
95.64% and 86.25%. In the diagnostic display substitutions, 13 of the 39
comparable documents match. In a separate set of 39 authored pairs,
13 still paint identical pixels. Four of the five `ruby-box-generation`
pairs have fewer pixel differences. The first pair rises from 9,542 to
10,724 differing pixels and `ruby-bidi-002` from 7,725 to 7,787.
See `comparison64.json`, `ruby64-fresh.json`, `rubylambda64.json`,
`raw64/`, `role64-results.json` and `reftest64/results.json`.

The browser extractor shadows a named element on
[`ruby-line-breaking-003`](../Radiant_Issue_Ledger.md#ri-380).
Clean Chromium and Radiant both complete the width changes and wrap the
first paragraph to four lines. The second paragraph with explicit base
containers measures 96 px in Radiant and 24 px in Chromium. Keep this
comparison open. The M36 adjacency control also remains significant.
In `rbc-rtc-basic-001-ref`, the sole element difference is the reading
over the nonbreaking space. Chromium aligns it with its neighbor even
when the bases belong to separate Ruby elements. Retain the M23 stacking
rule, including for atomic neighbors.

The final native run passed 1,293 tests with one live MIDI skip and two
disabled tests. The integrated Radiant run recorded 8,271 passes, 288
accepted partial matches, 20 skips and zero failures. The Lambda run
passed 5,329 tests with six skips. All 28 focused native and 72 hosted
tests passed. Both dimension checks and the generated name inventory
passed. The separate duplicate checker is blocked by the
[missing tile marker](../Lambda_Issue_Ledger.md#radiant-duplicate-check-tile-replay).
See `native18.log`, `baseline16.log` and `lambda-final4.log` in the same
evidence directory. The full Ruby comparison remains outside that gate.

<a id="m39"></a>

## M39 — Anonymous Ruby containers

**2026-12-28.** An authored `ruby-text` box could flow directly on the base
line when its parent had ordinary display. With Ahem at 20 px and line
height 40 px, the original loose reading started at y = 10 px and the
wrapped control at −10 px. The six explicit-font pairs in
`temp/ruby-m33/orphan-leading-probe.html` now agree. The change preserves
the ordinary UA display of an HTML `rt` outside Ruby.

### Formatting and ownership

- Under **D5.5.1 / D5.5.3 / D9.1.3v2**, the formatter represents the
  generated box by a source range. The line retains its interval and
  advance in the pass arena. Normalization and column measurement borrow
  scratch storage. No generated DOM parent or retained scratch pointer is
  needed. The document root, block flow, ordinary inlines and complete
  `display:contents` projections use the same grouping.
- [CSS Ruby §2.2](https://drafts.csswg.org/css-ruby-1/#box-fixup) governs
  grouping and discarded spaces. A 20 px base paired with a 40 px reading
  occupies one 40 px column in both intrinsic and used layout. Font and
  display changes give 40, 60, 20 and 40 px across four passes. Repairing
  table structure before collecting level children prevents a stale list
  of cells in `ruby-inlinize-blocks-003`.
- [CSS Ruby §3](https://drafts.csswg.org/css-ruby-1/#ruby-layout)
  governs the separate reading line, common wrap opportunities and bidi
  isolation. A generated container contributes one advance per line. The
  line positions the reading against its base even if a taller sibling
  arrives later. Empty units keep their column origin when bounds are
  computed again. The earlier extra line-height estimate is removed.

### Reproduction

The focused tests live in
[test_layout_dynamic_gtest.cpp](../../radiant/test/test_layout_dynamic_gtest.cpp).
The failing controls are in `temp/ri-five/r67pre.log`, `r69pre.log`,
`r70pre.log`, `r71pre.log` and `r73pre.log`. They cover initial and
retained geometry, original node identities, projected children,
recomputed styles, selected text intervals, an empty base and a reading
directly under the document root. Both root styles now position the
reading at −10 px. The iframe adoption page completed another 100
consecutive loads in `repeat73.log`.

### Nested and generated readings

An outer isolate counted only the 20 px text in a nested 60 px run.
Its following character overlapped the inner reading. The selected
line now includes an empty base's allocated width. The inline owner
also aligns its generated readings before its parent measures the
stack. In the two-level Ahem control, the outer reading moves from
y = −30 to −10 px, directly above the inner reading at y = 10 px.
Both fixes preserve selected source text intervals on retained layout.
See `r74pre.log`, `r74.log` and `probe74.cjs`, which checks two Chromium
samples for equality before writing `probe74.json`.

Under [CSS Ruby §2.4](https://drafts.csswg.org/css-ruby-1/#visibility),
auto-hiding compares paired box text. When a pseudo-element itself
forms a reading, its generated children supply that text. Previously
the DOM collector omitted the entire pseudo-element and hid it as
equal to an empty base. Both `::before` and `::after` now move the
following character from x = 20 to 60 px. DOM `textContent` remains
`Q`. See `r76pre.log`, `r77.log` and `pseudo77.json`.

### Results

Both binaries give the same 148 full matches, 64 mismatches and zero
errors on the 212 documents. The standalone comparison also gives 148
against the separate fresh captures. No component score fell since M38.
The means across all documents are 83.68% for elements, 96.18% for spans
and 86.75% for text. The six documents with lower scores relative to M34
remain as recorded in M36 and M37. M39 makes no reference changes.

| Page | Element match, M38 → M39 | Text match, M38 → M39 |
|---|---:|---:|
| `ruby-layout-internal-boxes` | 41.87% → 96.80% | 62.54% → 98.63% |
| `ruby-layout-internal-boxes-ref` | 41.90% → 97.04% | 62.54% → 98.63% |
| `ruby-intra-level-whitespace-003` | 22.22% → 44.44% | 33.33% → 66.67% |

The 56 temporary horizontal controls compare loose children to the
same content wrapped explicitly. Their visible element rectangles agree
and their two 1200 × 4800 RGBA images differ by zero pixels. The
independent Chromium runs agree with one another. Chromium gives
`inline` to the controls requesting `ruby-base`, `ruby-base-container`
and `ruby-text-container`. Its own loose and wrapped versions agree in
19 of the 56 controls. The native tests retain those CSS roles as
requested. The control counts do not enter the standalone total.

Of the original 39 authored pairs, 13 remain pixel identical.
`ruby-intra-level-whitespace-003` now differs in 1,559 pixels, up from
32. The test explicitly gives its generated units Ruby roles, while
their counterparts in the reference compute to ordinary inline boxes.
Setting the corresponding roles and inherited reading font on a
temporary copy of the reference reduces the difference to zero with
both default and fixture fonts. The original documents are unchanged.

Evidence under `temp/ri-five/` includes `comparison77.json`, `raw77/`,
`ruby77-fresh.json`, `rubylambda77.json`, `matrix77.json`,
`paint77-{0,1}.png`, `probe74.json`, `role77-results.json`,
`reftest77/results.json` and `pseudopair.log`. The 34 focused native,
72 hosted and 57 CSS table checks all passed. The native gate passed
1,299 tests with one live MIDI skip and two disabled performance tests
(`native20.log`). The integrated Radiant baseline passed with 8,271 full
passes, 288 accepted partials, 20 skips and zero failures out of 8,579
(`baseline18.log`). Both dimension checks and the generated name check
passed. The separate duplicate checker still stops at the
[obsolete tile exclusion](../Lambda_Issue_Ledger.md#radiant-duplicate-check-tile-replay).

### Accounting for the 64 raw mismatches

The following groups partition the files at M39. Each `-ref` is a
separate comparison. The display experiment uses a temporary sheet and
leaves the primary result untouched. It changes only roles for which
Chromium and Radiant have different computed display values. Neither
that experiment nor a local paint match establishes browser parity.

| Count | Files and evidence |
|---:|---|
| 13 | Match after the display substitution. Both `block-ruby-003` files, `rb-display-001`, the three `root-*` files, both `ruby-dynamic-removal-001` files, `ruby-inlinize-blocks-001`, `-004`, `-005`, `ruby-intra-level-whitespace-003-ref` and `ruby-line-break-suppression-002`. |
| 8 | Both files for each of `block-ruby-001`, `-002`, `-004` and `-005`. After substitution the first block of `-001` is 34 px high versus 26 px. Preserve the complete block envelopes required by `RubyInlineLeadingAndBlockEnvelopesUseTheSameSourceFontBoxes`. Both `-004` and `-005` pairs paint identically within Radiant. Grid, wrapping and empty-level differences remain. |
| 7 | `ruby-box-generation-001` through `-005` and both `ruby-box-model-001` files. The generation tests still show spacing differences. With substituted roles the first Ruby in `-001` measures 508.4 px versus 532.39 px. Both native box-model images match, including the M38 suppression of decorations on level containers. |
| 6 | `rbc-rtc-basic-001`, `ruby-001`, `ruby-bidi-002`, both `ruby-dynamic-insertion-001` files and `ruby-intra-level-whitespace-003`. Residuals include font boxes, whitespace across segments, 4 px between two empty readings and the generated-content control above. |
| 5 | Both `ruby-layout-internal-boxes` files, `ruby-line-break-suppression-001`, `-003` and `ruby-line-breaking-003`. Table/widget geometry and forced break handling still differ. The last capture is also affected by [RI-380](../Radiant_Issue_Ledger.md#ri-380). |
| 1 | `ruby-dynamic-removal-004-crash` has different visible source trees after iframe adoption. The two lists cannot be paired for the display experiment. |
| 1 | `rt-display-blockified` has both an old report and a real float difference. Fresh Chromium lays the floated reading out as an inline block. Keep the saved reference. |
| 23 | [M35](#m35) identifies the eight zero-font base gaps, four hidden readings, two internal floats, two CJK intrinsic sizes, two parallel breaks and five other geometry differences by file. Those groups are unchanged. |

The first six rows cover the 40 computed-role differences. In 26
comparable documents, matching the display declarations alone still
leaves geometry differences. Keep those unresolved components visible.
The formatting work here covers complete horizontal source groups.
It does not establish equivalence for a range beginning or ending
partway through a mixed `display:contents` subtree, arbitrary spanning
columns, or all vertical and bidirectional wrapping.

**Empty reading separators.** The two `ruby-dynamic-insertion-001`
documents request a space between surrounding letters. In the affected
rows Chromium assigns the 4 px separator to the second empty `rt`. In
Radiant, both empty readings pair with empty bases and auto-hide. The
collapsible separator is then alone on the reading line and trims away.
The resulting missing gap remains visible in the comparison.

A 20-case Ahem control repeated in Chromium distinguishes this from a
missing text node. With two visible 10 px readings and a 20 px space,
Chromium reports a 30 px column group and a 20 px second reading.
Radiant reports 40 px with the separate 20 px gap required by
`RubyInterAnnotationSpaceBelongsToTheReadingLine`. With two empty
readings and surrounding text the group measures 20 px versus 0 px.
With preserved spaces both groups measure 20 px, but only Chromium
assigns that width to a reading. A lone group without surrounding
letters measures zero in both. Keep the native hiding and separate
level rules. [M40](#m40) resolves the empty-reading case. See
`empty78.py`, `empty78browser.cjs`,
`empty78browser.json` and `empty78.json` under the evidence directory.

<a id="m40"></a>

## M40 — Empty readings, retained containers and control baselines

**Checkpoint 2026-12-28.** Both executables now match 150 of the 212
documents. The standalone run still exits 1 with 62 mismatches, no
skips and no execution errors. The original 119 passes all remain.

| Comparison of the same layout output | Full | Mismatch |
|---|---:|---:|
| Original references, before approved maintenance | 132 | 80 |
| Saved references after M37 | 150 | 62 |
| Independent Chromium 152 captures | 150 | 62 |

The original reference check replays the 18 affected files from the
`before/` archive. It first verifies that replaying each corresponding
`after/` file reproduces all three recorded scores. See
`original-scores.cjs`, `original-scores82.log`, `initial-refs-82.json`,
`comparison82.json`, `ruby82-fresh.json` and `rubylambda82.json` in
`temp/ri-five/`. No references or comparison settings changed in M40.

### Findings and repairs

- **[FT-20](../radiant/Radiant_Design_Font_Text.md#20-separators-between-empty-ruby-readings-2026-12-28)**.
  The user chose Chromium's handling of separators between empty readings.
  Previously the space occupied a reading line by itself and was trimmed.
  The normalizer and text edge queries now put it on the base line and
  pair it with the following empty reading. Its source rectangle remains
  on the base. The column supplies width to the second reading while its
  height remains zero. Pairing retains the base's font strut on an otherwise
  empty line. With a 20 px Ahem base, the minimum and maximum widths of the
  three-character control are 20 and 60 px. A 40 px line wraps before the
  last letter. See `r81pre.log`, `r82pre.log`, `r82.log` and
  `RubyEmptyReadingSeparatorSharesTheFollowingColumn`. Both
  `ruby-dynamic-insertion-001` documents go from 95.56% to 100% on elements.
- **D5.5.1 / D5.5.3**. Suppressing an entire annotation line left its
  explicit container with its old 37.8125 × 23 px extent. A fresh empty
  container had no observable box at its column. Both now keep a zero-size
  inline at the base edge. Restoring the reading restores its size.
  See `r80pre2.log` and `RubyEmptyAndCollapsedLevelsKeepTheirSourceOrigin`.
  The two visible source lists in `ruby-dynamic-removal-004-crash` now
  include `plaintext`. The document height changes from 171 to 174 px
  and 100 consecutive standalone loads pass (`repeat82.log`). The body and
  iframe displays still differ.
- **D9.1.3v2**. A text input with an inline-table display used its native
  control for layout and then requested a row baseline during alignment.
  Both passes now use the same content decision. In the 42 px line control
  the input starts at y = 12 px in place of 7 px, inside and outside Ruby.
  See `input79browser.json`, `input79after.json`, `r79pre.log` and
  `RubyInlinifiedTableInputKeepsItsTextBaseline`. The element rates for
  `ruby-layout-internal-boxes` and its reference rise from 96.80% and
  97.04% to 97.78% and 97.83%.

### Remaining comparisons

The [M39 inventory](#accounting-for-the-64-raw-mismatches) still applies
after removing the two dynamic-insertion documents. Of the 62 remaining,
38 differ in computed Ruby roles, one has an old report and a float
difference, and 23 have the other differences identified in M35.
The temporary display substitutions bring 13 of 38 to a full match.
The iframe page can now be paired, though its replaced frame still
uses an inline block. The remaining 25 have additional differences.
The 39 local paint comparisons have unchanged pixel counts, including
13 exact pairs. See `roles82.log`, `role82-results.json` and
`reftest82/results.json`. No component score decreased since M39.
Mean element, span and text rates are 83.73%, 96.18% and 86.75%.

Two Chromium runs agreed on all 61 additional controls. Of these, 55
match the containing block size and the Ruby and reading x coordinates,
widths and heights. The six differences cover three combinations with
visible text, a matching reading, an atomic child and an explicit level
whose display Chromium ignores. Keep the native rules for these groups.
See `sep82.html`, `sep82.cjs`, `sep82browser.json` and `compareSep82.log`.
These controls are separate from the 212 comparisons.

<a id="m41"></a>

## M41 — Completed line positions, font metrics and browser capture

**Checkpoint 2026-12-28.** The standalone and Lambda runs each match
**150 of 212** saved references. The same 150 match a new standalone
comparison with all 212 Chromium 152 captures. The original references
give 132 matches, including all 119 initial matches. The standalone
command exits 1 with 62 mismatches, no skips and no execution errors.
The saved and fresh results differ in component scores only on
`rt-display-blockified`, which still has its original report and a real
float difference. The browser controls and temporary display substitutions
below do not count toward the total.

### Native fixes

- **FT-20 / D9.1.3v2**. In a 40 px row the space between two empty
  readings finishes on the first line. Closing the inline used the next
  line's strut and moved its origin from y = 20 to 80 px. Both closing
  paths now retain the completed fragment. All six narrow or intrinsic
  widths that exposed this error agree with Chromium on the container's
  y coordinate. Of the 61 controls in M40, 55 agree on the container
  rectangle and the readings' widths, heights and x positions. Of those,
  29 also agree on every empty reading's y coordinate. The native
  zero-height reading stays anchored at the base edge.
- A zero-font reading can contain a visible inline block despite having
  no line height to stack. The content check for line metrics now includes
  that child. A 50 px child leaves the 20 px physical base intact with
  zero line height. An empty reading leaves the row at 0 px. This retains
  the existing native overflow rule. In a separate first-row control
  Chromium reserves 60 px, Radiant 20 px. Both subtract an adjoining
  8 px margin from that requirement.
- [CSS Text §8.5](https://drafts.csswg.org/css-text-4/#text-spacing-trim-property).
  A closing and opening pair can require an ink offset in the fallback
  face. Continuous and styled text now use the same offset. An ordinary
  soft wrap recalculates the opening's advance on its new line. A
  nonwrapping span retains its pair context. Initial verification found
  nine regressions from fragmenting every pair. The half-width orientation
  font needs no offset and the primary Noto face already supplies pair
  spacing. Only a nonzero fallback offset needs a new paint origin.
  The three affected suites now meet all 630, 980 and 1,980 requirements.
- [HTML rendering §15.3](https://html.spec.whatwg.org/multipage/rendering.html#the-css-user-agent-style-sheet-and-presentational-hints).
  The adopted `plaintext` element was still 13 px too low after matching
  display roles. The preformatted block defaults now cover `pre`, `listing`,
  `xmp` and `plaintext` together. Inlinification preserves the monospace
  font, whitespace and one-em margins. All four controls measure y = 47 px
  within a row beside a 60 px inline block. In the unmodified adoption
  page Chromium ignores the requested annotation-container display.

### Capture and remaining differences

The [RI-380 repair](<../Radiant_Issue_Ledger (fixed).md#ri-380>) lets
Chromium perform the same three width changes as the Lambda host
(**D9.1.3v2 / D10.1.7**). All 23 element rectangles agree between two
clean and two extracted captures. Of the 212 recaptured documents, only
`ruby-line-breaking-003` changed. Its element score rises from 0% to
52.17% and its text score rises from 0% to 62.5% against the corrected
capture. The 18 previously refreshed Ruby files and 18 sizing captures
remain byte-identical on recheck. The reference audit covers 37 pages
and 55 files including the 18 compact sizing references.

The first paragraph wraps to four lines in both engines. With adjacent
isolates, Chromium fits the second into one 24 px line by overflowing the
40 px container. Radiant uses four lines totaling 96 px. Two Chromium runs
on 12 reductions isolate the same difference with either `isolate` or
`embed`, even outside Ruby. All four `normal` controls agree at 96 px.
This result is independent of the unsupported display declarations.

Of the 38 computed-role differences, 14 now match in the display-only
diagnostic, including the iframe adoption case. The 24 with further
differences are the eight block pages, seven box-generation and box-model
pages, four remaining font and whitespace pages and five internal-box or
line-break pages in the [M39 inventory](#accounting-for-the-64-raw-mismatches).
The two dynamic-insertion documents already pass without substitutions.
The other 24 raw mismatches are the 23 cases in M40 and the floated
reading with the old report. In 192 additional controls, 135 following
inline origins match. The rest concern separators around readings.
Keep [CSS Ruby §2.1](https://drafts.csswg.org/css-ruby-1/#box-fixup)
and [§2.5](https://drafts.csswg.org/css-ruby-1/#white-space) for visible
readings. FT-20 covers only the empty pair.

The adjusted element, span and text means are 83.98%, 96.18% and 87.04%.
Six documents have a lower component than at the start, the same six
recorded in M36–M37. All 56 horizontal
pairs still agree in layout and paint. Thirteen of the separate 39 authored
reftest pairs paint identically, with unchanged pixel counts since M40.

### Verification

The native gate passed 1,306 tests, with a live MIDI skip and two disabled
performance tests. The focused runs passed 63 native and 184 hosted tests.
The final integrated gate passed with 8,271 full passes, 288 accepted
partials, 20 skips and zero failures across 8,579 checks, including all
776 CSS sizing tests (`baseline21.log`). The 212-page standalone Ruby
suite remains outside the integrated gate.
All 57 table comparisons passed and 100 repeated iframe adoptions completed.
The two dimension checks and the generated name check passed. The separate
[duplicate check](../Lambda_Issue_Ledger.md#radiant-duplicate-check-tile-replay)
still stops at the obsolete tile exclusion.

Evidence is under `temp/ri-five/`. The following files separate the original
data, verified maintenance and diagnostics.

| Check | Files |
|---|---|
| Saved, fresh and pre-maintenance scores | `comparison89.json`, `ruby89-fresh.json`, `rubylambda89.json`, `initial-refs-89.json`, `raw89/` |
| Per-page accounting | `verify89.py`, `review89.json`, `role89-results.json`, `reftest89/results.json` |
| Chromium evidence | `verified-references/manifest.json`, `break61.json`, `browser86/wpt/`, `browser86b/wpt/`, `captures86/verification.json` |
| Wrap and font controls | `wrap83watch.log`, `sep89-all-diffs.log`, `seam85browser.log`, `pairProbe89-all.log`, `atomic84.log`, `plain88browser.json`, `plain88after.json` |
| Whitespace and isolates | `trail85browser.json`, `trail85.json`, `isolate90browser.json`, `isolate90.json` |
| Tests | `r89.log`, `bidi89.log`, `native23.log`, `reg89-*.log`, `table89.json`, `repeat89.log` |

<a id="m42"></a>
## M42 — Minimum widths and empty base positions

**2026-12-28.** The standalone executable and Lambda each match **152 of
212** saved pages. The standalone run against fresh Chromium 152 matches
the same 152 pages. There are 60 mismatches, no skips and no execution
errors. The comparator still exits 1. Against the original references,
134 pass, including the original 119. The other 18 gains use the verified
captures in M36 and M37. No reference, tolerance or exclusion changed here.

### Minimum width across scripts

The two failing minimum widths in `ruby-intrinsic-isize-001` and `-003`
both involve four Japanese characters with text before and after the
Ruby. Ordinary inline measurement allowed a break at each ideographic
boundary. Under [FT-21](../radiant/Radiant_Design_Font_Text.md#21-minimum-width-at-an-inline-ruby-boundary-2026-12-28),
the first and last segments share their minimum contributions with the
adjacent unbroken text. With 16 px characters the undecorated minimum is
32 px. With the two 1 px borders, the measured widths change from 18 to
34 px and from 58 to 74 px respectively. Both pages reach 100% on all
three components. These are the only component changes since M41.

The existing boundary walk finds the outer Ruby, a closing reading and
explicit breaks while it finds the base character. The minimum accumulator
receives the whole measured group even when the first source is a
`wbr`. Normal text flow still owns the fixed-width breaks. The font,
wrapping mode and CSS Ruby roles remain on their original nodes
(**D5.5.1 / D5.5.3 / D9.1.3v2**).

The table counts independent width controls within 0.1 px of Chromium,
including the fixed widths where present. Each browser matrix ran twice.
All 500 fixed-width controls retained their line heights, wrapping and
relative descendant geometry. A zero-size break marker rooted at the
document origin stays at that origin when its row moves.

| Controls under `temp/ri-five/` | Before | M42 | Total |
|---|---:|---:|---:|
| `iso91` with Ruby, spans, isolates and decorations | 438 | 513 | 616 |
| `min94` with Japanese and Latin text, readings and break styles | 824 | 1,224 | 1,440 |
| `edges99` with explicit opportunities and local styles | 1,254 | 1,899 | 1,920 |
| `styles101` with wrap and bidi declarations on the Ruby | — | 789 | 882 |

The first matrix matches all 28 minimum widths for each of plain Ruby,
Ruby with `unicode-bidi:normal` and decorated Ruby. Six previously
matching widths with explicit `unicode-bidi:isolate` now differ.
Chromium computes ordinary Ruby to `normal`. The native
`RubyIsolationIsComputedAndInheritedAcrossDisplayChanges` requires
isolation for both inputs. Six more controls differ when an ideograph
ends with U+200B inside a local `overflow-wrap:anywhere` run. The
controls also retain differences involving wide readings, overhang and
changes of wrapping mode. These controls remain separate from the 212.

### Empty columns and inline struts

- When the first reading supplies the line's source, counting both
  its run and the absent base's placeholder moves the run by its own
  width. Both bidi passes now use the same scope decision. All 36
  affected left-to-right block and grid controls agree with Chromium.
  Across the whole 168-row matrix, exact rectangles rose from 79 to 126.
  Mixed right-to-left columns still differ.
- An empty decorated inline retained its old origin, so each refresh
  added the margin again. A 27 px edge advanced to 55, 62 and 69 px.
  Column publication now starts at the allocated edge. Initial placement
  and final alignment both use the content area for the inherited base.
  With an empty inline child, its strut anchors the column before the
  final height becomes available. A `wbr` has no such strut. Keeping
  that distinction restored `word-space-transform-011` and `-012`.
  All 120 decorated controls now match on x and width, up from 96.
  Complete rectangle matches rose from 63 to 96.
- Two independent matrices tested the outer inline rectangle of a nested
  reading. In a 20 px Ahem example Chromium reports the union of four
  fragments, 40 px high. At 19 or 21 px reading size, or with a background
  on the span, Chromium reports 20 px. With the background, the glyphs
  remain at the same positions. The native outer inline keeps its own
  font box. This bears on `ruby-001`, `ruby-intra-level-whitespace-003`
  and the internal-box pages. It does not establish identical rendering.

<a id="m42-remaining"></a>
### Remaining comparisons

The [M39 inventory](#accounting-for-the-64-raw-mismatches) now excludes
both dynamic insertion and both minimum-size pages. In two clean runs,
Chromium 152.0.7977.42 rejected `ruby-base`, `ruby-base-container` and
`ruby-text-container` in `CSS.supports`. It accepted `ruby`, `block ruby`
and `ruby-text`. The following counts partition the raw failures.

| Pages | Observation |
|---:|---|
| 14 | All geometry components match with the browser roles in a separate diagnostic. This includes the adopted iframe in `ruby-dynamic-removal-004-crash`. Its replaced inline uses an inline-block box in the native output, and all five rectangles agree. |
| 24 | The same role diagnostic leaves additional differences on eight block pages, seven box generation or box model pages, four basic, bidi or whitespace pages, two internal-box pages and three line-break pages. See M38–M41 and the nested-reading evidence above. [CSS Ruby §2.2](https://drafts.csswg.org/css-ruby-1/#box-fixup) converts forced breaks inside annotations. The older line-break references also suppress breaks in bases. |
| 8 | The M33 native envelope test requires contact with the base. Chromium leaves a gap that varies with half-leading. |
| 4 | `collapse-trailing-whitespace` and its reference, `ruby-autohide-004` and `ruby-text-collapse` expose readings that native tests require hidden. |
| 4 | Both `ruby-float-handling-001` pages, `empty-ruby-text-container-float` and `rt-display-blockified` disagree on float placement or exclusions. See M31, M32 and M35. |
| 2 | Both `ruby-intra-level-whitespace-002` pages break without a parallel opportunity in the reading. Keep the shared breaks required by [CSS Ruby §3.4](https://drafts.csswg.org/css-ruby-1/#line-breaks). |
| 4 | `break-spaces-crash` retains five lines instead of Chromium's three with an empty reading. In `rbc-rtc-basic-001-ref` the reading above the nonbreaking space stays at its own base. `ruby-bidi-002-ref` and `ruby-inlinize-fieldset-crash` differ on separators around visible readings. M35–M41 document the controls. FT-20 covers an empty pair. |

All 56 paired horizontal controls agree in layout and paint. Of 39
separate authored reftest pairs, 13 paint identically. The two
minimum-width references use ordinary spans. Following the browser on
each document changes the differing pixel counts from 4,463 to 4,243
for `-001` and from 5,192 to 6,625 for `-003`. The standalone test
compares each document with its own browser capture.

### Empty bidi scope before an atomic inline

Only the empty `rbc` misses the element tolerance in the two
`block-ruby-005` documents. At x = 8 px Radiant reports a 24 px font
box starting at y = 169 px. Chromium reports a zero-size box at y = 180 px.
The discrepancy persists with ordinary inline display and outside Ruby.

In two runs of 2,016 controls Chromium produced this empty box in 150
cases. A leading undecorated empty span establishes a bidi scope. The
following atomic inline overflows the available width and a wrap is
allowed at its start. An empty span with `unicode-bidi:normal` keeps
its height, as does a span followed by a fitting child or protected by
`nowrap`. With a centered line the empty box remains at the center
while the overflowing child begins at the start edge.

Radiant's `has_following_content` checks only `CSS_VALUE_INLINE` when
deciding whether to contribute a leading empty inline's font metrics.
In a separate reduction the 20 px strut next to a fitting 10 px
inline-block leaves the line only 10 px high. Using the shared inline-level
predicate alone repairs that reduction. It also enlarges the line in
the overflowing case and lowers both `block-ruby-005` element scores.
The trial and regression stay separate in
`temp/ri-five/fitting-strut104.patch`. **FT-19** covers the occupied
line. The open ruling concerns the empty fragment before a soft wrap
([CSS Text §5.1](https://www.w3.org/TR/css-text-3/#line-break-details)).
See `empty103browser.json`, `edge104browser.json`, `r104pre.log`,
`r104.log` and `ruby104.json`. The R108 rerun reproduces all M42 scores
without this trial.

### Correcting the per-page scores

The [RI-381 repair](<../Radiant_Issue_Ledger (fixed).md#ri-381>) in
`lambda-test` preserves a zero text score in both JSON formats. On the
current outputs the affected pages are `empty-ruby-base-container`,
`ruby-align-002`, its reference, `ruby-align-002a` and
`ruby-line-break-suppression-003`. The same five pages failed before
the repair. They also scored zero on elements.

The replay compared each archived layout tree from M34 through M42 with
the capture in effect at that milestone. All 1,908 comparisons reproduce
the old reports after accounting for the zero default. The text means
above use these measurements. A separate replay of M42 matched all three
reported components for each saved and fresh comparison. The archived
JSON reports from before RI-381 retain their original values.

Mean element, span and text scores are now 84.25%, 96.18% and 87.30%.
Six files have a lower component than M34. The two `block-ruby-003`
files and `root-ruby-ref` agree with the browser roles in the separate
control. The other three are `ruby-box-generation-001`, `-002` and
`break-spaces-crash`. See M36 and M37. No component declined since M37.

### Verification

Four new native regressions exercise initial and retained layout in
[test_layout_dynamic_gtest.cpp](../../radiant/test/test_layout_dynamic_gtest.cpp).
The focused runs passed 67 native and 184 hosted tests. All 57 table
comparisons and 100 consecutive adoptions passed. Both dimension checks
and the generated name check passed. The native gate passed 1,310 tests
with one live MIDI skip and two disabled tests.

The host [baseline list](../../test/radiant_baseline_cases.json) now
includes the iframe adoption test, five snapshot protocol tests and
two frameset replays (**D9.1.1v4 / D9.1.3v2**). All 207 document tests
and 339 UI cases passed. Adding these eight cases raised the integrated
Radiant count from 8,271 to 8,279 full passes, with 288 accepted partial
matches, 20 skips and zero failures. All 776 sizing cases and 630
JavaScript layout cases passed. Lambda passed 5,329 tests with six skips
and lambda-input passed 5,331 with one skip. All 11 layout harness tests
passed, including both Chromium extraction tests. The 212 standalone
Ruby comparisons are separate. The independent
[duplicate check](../Lambda_Issue_Ledger.md#radiant-duplicate-check-tile-replay)
still has the obsolete tile marker recorded in M41.

The last owner checks also cover the other four ledger repairs. The
shared grid measures 580 px with all 16 child rectangles matching
Chromium. Both independent grids measure 472 px. Across seven scroll
samples on the saved Nolla page the maximum hero opacity difference
was 0.000042 and the maximum translation difference was 0.006 px.
The live page was not remeasured. Nine mask exports passed the pixel
checks. The two [frame replays](<../Radiant_Issue_Ledger (fixed).md#ri-200>)
passed all 13 assertions in each of 12 runs. All nine online frame
and mask tests passed. The 55 changed reference files passed the original
and dual-capture hash audit again.

| Check | Evidence under `temp/ri-five/` |
|---|---|
| Before and after | `r95pre.log`, `r96pre.log`, `r97pre.log`, `r99pre.log`, `r100pre.log`, `r101pre.log`, `r101.log`, `bidi101.log` |
| Controls | `controlstats101.py 101`, `controlstats101.json`, `anno92browser.json`, `rect93browser.json`, `roleSupport101.json` |
| Saved and fresh | `ruby108.json`, `rubylambda108.json`, `ruby108-fresh.json`, `initial-refs-108.json`, `comparison108.json` |
| Per-page accounting | `verify102.py`, `review102.json`, `role102-results.json`, `reftest102/results.json`, `M42/remaining.csv`, `M42/comparisons.csv`, `M42/verified-scores.json` |
| JSON and historical replay | `json102pre.log`, `json102.log`, `scorecheck102.cjs`, `scorecheck102.log`, `history102.cjs`, `history102.json` |
| Regression gates | `native25.log`, `baseline24.log`, `baseline25.log`, `lambda-final6.log`, `input6.log`, `table108.json`, `repeat108.log`, `layout109.log` |
| Frames, grid, timeline and mask controls | `online11.log`, `frame-results108.json`, `frame-results108e.json`, `nested-row-subgrid-108.out`, `nolla-108.out`, `nolla-deltas105.json`, `masks108.log` |

<a id="m43"></a>
## M43 — Wrapping descendants and spaces between annotated words

**2026-12-28.** [RI-367](../Radiant_Issue_Ledger.md#ri-367) remains
open. Both executables match **152 of 212** saved pages. The standalone
run also matches 152 fresh captures and 134 original references. The
60 failures remain visible with zero skips and zero execution errors.
Every component on every page agrees with M42 in all four comparisons.
The display diagnostics and all 39 authored paint comparisons also
have unchanged results. No reference or threshold changed.

### Intrinsic sizes

The minimum run already knew where a descendant could wrap. The final
`nowrap` override replaced the run with the full unwrapped width even
when a child restored wrapping. With 20 px Ahem, the row
`前<ruby style="white-space:normal">一二三四</ruby>後` inside a
`nowrap` parent needs 40 px at min-content. It previously took 120 px.
Under [FT-21](../radiant/Radiant_Design_Font_Text.md#21-minimum-width-at-an-inline-ruby-boundary-2026-12-28)
and [CSS Text §5.5](https://www.w3.org/TR/css-text-3/#line-break-details),
the common parent still controls the breaks between siblings. A wrapping
child keeps its internal opportunities. Explicit `wbr` also survives
under the M12 rule. An unbreakable parallel reading still binds its base.

The base break plan measures a line with trimmed edges. Using those
edges for every column loses internal spaces on an unbroken line.
For example, `<ruby>AB <rt>x</rt>CD<rt>y</rt></ruby>` measured 80 px
at max-content but laid out at 100 px when given enough room. The same
failure occurred with the space at the start of the second base.
Intrinsic measurement now checks the surrounding base text and restores
the surviving separator before comparing the base and reading widths.
This also prevents subtracting a repeated space from a wider reading.
Two consecutive spaces separated by a reading collapse once under
[CSS Ruby §2.5](https://drafts.csswg.org/css-ruby-1/#white-space).
The source nodes and scratch columns stay local to the measurement
(**D5.5.1 / D5.5.3 / D9.1.3v2**).

### Independent controls

The table counts widths within 0.1 px of repeated Chromium 152 captures.
It excludes duplicate markup within each matrix by removing the row ID.
The two new matrices cover ordinary spans, Ruby, transparent wrappers,
visible and hidden readings, and spaces on either side of a reading.
These probes are separate from the 212 standalone documents.

| Matrix | M42 | M43 | Rows |
|---|---:|---:|---:|
| Wrap overrides and explicit breaks | 1,431 | 1,716 | 1,848 |
| Spaces between words | 536 | 698 | 936 |
| Latin and Japanese text | 1,224 | 1,310 | 1,440 |
| Local styles | 789 | 793 | 882 |
| Isolates and decorations | 513 | 513 | 616 |
| Explicit opportunities and edges | 1,899 | 1,899 | 1,920 |
| Total | 6,392 | 6,929 | 7,642 |

The 964 fixed-width rows retain every relative element and text rectangle.
In the word-spacing matrix the measured width also agrees with the end
of Radiant's own wide line in all 156 max-content cases and all 156
`nowrap` minima, up from 53 each. Chromium agrees with 115 and 121
of those widths respectively.

There are 542 newly matching widths and five lost matches. Four involve
`AB<rt>x</rt> CD<rt>y</rt>` inside a wrapping Ruby with a nonwrapping
parent and a following ideograph. The old minimum of 100 or 120 px left
the final 20 px character overflowing. Chromium breaks before that
character. Radiant now uses 60 px and breaks between the two annotated
words. The fifth case has two Ruby elements separated by spaces in the
base text. Chromium keeps both spaces and wraps the last word. Radiant
collapses them and keeps the outer text together at 180 px. The former
160 px row gave the second base only 20 px for two letters. Keep the
M19 common-owner and M24 whitespace rules. The separate 294 controls
in `edges114` reproduce the effect of moving a space across a reading.
The [empty bidi fragment](#empty-bidi-scope-before-an-atomic-inline)
in the two `block-ruby-005` pages still awaits a ruling.

### Verification

The two new [native regressions](../../radiant/test/test_layout_dynamic_gtest.cpp)
failed before the repairs on both fresh and retained layout. All 69
focused native and 184 hosted cases passed afterward. All 56 horizontal
pairs agree in layout and paint. All 57 table comparisons and 100 iframe
adoptions passed. The native suite passed 1,312 cases with one live MIDI
skip and two disabled tests. The integrated gate passed with 8,279 full
matches, 288 accepted partials, 20 skips and zero failures. Both cast
checks and the generated name check passed.

| Check | Evidence under `temp/ri-five/` |
|---|---|
| Before and after | `r110pre.log`, `r111pre.log`, `r112pre.log`, `r113pre.log`, `r113.log`, `bidi113.log` |
| Repeated controls | `context110browser.json`, `word111browser.json`, `edges114browser.json`, `check113.py 113`, `summary113.json`, `unique114.py`, `unique114.json` |
| Standalone and host | `ruby113.json`, `ruby113-fresh.json`, `initial-refs-113.json`, `rubylambda113.json`, `role113-results.json`, `reftest113/results.json` |
| Verification | `native26.log`, `baseline26.log`, `recheck113.log`, `q113.out`, `repeat113.log`, `table113.json` |

<a id="m44"></a>
## M44 — Empty bidi scopes before an atomic inline

**2026-12-29.** Both `block-ruby-005` and its reference now score 100%
on elements, spans and text. The element scores were 97.92% and 98.28%.
The remaining 210 documents retain all three scores. The standalone
comparison now passes **154 of 212** and exits 1 for 58 differences.
[RI-367](../Radiant_Issue_Ledger.md#ri-367) remains open. The user chose
Chromium's behavior in ordinary and Ruby inline flow under
[FT-22](../radiant/Radiant_Design_Font_Text.md#22-leading-empty-bidi-scopes-before-an-atomic-inline-2026-12-29).

### Line ownership

An empty span skipped its strut when the next sibling was an inline-block.
The shared inline-level predicate restores that strut when the sibling
fits. If the atomic margin box overflows at a permitted boundary, the
line builder checks the closed inline scopes for bidi controls. A visible
inline edge keeps a real line. Otherwise the empty run keeps its aligned
position and takes no height. The pending box retains the first line's
float band and indentation. Open ancestors contribute again on placement.

The bidi passes use the same line membership for empty spans, including
embeddings and overrides. An isolate with an atomic descendant in RTL
uses the containing line origin before alignment. Counting its provisional
RTL placement twice moved a 40 px box to −20 px in a 30 px line. The
correct x is −10 px. The line and forced-break positions include signed
margins. An empty decorated box uses the same logical start edge for
placement and cursor advance.

An explicit `wbr` ends lookahead. It keeps the containing strut and has a
zero-size DOM rectangle. Treating it as another empty span after an
overflowing base introduced a third line in `前（<ruby>一<wbr></ruby>`.
The debugger trace in `post120debug.log` shows the premature break.
In a nonwrapping run the first text after the opportunity stays with its
following atomic box. A parallel Ruby keep still suppresses the opportunity.
These changes belong to Radiant under **D9.1.3v2**. The prefix walk
borrows live views only during layout under **D5.5.1 / D5.5.3**.

### Independent checks

Chromium 152.0.7977.42 produced identical geometry twice per matrix.
The comparisons use row heights and descendant element rectangles.
Boxless `wbr` rectangles use the document origin. Other positions use
the row origin. The 150 cases are a subset of the 2,016, each with an
overflowing atomic inline after a leading empty bidi scope, an available
break and no inline-axis decoration.

| Controls in `temp/ri-five/` | Prior run | Prior matches | M44 matches | Rows |
|---|---|---:|---:|---:|
| `edge104` with six container forms | R115 | 849 | 1,815 | 2,016 |
| FT-22 subset of `edge104` | R115 | 0 | 150 | 150 |
| `empty103` with empty siblings and readings | R115 | 172 | 246 | 288 |
| `series116` with nesting and alignment | R116a | 69 | 76 | 76 |
| `wbr118` with explicit opportunities | R117 | 25 | 60 | 60 |
| `wbr120` with nonwrapping text and atoms | R119 | 304 | 480 | 480 |
| `br122` with forced breaks and margins | R121 | 132 | 168 | 168 |

No prior match was lost in these matrices. M43's 7,642 widths retain
the same matches and all 964 fixed-width controls retain their geometry.
The [native tests](../../radiant/test/test_layout_dynamic_gtest.cpp)
check initial and retained layout. See `r116pre.log`, `r117pre.log`,
`r118pre.log`, `r119pre.log`, `r120pre.log`, `r122pre.log`, `r122.log`,
`bidi122.log`, `audit122.py 122`, `unique122.json` and `summary122.json`.

### Verification

Both executables agree on the saved scores. Standalone also matches the
same 154 documents against fresh Chromium. The original references give
136 matches, including all 119 previous matches and 17 improvements. The
other 18 gains use the verified captures from M37 and M41. No references,
thresholds or case lists changed in M44. Mean element, span and text scores
against the saved captures are 84.27%, 96.18% and 87.30%. The same six
previously failing documents have a lower component than at M34.

Of 58 mismatches, 36 use display roles Chromium rejects. A separate
display substitution accounts for 14. The other 22 also differ in
geometry. The 22 cases outside this group retain the
[M42 breakdown](#m42-remaining). All 56 paired horizontal
controls agree in layout and paint. The 39 authored pairs retain the
same pixel counts, including 13 identical pairs.

The 72 focused native and 184 hosted tests passed. The native gate passed
1,315 cases, with one live MIDI skip and two disabled tests. The integrated
gate passed with 8,279 full matches, 288 accepted partials, 20 skips and
zero failures. All 776 CSS sizing comparisons passed. Both layout cast
checks, generated names, 11 comparison harness tests, nine mask and
frameset checks, 57 table cases and 100 iframe adoptions passed.

| Evidence under `temp/ri-five/` | Contents |
|---|---|
| `M44/comparisons.csv`, `M44/remaining.csv`, `M44/verified-scores.json`, `M44/controls.csv` | Original and current scores, open differences and controls |
| `ruby122.json`, `ruby122-fresh.json`, `rubylambda122.json`, `initial-refs-122.json` | Saved, fresh, host and original-reference comparisons |
| `role122-results.json`, `reftest122/results.json`, `q122.out`, `recheck122.log` | Display and paint diagnostics, grid, timeline and mask checks |
| `native28.log`, `baseline28.log`, `online122.log`, `layout122.log` | Native, integrated, online fixture and comparison gates |

### Nonempty bidi scopes

The second paragraph of `ruby-line-breaking-003` still differs. Two
Chromium runs on 1,960 controls isolate the effect of explicit directional
controls. With eight 16 px ideographs in eight spans and a 40 px line,
both engines use four lines at `unicode-bidi:normal`. With each of
`isolate`, `embed`, `bidi-override`, `isolate-override` and `plaintext`,
Chromium uses one overflowing line. Radiant still uses four. In ordinary
spans, the respective minimum widths are 128 px and 16 px. In four
two-character isolates Chromium wraps inside the isolates to five lines.
The issue concerns the boundary entering a scope.

All 280 `line-break:anywhere` controls agree. A space or `wbr` between
the single-character runs restores the ordinary breaks in the 40 px
examples. The same difference occurs with no Ruby box. The M42 fixed
width decision covers implicit Ruby boundaries. FT-22 covers empty
scopes. [D10.1.10 and FT-23](#m45) resolve the explicit nonempty case.
See `adjoin123.py`, `adjoin123.cjs`,
`adjoin123browser.json` and `adjoin123.122.results`.

<a id="m45"></a>
## M45 — CSS requirements, line breaks and Ruby placement

**2026-12-29.** [D10.1.10](../../doc/Lambda_Formal_Design.md#d101-document-formats)
gives priority to explicit CSS requirements. For unspecified behavior
use Chromium unless an existing Lambda or Radiant design or ruling
conflicts. See [CSS conformance](../radiant/Radiant_CSS_System.md#css-conformance).
Keep the raw browser comparisons separate from tests of CSS requirements.
Radiant owns these changes under **D9.1.3v2**.

### Line breaking

[FT-23](../radiant/Radiant_Design_Font_Text.md#ft-23) preserves breaks
between adjacent Han characters across inline bidi scopes.
[CSS Text §1.5](https://drafts.csswg.org/css-text-3/#text-processing)
defines adjacency across inline boundaries.
[CSS Ruby §§3.4–3.5](https://drafts.csswg.org/css-ruby-1/#line-breaks)
requires parallel break opportunities and applies bidi reordering after
line breaking. Both paragraphs of `ruby-line-breaking-003` therefore
use four lines each. The test and its authored reference paint identically.
Chromium uses one overflowing line in the second paragraph. The
[nonempty scope controls](#nonempty-bidi-scopes) reproduce this without Ruby.

The same controls exposed a separate bug. Closing an isolate promoted an
emergency opportunity to an ordinary one. Lookahead then broke the line
before it was full. [CSS Text §5.4](https://drafts.csswg.org/css-text-3/#overflow-wrap-property)
allows an emergency break on overflow. The line builder now keeps it
available for an unbreakable sibling without displacing an ordinary break.
Eight 20 px letters in a 65 px line wrap as 3, 3 and 2 letters. Only
`overflow-wrap:anywhere` contributes these emergency breaks to the minimum.

[CSS Text §5.2](https://drafts.csswg.org/css-text-3/#line-break-property)
gives all typographic character units equal priority for `line-break:anywhere`.
The scanner and lookahead now include punctuation. A 50 px line in 20 px
Ahem fits `A(BC)D/E` in four lines. The five remaining differences per
432-row form in `punct127` all involve ASCII apostrophes.

### Containing line and base boxes

- [CSS Ruby §2.1.1](https://drafts.csswg.org/css-ruby-1/#formatting-context)
  puts floats in the Ruby container's containing block. Registration
  survived a reading's temporary line, but fit and exclusion used that
  line. The reading now borrows the containing line only during emission
  (**D5.5.1**). A nested block still owns its own floats. A left float
  moves a reading's prefix and its continuation cursor together. An
  occupied line can defer the float under
  [CSS 2.2 §9.5](https://www.w3.org/TR/CSS22/visuren.html#floats).
- In right-to-left flow, a provisional right-edge position for an atomic
  inline conflicted with text measured in logical order. This made a
  100 px base occupy 360 px. Both now use the logical cursor until bidi
  placement, with the existing initial-letter handling preserved.
- [CSS Ruby §3.1.2](https://drafts.csswg.org/css-ruby-1/#interlinear-block)
  sizes a container with no in-flow base as if it contained an empty
  base. A 20 px empty base was measured at zero before the line decided
  whether to grow. A 10 px reading below it could then overlap the base.
  The base now supplies its font box before line sizing. A true zero-size
  base supplies its baseline point. Anonymous and explicit empty bases use
  the same typographic edges and retain the column baseline during final
  alignment. The DOM rectangle keeps the font cell and decorations.
- [CSS Inline §5.3](https://drafts.csswg.org/css-inline-3/#inline-height)
  sizes an empty inline with the metrics of its first available font.
  Applying the trimmed edges directly to line spacing had reduced
  `multicol-fill-balance-031` to 24 px per line. The empty base now
  contributes its normal 18 px font strut plus 8 px for the reading.
  The two-line column measures 52 px against Chromium's 54 px. The
  comparison passes with the original tolerance. An explicit 48 px line
  on the base or the container already accommodates the reading and stays
  48 px high. See [CSS Ruby §3.6](https://drafts.csswg.org/css-ruby-1/#line-spacing).
- The last 64 differing pixels on three float and positioning tests
  were underlines on spaces inside anchors without `href`.
  [HTML §15.3.4](https://html.spec.whatwg.org/multipage/rendering.html#phrasing-content-3)
  assigns link defaults to `:any-link`. Both the native style path and
  the generated UA stylesheet now apply link color, underline and cursor
  only to matching anchors. The tests cover an empty `href`, adding and
  removing the attribute, and an author's own underline and cursor.

### Independent controls

The Chromium matrices use two identical captures per input in Chromium
152.0.7977.42. The native rows compare equivalent constructions within
Radiant. The groups overlap. No previously matching row in the table
lost its match.

| Controls | Comparison | Prior run | Prior matches | M45 matches | Rows |
|---|---|---|---:|---:|---:|
| `adjoin123` | Chromium width and height | R122 | 1,288 | 1,315 | 1,960 |
| `adj126` | Chromium height | R125 | 1,301 | 1,463 | 1,728 |
| `adj126` | Native unannotated text height | R125 | 1,390 | 1,536 | 1,536 |
| `punct127` | Chromium height | R126 | 2,376 | 2,989 | 3,024 |
| `punct127` | Native plain text height | R126 | 2,820 | 3,024 | 3,024 |
| `floats128` | Native outer float with room on the line | R127 | 285 | 600 | 600 |
| `arb130` | Chromium descendant rectangles | R129 | 972 | 1,080 | 1,440 |
| `strut131` | Native explicit empty base versus missing base | R130 | 16 | 180 | 180 |
| `leading136` | Chromium height with inherited and local line heights | R135 | 1,114 | 1,258 | 3,584 |

Of 120 additional narrow float rows, 24 agree with placing the float
before the Ruby. A later float can encounter an already occupied line.
The native regression checks the deferred position directly. The empty
base comparisons cover five fonts, three sizes, three line heights, both
sides and two decoration settings. A separate comparison with a nonbreaking
space in an inline `rb` matches 132 of 180 rows. The other 48 use
normal leading with a font whose cell extends beyond its em box. The
line-height change reduced the height error in 384 rows of `leading136`
and increased it in none.

See [the native regressions](../../radiant/test/test_layout_dynamic_gtest.cpp)
and `temp/ri-five/` for the controls. The debugger traces are
`emergency126adebug.log`, `open127adebug.log`, `db131b.log` and `db134d.log`.
The pre-fix checks are `r126pre.log`, `r127pre.log`, `r128pre.log`,
`r130pre.log`, `r131pre.log`, `r132pre.log`, `r133pre.log`, `r134pre.log`,
`r136pre.log` and `r137pre.log`. See `mc135.json` and `mc136.json` for
the multicolumn regression and its repair.

### Verification and open comparisons

Standalone and hosted layout agree on all 212 saved scores. The same
154 cases pass against fresh Chromium. Replaying the original captures
gives 136 matches, including all 119 earlier passes. Code changes account
for 17 gains and the verified captures from M37 and M41 account for 18.
All 964 fixed-width controls retain their geometry. No cases, captures
or tolerances changed in M45.

The Ruby comparison still exits 1 with 58 differences, no skips and no
execution errors. The [M42 inventory](#m42-remaining) still applies after
removing both `block-ruby-005` pages at M44. Chromium rejects a display
role used by 36 documents. A separate substitution of the browser's roles
matches 14. Another 22 still differ in geometry. Of the other 22 documents,
eight differ on base spacing, four on hidden readings, four on floats,
two on parallel breaks and four on wrapping or spacing. In particular,
[CSS Text §4.1.1](https://www.w3.org/TR/css-text-3/#white-space-phase-1)
gives a wrap opportunity after every preserved space with `break-spaces`.
`EmptyRubyReadingLeavesWrappedBaseFragmentsOnTheirOwnLines` requires the
same breaks with an empty reading. Keep five lines in `break-spaces-crash`.
Chromium produces three with the empty reading and five without it.

The mean element, span and text scores are 84.21%, 96.18% and 87.26%.
Only `ruby-float-handling-001` changed since M44. Chromium suppresses
the float, so element agreement fell from 18.18% to 4.55% and text
agreement from 10% to 0%. Seven previously failing documents now have
a lower component than at M34. The authored pair improved from 2,754
differing pixels to zero. Four more pairs now paint identically,
`empty-ruby-base-container`, `empty-ruby-text-container-float`,
`ruby-base-container-abs` and `ruby-base-container-float`. Overall, 18 of
39 pairs agree, up from 13. The existing difference in
`ruby-intra-level-whitespace-003` grew from 1,559 pixels to 1,622.
All 56 separate horizontal controls agree in both layout and paint.

An independent diagnostic on temporary copies assigned explicit Ruby
roles to `rb`, `rbc`, `rt` and `rtc` before author rules. Unmodified copies
with the same font resources reproduced all 39 pixel counts. Explicit
roles gave 21 identical pairs. They resolved `ruby-autohide-004` and
`ruby-inlinize-blocks-001`, `-004` and `-005`, but broke `block-ruby-005`.
They reduced the whitespace difference to 32 pixels. This experiment
does not change the UA stylesheet or the reported comparisons.

The 81 focused native and 184 hosted tests passed. The native suite
passed 1,324 tests with one live MIDI skip and two disabled tests. The
integrated baseline passed with 8,279 full matches, 288 accepted partials,
20 skips and zero failures. All 776 sizing cases and all 339 UI automation
tests passed. Both layout cast checks, generated names, 11 comparison
harness tests, nine mask and frameset checks, 57 tables and 100 iframe
adoptions passed.

| Evidence under `temp/ri-five/` | Contents |
|---|---|
| `M45/comparisons.csv`, `M45/remaining.csv`, `M45/verified-scores.json` | Per-document history and remaining differences |
| `M45/controls.csv`, `M45/additional-controls.csv`, `M45/paints.csv`, `M45/replay.log` | Widths, line heights, paint differences and replay checks |
| `ruby137.json`, `ruby137-fresh.json`, `rubylambda137.json`, `initial-refs-137.json` | Saved, fresh, host and original comparisons |
| `role137-results.json`, `reftest137/results.json`, `variant138.py`, `variant138.log` | Display and paint diagnostics |
| `r137.log`, `bidi137.log`, `native31.log`, `baseline31.log`, `recheck137.log`, `online137.log`, `layout137.log` | Regression and integration checks |

<a id="m46"></a>
## M46 — Inline backgrounds around Ruby

**2026-12-29.** In `block-ruby-002`, a Ruby with a blue background
painted differently from the same Ruby wrapped in a blue span. The span
had no direct text. Raster, SVG and PDF attached its background to a
text fragment that never ran. The 1,084 differing pixels were all
within the fourth group of inlines.

Under **D10.1.10**, [CSS 2.2 Appendix E.2](https://www.w3.org/TR/CSS22/zindex.html#painting-order)
paints an inline's background before its in-flow children. The native
and export painters now draw a nested inline's boundary once per line.
An outer span decorates the base line. The reading keeps its own box.
Direct and nested text share the decoration so a translucent color
is applied once. Text-only spans retain the text-fragment path.

[CSS Break §5.4](https://www.w3.org/TR/css-break-3/#propdef-box-decoration-break)
distinguishes cut edges from cloned edges. The screen and export
painters share the paged edge calculation. Each fragment borrows a local
copy of the border under **D5.5.1**. After a forced break, a nested
slice now retains the start edge of a cloned ancestor. The second line
in the 4 px border control starts at x = 4 px with `clone` and 0 px
with `slice`. A missing side sent even opaque borders of one color
through separate antialiased polygons. The corner then admitted red
from the background. The solid rectangular painter can overlap those
opaque sides safely.

Two repeated Chromium captures agree for each local reduction. In the
160 × 160 viewport, all PNG pixels and PDF pixels at 72 dpi match
Chromium on both pages. SVG replay differs by 72 pixels on the nested
and wrapped example and 200 on the border example. All differences
touch a color transition. The interior checks cover 24,454 and 23,216
pixels respectively. See the [four regressions](../../radiant/test/test_render_frame_gtest.cpp)
and `temp/ri-five/{r139pre,r140pre,r141corner,paint-inline140,colors142}.log`.

The first version changed a triangle in `filter_drop_shadow_01`. A
transparent side with nonzero width still determines the slope of the
adjoining solid edge. The rectangular path now requires all nonzero
sides to have the same opaque color. The difference fell from 1,575
pixels (15.75%) to 26 (0.26%), below the previous 0.45% baseline.
`TransparentSidesStillShapeASolidBorder` fails before this correction
and passes after it. See `r142pre.log`, `r142.log` and `visual142.log`.

The 20 layout matrices, totaling 26,228 rows with overlaps, retain
their complete M45 layout trees. See `matrices141.log`. The independent
control for `ruby-intra-level-whitespace-003` again isolates its role
and font differences. The authored pair differs by 1,622 pixels with
default fonts and 1,650 with fixture fonts. Setting the same roles and
inherited reading font on corresponding units of a temporary copy
gives zero differing pixels with either font set. See `pseudopair141.log`.

### Comparison results

All 212 standalone and hosted scores remain equal, with 154 matches
against both the saved and fresh Chromium captures. All 58 mismatches
remain visible. The browser display substitution still accounts for 14
of 36 cases. Of the other 22, six are block pages, seven cover box
generation or decoration, four cover reading placement, bidi or spaces,
two cover internal boxes and three concern line breaking. These pages
combine a different box tree with other layout differences.

The independent authored reftests now give **19 of 39** identical pairs,
up from 18. `block-ruby-002` matches and `ruby-intrinsic-isize-003` drops
from 6,625 to 5,772 differing pixels. The other 37 pairs are unchanged.
The [explicit-role experiment](#verification-and-open-comparisons) now
matches 22 of 39 with the same four gains and one loss. All 56 paired
horizontal controls retain identical geometry and pixels.

### Independent Chromium paint check

Chromium 152.0.7977.42 rendered the 75 local documents twice at
1,200 × 800 with device scale 1. The captures were repeatable. Each
engine's test page was compared with its own rendering of the authored
reference. This checks a different property from the 212 cross-engine
geometry comparisons.

| Engines in which the test and reference paint identically | Pairs |
|---|---:|
| Both | 11 |
| Radiant alone | 8 |
| Chromium alone | 1 |
| Neither | 19 |

The one Chromium-only match is `collapse-trailing-whitespace`.
In the test the base contains `n` followed by a space. In the reference
it contains only `n`. Both readings contain only `n`. Collapsing the
space at the end of the line leaves the source text unchanged.
[CSS Ruby §2.4](https://drafts.csswg.org/css-ruby-1/#autohide) compares
the text for exact equality. Radiant therefore hides this reading only
in the reference and hides the identical `hon` reading in both.
Chromium shows the readings. All 110 differing pixels in Radiant lie
in the first reading at x = 213–222, y = 9–19. **D10.1.10** preserves
the CSS behavior. See `pairs142.cjs`, `pairs142.log` and
`browser-paint142/pairs.json`.

The evidence in `temp/ri-five/M46/` includes `comparisons.csv`,
`remaining.csv`, `paints.csv`, `paired-engines.csv` and
`verified-scores.json`. See `temp/ri-five/auditFinal.sh` and
`replay142.log` for the cross-checks.

### Regression gates

The 25 render, 81 focused layout and 184 hosted tests passed. The
native suite passed 1,328 tests with one live MIDI skip and two disabled
tests. The integrated Radiant baseline passed with 8,279 full passes,
288 accepted partials, 20 skips and zero failures. This includes all
776 sizing cases and all 339 UI automation tests. The Lambda baseline
passed 5,329 tests with six skips. The 11 comparison tests, nine mask
and frameset integrations, 100 iframe adoptions, both layout cast
checks and generated names passed. The checks for nested row subgrids,
the named view timeline and paged and unpaged masks retained their
expected geometry and paint. See `r142.log`, `bidi142.log`,
`native33.log`, `baseline33.log`, `lambda-final9.log`, `layout142.log`,
`online142.log` and `recheck142.log`. No fixture, reference, threshold
or skip list changed in M46.

<a id="m47"></a>
## M47 — Ruby and ordinary blocks between columns

**2026-12-29.** In the three-column group of `block-ruby-001`, Radiant
put the Ruby before the text that precedes it in the document. Replacing
the Ruby with a paragraph reproduced the reversal. The same defect could
place text following a block in the space above the next column break.

### Source order and line capacity

**D10.1.10** applies [CSS 2.2 §9.2.1.1](https://www.w3.org/TR/CSS22/visuren.html#anonymous-block-level)
to the inline runs on either side of a block. They form separate anonymous
blocks. A single child block was enough to separate two runs, but the
column planner previously required multiple blocks or a mixed descendant.
The trailing run then caused both runs to be placed after the block.
The [multicolumn formatter](../../radiant/radiant/layout_multicol.cpp)
now uses its source-order pass for this case, preserving the block's
inline offset. Floats and one-sided text retain their own placement rules.

[CSS Break §4.1](https://www.w3.org/TR/css-break-3/#possible-breaks)
permits breaks between lines. One undecorated auto-sized line has no
internal break. The formatter keeps it whole when the line exceeds an
empty column. When a preceding block already occupies part of a column,
the first trailing line can move to the next column. An unsplit block
includes its trailing margin in the space consumed, and its overflow
alone cannot create another fragment.

In three 100 px columns with 10 px gaps, 16 px text and a 32 px
column height, A started at x = 110 px before the fix. It now starts
at x = 0. A plain 16 px block fits below it. A block with an 8 px
reading starts in the second column and B starts in the third.
Without A, the 24 px block leaves insufficient space for B. B moves
to (110, 0) from (0, 24). See the [two native tests](../../radiant/test/test_layout_dynamic_gtest.cpp)
for retained layout, changes in display, inline margins, balancing,
sequential filling and a line taller than the column.

### Independent controls

Two Chromium captures agreed on all 192 controls. The comparison
checks all text origins within each container. The four constructions
combine six column heights, two decoration settings, two fill modes
and a present or absent leading text run.

| Construction | Before | M47 | Controls |
|---|---:|---:|---:|
| Paragraph | 6 | 33 | 48 |
| Block Ruby without reading | 6 | 33 | 48 |
| Inline Ruby wrapped in a paragraph | 5 | 29 | 48 |
| Block Ruby with reading | 5 | 29 | 48 |
| Total | 22 | 124 | 192 |

All 22 previous matches remain. The leading text agrees in 96 of 96
cases, up from eight. All 96 undecorated rows agree. Of 96 decorated
rows, 28 agree. [RI-382](../Radiant_Issue_Ledger.md#ri-382) tracks the
other 68. Forty differ on both axes, 24 only vertically and four only
horizontally. The 362 multicolumn scores are unchanged, with 336 full
and 26 accepted partials. See `temp/ri-five/M47/columns.csv`,
`col143.py`, `col143.cjs`, `checkcol.py`, `colDiff.py`, `r143pre.log`,
`r149.log`, `cols143.json` and `cols149.json`.

### Isolating the other layout differences

The browser extractor ran twice on each of 76 local copies. All captures
agreed. The 24 unmodified inputs reproduced the original Chromium data
and the corresponding Radiant scores after the separate display
substitution. These inputs cover the 22 mixed cases from M46 plus
`ruby-bidi-002-ref` and `ruby-inlinize-fieldset-crash`.

Of the 22, **17** match on a further reduction. The changes below
isolate which parts of the input affect a difference. They do not
establish that either engine is correct on the original.

| Mixed cases | Change on both temporary copies | Full matches |
|---|---|---:|
| Five `ruby-box-generation` pages | Remove inter-tag whitespace, or independently change the readings to ordinary inline text | 5 |
| Both `block-ruby-002` and `-004` pairs, both internal-box pages, `ruby-001` and the box-model reference | Change the readings to ordinary inline text | 8 |
| `rbc-rtc-basic-001` | Set the same Ahem font and unit line height, or change the readings to ordinary inline text | 1 |
| `ruby-line-break-suppression-001` and `-003` | Replace only the forced break in the first base with a space | 2 |
| `ruby-line-breaking-003` | Set `unicode-bidi:normal` on the base containers | 1 |

Under **D10.1.10**, [CSS Ruby §2.2](https://drafts.csswg.org/css-ruby-1/#box-fixup)
suppresses forced breaks in annotations. The two suppression tests
first diverge in a base. Keep the base break. [§2.5](https://drafts.csswg.org/css-ruby-1/#white-space)
uses separate adjacency rules for base text and readings. Removing
whitespace to simplify a diagnostic cannot justify discarding the
same spaces during layout. **FT-23** covers the last row.

The five mixed cases without a full match on these reductions are
the two `block-ruby-001` documents, `ruby-bidi-002`, `ruby-box-model-001`
and `ruby-intra-level-whitespace-003`. See M46 for the independent
role and font check on the last pair. Of the two extra controls,
`ruby-bidi-002-ref` matches with inter-tag spaces removed or readings
set to inline. The fieldset page matches with inline readings.
See `mk143.py`, `ext143.cjs`, `native149.cjs`, `native149.log` and
`M47/reductions.csv` under `temp/ri-five/`.

### Verification

The separate Ruby comparison still exits 1 with 154 of 212 full
matches, 58 differences and no skips or execution errors. The same
documents match the saved and fresh Chromium data. Hosted and
standalone results agree. Only `block-ruby-001-ref` changes since M46.
Its element score rises from 81.08% to 97.30% and text from 65.71% to
97.14%. The mean saved element, span and text scores now stand at
84.28%, 96.18% and 87.40%. The corresponding authored pair improves
from 101,616 differing pixels to 98,024. The other 38 counts remain
unchanged, including all 19 matches. All 56 paired horizontal controls
still agree in both layout and paint.

The focused tests passed 104 native and 184 hosted cases. The full
native gate passed 1,330 tests with one live MIDI skip and two disabled
tests. The integrated Radiant baseline recorded 8,279 full passes, 288
accepted partials, 20 skips and no failures. All 776 sizing and 339 UI
cases passed. The 11 comparison tests, nine mask and frameset tests, 57
table cases, 100 iframe adoptions, both layout cast checks and generated
names passed. The original nested subgrid, view timeline and paged and
unpaged mask controls still agree. No fixture, reference or threshold
changed.

Run `bash temp/ri-five/replay47.sh` to cross-check the local evidence.
`M47/` contains `comparisons.csv`, `remaining.csv`, `verified-scores.json`,
`paints.csv`, `columns.csv` and `reductions.csv`. The final logs include
`replay149.log`, `native34.log`, `baseline34.log`, `bidi149.log`,
`online149.log`, `layout149.log` and `recheck149.log`.

<a id="m48"></a>

## M48 — Decorated blocks in a mixed column flow

**Checkpoint 2026-12-29.** The standalone Ruby run matches **155 of
212** documents. All 119 original passes remain. Eighteen more match
the original captures and another 18 match the previously authorized
report-free captures. Only `block-ruby-001-ref` changed since M47.
It now matches on every component. The other 57 differences remain
visible and the standalone command exits 1.

### First-line space

Under **D10.1.10**, [CSS Ruby §3.6](https://drafts.csswg.org/css-ruby-1/#line-height)
sets the repeated-line spacing requirement. Preserve the native advance
when the stack already fits. For a taller stack, the first line has no
preceding line to contribute half-leading. In a 20 px strut with a
16 px Ahem base and an 8 px reading, only 2 px above the base are
available. The first line needs 6 px more. With 6 px of opening padding
the same reading fits without increasing the line height.

The [Ruby formatter](../../radiant/radiant/layout_ruby.cpp) measures
this space on the appropriate side of the font's typographic baseline.
The DOM cell can clip one side of the em and remains the source of
the published rectangle. The normal-font and shifted-baseline rules
still apply. Empty bases retain their own struts. A broader first
attempt failed six native cases, including the 40 px line that
already accommodates a 20 px base and a 20 px reading. Using the
horizontal glyph baseline on vertical lines also misplaced six
upright-text cases. The final change retains those checks and all
previous full matches. In 3,584 leading controls 1,274 heights now
agree, up from 1,258. Thirty-two height errors shrank and none grew.

### Column placement

[RI-382](<../Radiant_Issue_Ledger (fixed).md#ri-382>) affects ordinary
paragraphs and Ruby. The first pass split the decorated block while
ignoring preceding text. The mixed layout pass then moved the union
as one block, discarded its fragments and wrapped trailing text to
the first column of another row. The text nodes had made the container
appear to contain nested columns.

[CSS Break §4.1](https://www.w3.org/TR/css-break-3/#possible-breaks)
allows a break between a line and a container edge when separated by
a gap. [Sections 5.2–5.4](https://www.w3.org/TR/css-break-3/#break-margins)
govern margins, fragment extent and slicing. The choices among allowed
breaks follow repeated Chromium 152.0.7977.42 captures.
[Column layout](../../radiant/radiant/layout_multicol.cpp) now uses
the completed child line before block-only placement can change its
dimensions. It retains the opening and closing edges on their own
fragments when needed. An unforced break truncates the start margin.
Moving a reading away from its padding restores the space the reading
had borrowed. A reading below the base must fit the line before it can
share the end padding. The published fragment rectangles stay local to
the block. In the original reference the block starts at x = 15 px,
the base at x = 421 px and the following B at x = 1,208 px.

| Comparison | M47 | M48 |
|---|---:|---:|
| Original Ahem controls with decoration | 28 of 96 | 96 of 96 |
| Original Ahem controls without decoration | 96 of 96 | 96 of 96 |
| Multicolumn suite | 336 full, 26 partial | 336 full, 26 partial |
| Authored Ruby pairs with identical pixels | 19 of 39 | 19 of 39 |
| Differing pixels in `block-ruby-001` | 98,024 | 76,109 |

Two additional Ahem sweeps match all 880 and 1,100 text-position
comparisons. They vary column height, filling, margin, border, padding,
line height and reading side. The [native tests](../../radiant/test/test_layout_dynamic_gtest.cpp)
exercise retained layout, changing height and fragment geometry. The
repair covers sliced horizontal blocks containing one completed line.
In a separate four-font investigation with block and inline Ruby,
150 of 880 rows agree exactly on every text position, up from 133.
The native block envelope from M34 and font differences remain visible.
The other 38 authored pair counts held and all 56 paired horizontal
controls agree in layout and paint.

### Remaining comparisons and verification

Hosted and standalone scores agree on every document. The same 155
pass against fresh Chromium. Saved element, span and text means are
84.29%, 96.18% and 87.42%. Of 35 failures with differing Ruby roles,
14 agree after diagnostic display substitution. Of the other 21,
17 match in further reductions from M47. The four that still differ
are `block-ruby-001`, `ruby-bidi-002`, `ruby-box-model-001` and
`ruby-intra-level-whitespace-003`. The remaining 22 failures retain
the M45 classification. None of the temporary substitutions count as
passes. No fixture, reference, tolerance or gate changed.

The 108 focused native and 184 hosted checks passed. The native suite
passed 1,334 tests with one live MIDI skip and two disabled checks.
The integrated Radiant baseline passed with 8,279 full matches, 288
accepted partials, 20 skips and no failures, including 776 sizing and
339 UI automation passes. Both layout cast checks and generated names
passed. The 11 comparison tooling tests, nine mask and frameset checks,
57 tables, 100 iframe adoptions, nested row subgrids, view timeline and
mask export checks passed.

Local evidence in `temp/ri-five/` includes `r151pre.log`, `r157pre.log`,
`r162pre.log`, `r164.log`, `col150browser.json`, `col151browser.json`,
`col152browser.json`, `leading136.164.heights.json`, `native35.log`,
`baseline35.log`, `bidi164.log`, `recheck164.log`, `layout164.log` and
`online164.log`. Run `bash temp/ri-five/audit48.sh` to cross-check
the saved and fresh scores and the original reference replay. See
`M48/columns.csv`, `M48/comparisons.csv`, `M48/paints.csv`,
`M48/remaining.csv` and `M48/reductions.csv` for individual cases.

<a id="m49"></a>

## M49 — Column backgrounds, balancing and floats

**2026-12-29.** Measuring the Ruby fragments themselves exposed a
missing opening before the line. Inspecting the float in
`rt-display-blockified` exposed a second defect in the containing line.
The 212 saved scores, 362 multicolumn scores and 39 authored pair pixel
counts stayed unchanged. The fresh score changed on one document.

### Where the reading starts

In a 32 px column, the first 16 px line leaves another 16 px before
the break. A reading above the base creates a gap before its line.
[CSS Break §4.1](https://www.w3.org/TR/css-break-3/#possible-breaks)
permits a break in that gap even without a border. Chromium paints the
remaining 16 px with the block background. With the reading below the
base, the whole block moves. **D10.1.10** governs that choice.

[Column layout](../../radiant/radiant/layout_multicol.cpp) now retains
the opening when it has positive height. For balancing, a reading can
borrow from its padding. It cannot depend on a margin that an unforced
break may discard. The planner charges the opening separately when a
continuing line can share its column with the following text. On a
two-column control the old planner sometimes placed B in a third column.
[Layout tests](../../radiant/test/test_layout_dynamic_gtest.cpp) check
the rectangles with and without the prefix. A [paint test](../../radiant/test/test_render_frame_gtest.cpp)
samples both sides of the break, the gutter and the space outside the box.

| Local control | Exact fragment rectangles before | After |
|---|---:|---:|
| Original 192 rows | 178 | 192 |
| Two sweeps of 55 column heights | 1,980 | 1,980 |
| Eight styles across 41 heights, both fill modes and two prefixes | 704 | 1,148 of 1,312 |
| Margins, padding and borders during balancing | 712 | 1,056 of 1,056 |
| Two and three columns at 17 heights | 1,412 | 1,632 of 1,632 |

The last two sweeps use the build after the opening repair and before
the balancing repair. Each Chromium capture repeated identically. All
164 outstanding rows use a 24 px line height and a 24 px stack. Radiant
keeps the 24 px line. Chromium uses 28 px. [CSS Ruby §3.6](https://drafts.csswg.org/css-ruby-1/#line-spacing)
requires extra leading when the stack exceeds the line height. See
`RubyInterlevelSpacesAndEmptyBasesPreserveInlineBoundaries` and M48.

### Which text a float moves

With 20 px Ahem and an 8 px line height, text starts
6 px above the line. The old coordinate test skipped that text when a
left float arrived. [RI-383](<../Radiant_Issue_Ledger (fixed).md#ri-383>)
now uses the containing block's line number and existing fragment
translation. Text before a forced break stays in place.

[CSS 2 §9.5](https://www.w3.org/TR/CSS22/visuren.html#floats) moves earlier
content on that line clear of the float. [CSS Ruby §2.1.1](https://drafts.csswg.org/css-ruby-1/#formatting-context)
assigns the float to the Ruby container's containing block. In 480
controls with a 16 px left float, the number of bases starting inside
the float fell from 208 to zero. All 180 cases with the float outside
Ruby agree with Chromium on both sampled positions, up from 102.
All 300 internal cases match the corresponding external float controls.
Chromium instead lays the internal floats out in source order. Direct
agreement there fell from 82 to zero. The separate controls do not
count as browser passes.

In `rt-display-blockified` the float occupies x = 8–118 px. The base
now starts at x = 118 instead of 8. Fresh element, span and text scores
fell from 71.43%, 100% and 60% to 57.14%, 0% and 40%. The saved capture
still contains the report. Keep both differences visible.

### Checks

The 114 focused, 184 hosted and 1,337 native tests passed. The native
suite skipped live MIDI and has two disabled checks. The integrated
baseline passed with 8,279 full matches, 288 accepted partial matches
and 20 skips. All 56 horizontal controls still match in layout and
paint. The 57 tables, 100 iframe adoptions, 11 comparison tests, nine
mask and frameset checks, row subgrids and named view timeline passed.
Both cast checks and the generated names check passed.

Local replay under `temp/ri-five/` uses `bash temp/ri-five/audit49.sh`.
See `M49/pieces*v174.csv`, `M49/float174.csv`, `M49/remaining.csv`,
`M49/reductions.csv` and `replay49.log`. The initial failures are in
`r165pre.log`, `bg165pre.log`, `r168pre.log`, `r170pre.log` and
`r173pre.log`. Gate results are in `native36.log`, `baseline36.log`,
`bidi174.log`, `recheck174.log`, `layout174.log` and `online174.log`.

<a id="m50"></a>

## M50 — Painting a block across columns

**2026-12-29.** The two fragments of an undecorated block left a clear
gutter in the PNG and SVG. The PDF filled the gutter and the unused
space above and below the fragments. Adding a border reproduced the
problem in all three formats.

### Two distinct painting errors

* The [Lambda PDF walker](../../lambda/module/radiant/radiant_pdf_walk.cpp)
  sent the enclosing rectangle directly to PDF. It now uses the shared
  vector operations for a block with several fragments (**D9.1.3v2**).
  This removed 2,720 excess cyan pixels from the first control. All
  three formats now cover the same 8,800 pixels as Chromium.
* The [Radiant paint code](../../radiant/radiant/render_paint_boundary.cpp)
  excluded every visible border from its fragment path. Simple borders
  now use the same logical edges as paged and inline painting. With
  `box-decoration-break: slice` only the first fragment keeps the start
  edge and only the last keeps the end edge. With `clone` each keeps
  both. See [CSS Break §5.4](https://www.w3.org/TR/css-break-3/#propdef-box-decoration-break)
  and **D10.1.10**. Border images, shadows and rounded corners still
  use their existing paths.

The [export regression](../../test/test_pdf_render_visual_gtest.cpp)
checks the background, edges, gutter and unused space at 1× and 2×.
Two Chromium 152.0.7977.42 captures of the plain and decorated rows
agreed. We compared the 320 × 96 px content region, excluding the
additional canvas around some exports. The PDF contains vector paths.

| Output | Differing pixels before | After | Interior differences after |
|---|---:|---:|---:|
| PNG | 7,271 | 0 | 0 |
| SVG | 7,271 | 0 | 0 |
| PDF via `pdftoppm` | 7,935 | 528 | 0 |
| PDF via `pdftocairo` | Unmeasured | 0 | 0 |

### Initial border color

The `block-ruby-001` pair sets border widths and styles separately.
The initial color remained transparent in the zero-filled side records.
[CSS Backgrounds §4.1](https://www.w3.org/TR/css-backgrounds-3/#border-color)
requires `currentColor`. The [style resolver](../../radiant/radiant/resolve_css_style.cpp)
now obtains it after the cascade. The [native test](../../radiant/test/test_layout_dynamic_gtest.cpp)
changes inherited red to blue and back, checks logical sides and keeps
explicit transparent and lime edges.

The restored borders expose the existing difference between block and
inline Ruby heights. The first wide border starts at y = 89 in the test
and 83 in its reference. The pair differs at 88,499 pixels, up from
76,109 in M49. All 31,932 pixels changed across the two outputs became
black. Against each document's own Chromium image, the test went from
91,746 to 94,898 differing pixels and the reference from 25,700 to
16,714. The other 38 pair counts held. The native block envelope from
M34 still applies.

### Export checks

Three export tests still searched for SVG polygon attributes. Before
updating the assertions, we verified the same 13 sequences of vertices
and fill colors in closed paths. The tests require those exact values
and reject the unwanted edge in either syntax. All 70 focused export
tests and all 107 isolated display-list tests passed.

Local evidence under `temp/ri-five/` includes `pdf175pre.log`,
`pdf177pre.log`, `paint177v176.log`, `reader182.log`, `r180pre.log`,
`p182.log`, `svg181.py`, `svg181.log`, `link179.log` and `pdf182.log`.

### Ruby comparisons and remaining work

Standalone and hosted layout gave identical results on all 212 pages.
The same 155 matched the fresh captures. The original data gave 137
matches, including all 119 earlier passes. M50 changed no reference,
layout expectation or tolerance. The standalone comparison still exits
1 with 57 differences and no skips or errors.

* Chromium does not implement at least one requested display role on
  35 pages. Fourteen match with browser roles in diagnostic copies.
  Twenty-one still differ. Of those, 17 match in a further reduction.
  None of the diagnostic results count as passes.
* Of the other 22, eight have a gap at an empty or zero-size base,
  four show a reading that Radiant hides, four differ on floats and
  two lack a shared line break. See [M42](#m42-remaining) and [M49](#m49).
  The remaining four differ on spacing and wrapping. In particular, the
  second SVG in `ruby-inlinize-fieldset-crash` exists in both trees.
  Its x coordinate is 34.8 px in Radiant and 38.78 px in Chromium.
  [CSS Ruby §2.5](https://drafts.csswg.org/css-ruby-1/#white-space)
  keeps base text adjacent across an intervening reading.
  [CSS Text §4.1.1](https://www.w3.org/TR/css-text-3/#white-space-phase-1)
  collapses the second adjacent space. Preserve that behavior under
  **D10.1.10**.

The next comparisons to isolate are the four that still differ in all
M47 reductions. They are `block-ruby-001`, `ruby-bidi-002`,
`ruby-box-model-001` and `ruby-intra-level-whitespace-003`. Compare
like roles, font boxes and source whitespace separately. Keep the
authored pages and the raw scores intact.

All 119 focused, 184 hosted and 1,338 native tests passed. The native
suite skipped live MIDI and has two disabled checks. The integrated
Radiant baseline recorded 8,279 full passes, 288 accepted partials,
20 skips and no failures. The Lambda baseline passed 5,329 tests and
skipped six. The 362 multicolumn scores held. All 56 horizontal
controls matched in layout and paint. The 57 table cases, 100 iframe
adoptions, 11 comparison tests, nine browser integrations, nested row
subgrids, named view timeline and mask export checks passed. Both cast
checks and the generated names check passed.

Local replay uses `bash temp/ri-five/audit50.sh` with the retained
captures. See `M50/remaining.csv`, `M50/comparisons.csv`,
`M50/paints.csv`, `M50/reductions.csv` and `replay50.log`. The run
logs are `native38.log`, `baseline38.log`, `lambda-final11.log`,
`r182.log`, `bidi182.log`, `layout182.log`, `online182.log` and
`recheck182.log`.

<a id="m51"></a>

## M51 — Decorated content inside bidi isolates

**2026-12-29.** The second group in a diagnostic copy of
`ruby-box-model-001` overlapped the first by 100 px. In a smaller
control, A, X and Z each measured 20 px. X had 10 px padding on both
sides. Inside a Ruby or an ordinary bidi isolate, X's border box
started at 10 px and Z at 40. Outside the isolate they started at
20 and 60. The latter positions satisfy
[CSS 2 §9.4.2](https://www.w3.org/TR/CSS22/visuren.html#inline-formatting)
and **D10.1.10**.

### Fix and regression

The [line measurement](../../radiant/radiant/layout_inline.cpp)
used text and atomic rectangles to measure an isolate. It omitted
the edges of intermediate inline boxes. It now follows the leaves
at the two visual extremes and includes each ancestor's applicable
edges. The parent still accounts for the isolate's own margins.
A recorded Ruby advance already includes the descendants' edges.
Measurement and bidi use the same rule for sliced and cloned edges.

An opposite-direction isolate also shifted by 10 px when the first
child had padding on just one side. The [bidi pass](../../radiant/radiant/layout_bidi.cpp)
now reconstructs the original cursor with the edge consumed in block
direction. That edge can differ from the visual edge used for a caret.
When asymmetric edges require repositioning, a line containing only
Latin text still needs this step. In `trace185a.log`, a left-to-right
Ruby in a right-to-left block had skipped the step and measured its
left boundary at −10 px. The [native regression](../../radiant/test/test_layout_dynamic_gtest.cpp)
`IsolatesKeepDecoratedBaseEdgesBetweenNeighbors` checks both directions,
multiple children, a visible reading and a break under both decoration
modes on first and retained layout.

### Independent comparisons

Each Chromium 152.0.7977.42 capture repeated identically. The three
sets below use exact coordinate comparisons. Every prior match held.

| Control | Coordinates compared | Before | After |
|---|---|---:|---:|
| Inline decorations and whitespace | Child and following text origins | 322 of 490 | 448 of 490 |
| Direction, breaks and atomic children | Inner x and width, following x and y | 258 of 672 | 616 of 672 |
| Mixed directions, asymmetric and negative edges | Inner x and width, following x | 280 of 960 | 768 of 960 |

All 42 differences in the first set surround visible readings with
whitespace. In the second, the remaining 56 use a forced break within
the base that Chromium replaces with a space. All 504 ordinary spans
and isolates agree.
In the third, all 768 Latin cases agree. All 192 Hebrew cases differ
with font fallback. An unstyled span in the same 20 px Ahem line
measures 24 px in Radiant and 18.734375 px in Chromium. Selecting the
same Liberation Sans file yields 24.5 and 24.53125 px. Across those
192 separate controls the maximum difference is 0.03125 px.

### Forced break positions

The first width repair placed Z correctly but moved the break in
`X<br>Y` to the far side of 10 px of cloned padding. The inline
measured 50 px instead of 40. The [bidi pass](../../radiant/radiant/layout_bidi.cpp)
now uses the isolate's content edge for a break inside the last
visual atom. A preceding sibling may instead be at the visual end.
Before alignment the [inline formatter](../../radiant/radiant/layout_inline.cpp)
includes the cloned closing edge in the line advance, using the same
edge computation as text wrapping. The break is at x = 30 and Z at
x = 40. The test also checks the reverse direction.

The separate 384-row sweep compares the break, X, the inner inline's
origin and width, and the following text origin. From the first width
repair to the final one, complete matches rose from 159 to 255 with
no losses. Matching break positions rose from 238 to 300. Of the
previously mismatched rows, 92 gained a matching break and 30 lost
one. Twenty-eight of those losses use cloned edges and two use
sliced edges. The inner inline's origin matched in 305 rows, down
from 333. [RI-385](../Radiant_Issue_Ledger.md#ri-385) tracks the
remaining visual order and geometry differences.

### Effect on the original investigation

The second group in the `ruby-box-model-001` diagnostic starts at
x = 188.6 px, up from 88.6. Chromium reports 188.66. With browser
roles, inline readings and no inter-tag whitespace, the element,
text and span scores improved from 18.42%, 20% and 11.43% to
92.11%, 100% and 91.43%. The remaining three element differences
are the outer Ruby heights and vertical positions. The test keeps
its authored level boxes under [CSS Ruby §3.3](https://drafts.csswg.org/css-ruby-1/#box-style).

Both inline-reading reductions of `ruby-bidi-002` now match every
component. The unmodified diagnostic copy with browser roles improved
from 50% to 55.77% on elements and from 50% to 57.89% on text.
These changes concern temporary controls. They add no raw passes.

### Verification and remaining comparisons

All 212 saved, fresh and hosted scores, 362 multicolumn scores and
39 authored pair pixel counts held from M50. Of the 76 diagnostics
from M47, six improved and the rest held. Of the 21 pages with both
role and geometry differences, 18 now match in at least one further
reduction. `block-ruby-001`, `ruby-box-model-001` and
`ruby-intra-level-whitespace-003` still differ in every M47 reduction.
The 14 role-only and 22 other differences remain. The standalone
command exits 1 with **155 of 212** matches, no skips and no errors.
No reference, threshold or fixture changed.

All 120 focused, 1,339 native, 184 hosted, 13 forced-break and inline
decoration checks and 72 export checks passed. These suites overlap.
Live MIDI was skipped and two native checks are disabled. The 56
horizontal controls, 57 tables, 100 iframe adoptions, 11 comparison
checks, nine browser checks, row subgrids, named timeline, mask export,
both layout cast checks and the generated name check passed.
The final integrated Radiant baseline had 8,279 full passes, 288
accepted partials, 20 skips and zero failures. All 339 UI automation
tests passed. The last Lambda baseline after the host change passed
5,329 tests with six skips. The changes since then are Radiant-only.

Reproduce the local audit with `bash temp/ri-five/audit51final.sh`
and `python3 -B temp/ri-five/finish51.py` using the retained captures.
Under `temp/ri-five/`, see `M51/remaining.csv`, `M51/comparisons.csv`,
`M51/reductions.csv`, `M51/isolate*.csv`, `M51/breaks.csv`,
`replay51final.log` and `final51.log`. The reproductions are in
`r183pre.log`, `r184pre.log`, `r185pre.log` and `r187pre.log`.
The gate logs are `native40.log`, `baseline40.log`, `r188.log`,
`bidi188.log`, `break188.log`, `pdf188.log`, `layout188.log`,
`online188.log` and `recheck188.log`.

<a id="m52"></a>
## M52 — Empty inline baselines, wrapping and decoration bounds

**2026-12-29.** Under **D10.1.10**, the original 212 comparisons still
give 155 matches, 57 differences, no errors and no skips. The standalone
command exits 1. The same pages match in the hosted run and against fresh
Chromium captures. All 119 original matches remain. Of the 36 gains, 18
pass against the original data and 18 use the approved captures from
earlier milestones. M52 changed no fixture, reference or tolerance.

### Changes to inline layout

- A zero-size font has no font handle. It could miss both the check for
  a different font on the line and the final alignment of an inline with
  zero advance. The inline strut and text paths now record font changes
  before checking for a handle. The baseline follows **FT-19** and
  [CSS 2 §10.8.1](https://www.w3.org/TR/CSS22/visudet.html#leading).
  In `ruby-align-space-around-ref`, two zero-height boxes moved from
  y = 104 and 152 px to 133 and 181 px. The element score rose from
  57.14% to 71.43%. This was the only raw score change since M51.
  The reading remains adjacent to the base under
  [CSS Ruby §3.1.2](https://drafts.csswg.org/css-ruby-1/#interlinear-block)
  and the native [M33](#m33-explicit-zero-size-base-envelopes-remain-present)
  requirement.
- In a reduction of `ruby-box-model-001`, a 1,184 px line took a run
  wider than 1,350 px. The width probe stopped at a duplicate separator
  or a trailing space before including the closing decoration. It now
  carries closing edges through the last participating child and shares
  repeated-space measurement with intrinsic sizing. Line-end trimming
  also applies to nonwrapping text. See
  [CSS Text §4.1](https://www.w3.org/TR/css-text-3/#white-space-processing).
  The two groups wrap on separate lines. The diagnostic element, text
  and span scores rose from 78.95%, 96% and 82.86% to 92.11%, 100% and
  91.43%.
- Looking beyond that separator initially broke the line before the
  formatter placed a float or established the first fragment of a
  positioned inline. This moved the first float down 20 px in a 40 px
  line. Layout now places the float before resolving the remaining
  width and preserves a local break before a positioned child. See
  [CSS 2 §9.5.1](https://www.w3.org/TR/CSS22/visuren.html#float-position)
  and [CSS Position §2.1](https://www.w3.org/TR/css-position-3/#def-cb).
  The three positioning and writing-mode failures in `baseline41.log`
  and the hosted float regression all passed on the next run.
- Padding on a filled child enlarged its parent's border rectangle.
  A two-line Ruby measured 90 px high instead of 60 px. The parent
  now uses its own edges and adds each decorated empty child's extent
  separately. The existing empty-inline test still passes. See
  [CSS 2 §10.6.1](https://www.w3.org/TR/CSS22/visudet.html#inline-non-replaced)
  and [CSSOM View §6](https://drafts.csswg.org/cssom-view/#dom-element-getclientrects).

The four regressions in
[the dynamic layout suite](../../radiant/test/test_layout_dynamic_gtest.cpp)
exercise first layout and retained layout. Each matrix below used two
identical Chromium 152.0.7977.42 captures. The measurements concern
the named fields only.

| Local controls | Before | After | Total |
|---|---:|---:|---:|
| Baseline relative to adjacent text | 288 | 384 | 384 |
| Decorated pair, line choice, horizontal positions and widths | 1,279 | 1,441 | 1,728 |
| Whitespace modes and comments, same measurements | 1,414 | 1,508 | 1,512 |
| Float or positioned child and following inline rectangles | 549 | 624 | 1,080 |
| Parent top and height against Chromium | 237 | 405 | 648 |
| Parent top and height calculated from font, line count and own borders | 240 | 648 | 648 |

All line choices agree in the 1,512-row group. Four `pre-wrap`
fragment bounds differ. The float matrix gained 80 and lost five
agreements. In all five a fitting float now starts on the occupied
line, at y = 0 instead of 20 px. The parent matrix gained 252 and lost
84 Chromium agreements. The 243 remaining differences cover 162
unstyled parents and 81 Ruby controls with a forced base break.
An unstyled parent in Chromium can expose the child's rectangle.
Giving the parent a background or relative positioning changes the
reported rectangle without moving the text. [M42](#m42-remaining)
records the same effect with nested readings.

### Original comparisons and separate controls

Chromium rejects three CSS Ruby display roles used on 35 pages.
Substituting its computed roles on temporary copies makes 14 match.
Of the other 21, 18 match in at least one [M47](#m47) reduction.
The six additional controls below isolate the last three. The browser
extractor captured each temporary input twice. Five matched on all
three measures. Removing or changing an authored feature in a control
does not qualify the original page.

| Page | Further change to the temporary copy | Result |
|---|---|---|
| `block-ruby-001` | With inline readings, compare normal and isolated base wrappers | Normal matches. With isolation, Chromium puts eight Han characters on one 128 px line in a 40 px box. Radiant wraps to four lines under **FT-23**. |
| `ruby-box-model-001` | With inline readings, give the outer Ruby a background or relative positioning | Both match. The original level boxes retain [CSS Ruby §3.3](https://drafts.csswg.org/css-ruby-1/#box-style) sizing. |
| `ruby-intra-level-whitespace-003` | With inline generated bases, give the Ruby and the reading wrapper a background or relative positioning | Both match. The generated text already agreed on position. |

The other 22 originals retain the [M42](#m42-remaining) and [M49](#m49)
differences. Eight concern base gaps, four annotation hiding, four float
placement and two parallel breaks. The last four concern preserved
spaces beside an empty reading, a reading over a nonbreaking space
and two separators across visible readings. See [M38](#m38),
[M45](#m45) and [M50](#m50). All 39 authored test and reference
pixel counts held from M51. Nineteen pairs are identical in Radiant
and twelve in Chromium. RI-385 remains separate.

In `ruby-align-space-around`, both engines put the three first-line
glyphs at x = 21, 80 and 139 px. Both put the reference glyphs at 16,
80 and 144 px. The reference assumes four opportunities. Both layouts
justify the two word separators and divide one additional share between
the ends, as described by
[CSS Ruby §4.3](https://drafts.csswg.org/css-ruby-1/#ruby-align-property).
Changing the horizontal distribution would introduce a browser
difference. The remaining vertical difference is the M33 base gap.

### Verification

The native suite passed 1,343 tests, skipped live MIDI and reported two
disabled tests. The integrated Radiant baseline passed 8,279 tests
with 288 accepted partials, 20 skips and no failures. It includes all
776 sizing cases, 139 positioning cases and 339 UI automation checks.
Writing modes had 1,824 full matches and 156 accepted partials.
The 124 focused, 184 hosted, 13 break and 72 export tests passed.
The 56 horizontal checks, 57 tables, 100 iframe adoptions, row subgrid,
named timeline, mask and frameset checks, 11 layout and nine browser
tests, both cast checks and generated names passed. These groups
overlap. The last Lambda baseline after the host change passed 5,329
with six skips. M52 changed Radiant and its tests only.

The local evidence is in `temp/ri-five/`. See `native43.log`,
`baseline43.log`, `r194.log`, `bidi194.log`, `break194.log`,
`pdf194.log`, `layout194.log`, `online194.log` and `recheck194.log`.
Use `bash temp/ri-five/audit52.sh 194`,
`python3 -B temp/ri-five/extra52.py 194` and
`python3 -B temp/ri-five/finish52.py 194` with the retained captures.
`M52/comparisons.csv` and `M52/remaining.csv` contain the original
results. The separate controls are in `M52/controls*.csv`,
`M52/reductions.csv`, `M52/additional.csv` and `M52/mixed.csv`.

<a id="m53"></a>
## M53 — Inline static positions and reading space

**2026-12-29.** [D10.1.10](../../doc/Lambda_Formal_Design.md#d101-document-formats)
applies to both the original pages and the controls. Chromium's
placement of automatic insets gives a useful check on the part of the
line occupied by the base. Its spacing above an empty base conflicts
with [M33](#m33-explicit-zero-size-base-envelopes-remain-present).
Keep the native base geometry. Radiant owns the implementation under
**D9.1.3v2**.

### Static positions

In `ruby-base-container-abs` the source child has absolute positioning.
It correctly contributes no width to the base. Its automatic horizontal
position was still at x = 36.4 px after the reading widened the empty
base to 16 px. It now sits at x = 44.4 px. Chromium gives 44.41 px.

* [CSS Position 3 §3.5.3](https://drafts.csswg.org/css-position-3/#staticpos-rect)
  derives the static position from the hypothetical inline.
  [CSS Ruby §4.3](https://drafts.csswg.org/css-ruby-1/#ruby-align-property)
  distributes the extra column space. The alignment pass excludes
  out-of-flow children when pairing bases and readings. It now uses
  the saved distribution to update their static positions in source
  order. Text rectangles carry their own increases in advance. An
  inline-block keeps its border-box width, so the position calculation
  uses the space at its column edges. Explicit insets stay fixed.
  This path covers unfragmented horizontal left-to-right Ruby.
* With `line-height:1` on the same page, the base and reading agreed
  with Chromium but the child was at y = 8 px instead of 32 px.
  The line had grown by 24 px after capturing the static position.
  The line now tracks the space actually added on each side. Automatic
  positions and self-alignment use the resulting base line even when
  the positioned child precedes or follows the entire Ruby.
  The reduced page now matches on all three measures. The original
  uses `line-height:3` and retains the separate M33 difference.
* [CSS Ruby §3.6](https://drafts.csswg.org/css-ruby-1/#line-spacing)
  reserves space on the side that needs it. A reading above a base
  could consume the apparent space below another base on the same
  line. Two 10 px readings on opposite sides of a 20 px base now
  produce 40 px in either order. A later tall text run or atomic box
  can occupy part of the previously reserved space. The shared
  baseline calculation accounts for that overlap.

The [dynamic layout tests](../../radiant/test/test_layout_dynamic_gtest.cpp)
`RubyStaticInlinePositionsFollowTheAllocatedColumn` and
`RubyStaticPositionsUseTheBaseLineAfterReadingGrowth` reproduce the
defects on initial and retained layout. The first runs are in
`r197pre.log`, `r198pre.log`, `r199pre.log` and `r200pre.log`.

One of the 56 horizontal pairs caught a regression in the first
correction. The positioned child between a base and a reading moved
from 40 to 60 px in the explicit container only. The equivalent
anonymous container borrows its parent's style and has no independent
inline root. Layout now visits just the source range that generated
that container under [CSS Ruby §2.2](https://drafts.csswg.org/css-ruby-1/#box-fixup).
The regression test checks the next child outside the range as well.
All 56 pairs agree again. The paint difference dropped from 440
pixels to zero. See `r202pre.log`, `q201.out` and `q202.out`.

Each group below used two identical captures in HeadlessChrome
152.0.7977.42. The groups overlap. An agreement here measures only
the indicated coordinate of the positioned child. No group lost a
previous agreement on that coordinate.

| Local page | Coordinate and variation | Before | After | Rows |
|---|---|---:|---:|---:|
| `col197` | x with auto and explicit insets, alignments and margins | 328 | 420 | 420 |
| `col198` | x with atomic children, surrounding alignment and direction | 72 | 207 | 234 |
| `col199` | y across line heights, reading positions and insets | 552 | 612 | 784 |
| `col200` | y with preceding content, a break or a second reading | 375 | 627 | 660 |
| `col201` | y with following content, including a repeated tall-font control | 528 | 735 | 825 |

The 27 horizontal differences in `col198` are all in right-to-left
flow. See [RI-386](../Radiant_Issue_Ledger.md#ri-386). All 495 ordinary,
forced-break and adjacent-reading rows in `col200` agree. Of the 33
remaining rows with tall preceding text, 30 have empty bases and three
use a bottom inset with an under reading. In `col201` all 90 differences
have empty bases. The wider line-height sweep in `col199` includes
empty and hidden readings and lines exactly as tall as the base and
reading together. These controls do not change the imported results.

### Original comparisons and independent checks

All **155 of 212** matches remain. No standalone comparison changed
score since [M52](#m52). The command still exits 1 for **57 differences**.
No case skipped or failed to execute. The 119 original matches, the
18 additional matches against the original captures and the 18 gains
from independently verified captures remain separate. M53 changed no
fixture, capture, tolerance or gate.

* On **35** documents Chromium rejects `ruby-base`,
  `ruby-base-container` or `ruby-text-container`. Substituting its
  computed roles in temporary copies gives **14** matches. Each
  of the other **21** has at least one matching further reduction
  in [M47](#m47) or [M52](#m52). These include changes to readings,
  whitespace, font metrics, forced breaks or wrapper geometry.
* For the other **22** documents the official extractor produced
  identical geometry on two runs of each unmodified copy. These also
  reproduced the fresh captures. The controls below change one or
  more features on separate copies. Each document has a matching
  control. Such a match narrows the cause of a difference. It cannot
  establish conformance of the whole original page.

| Pages | Native behavior retained | Change that produced agreement |
|---:|---|---|
| 8 | [M33](#m33-explicit-zero-size-base-envelopes-remain-present) keeps readings adjacent to empty or zero-size bases | Use unit line height, supply a nonempty base with the inherited font, or restore an in-flow child. The floated child also needs the float check below. |
| 4 | [CSS Ruby §2.4](https://drafts.csswg.org/css-ruby-1/#autohide) and native hiding rules | Change repeated text or make the collapsed reading visible. |
| 4 | [M45](#m45) and [M49](#m49) keep floats in the containing block | Remove the float, turn it into an inline-block, or place it outside Ruby. |
| 2 | [CSS Ruby §3.4](https://drafts.csswg.org/css-ruby-1/#line-breaks) requires parallel break opportunities | Remove inter-annotation whitespace and prevent wrapping. |
| 1 | [M45](#m45) preserves five lines in `break-spaces-crash` | Remove the empty reading or the width constraint. |
| 1 | [M38](#m38) keeps the reading above its own base in `rbc-rtc-basic-001-ref` | Use one font or replace the nonbreaking space with a kana character. |
| 2 | [M50](#m50) collapses adjacent separators across visible readings | Set the readings to inline display. In `ruby-bidi-002-ref`, removing inter-tag whitespace also suffices. |

### Disposition under D10.1.10

The browser's unsupported roles change the box tree. The table groups
the affected documents by what the browser ignored. The numbers count
documents, including references. A document appears in exactly one row.
The [M42 checks](#m42-remaining) also tested the values with
`CSS.supports`. Retain [CSS Ruby's internal roles](https://drafts.csswg.org/css-ruby-1/#ruby-display)
and the native anonymous-container checks.

| Additional roles in Radiant | Documents | Coverage |
|---|---:|---|
| `ruby-base-container` | 18 | Block 001, bidi, box generation, dynamic removal, inlinization, whitespace and line breaking |
| `ruby-base-container` and `ruby-text-container` | 10 | Blocks 002 through 004 and their references, the basic container page and the three root cases |
| `ruby-base` | 1 | `rb-display-001` |
| `ruby-text-container` | 1 | `ruby-dynamic-removal-004-crash` |
| All three | 5 | `ruby-001`, both box model and both internal box documents |

The 22 other comparisons exercise the spacing, hiding, float and
break rules above. Across their 55 variants, 35 match on elements,
text and spans. The 22 unmodified copies still differ. The 57 original
differences stay visible in [RI-367](../Radiant_Issue_Ledger.md#ri-367).
Inspect the original and reduced scores side by side before changing
any rule. A browser update that implements a missing role would warrant
a new comparison with equivalent box trees.

Seven already-failing documents retain a lower element or text score
than at the start of this investigation. The two `block-ruby-003`
documents and `root-ruby-ref` agree with browser roles. The first two
`ruby-box-generation` documents additionally agree after removing
inter-tag whitespace. [M36](#m36), [M37](#m37) and [M45](#m45)
record the earlier score changes, including `break-spaces-crash`
and `ruby-float-handling-001`. All original full matches remain.
Of 39 authored test and reference pairs, 19 paint identically in
Radiant. The 39 pixel counts and all 362 multicolumn scores are
unchanged since M52.

### Verification

Tested the debug build of Lambda `ca81cb6bd` and Radiant `404f44f`
with the working changes through M53, input `a7fdfc4` and test data
`59991c1d0`. The standalone executable and the Lambda host returned
the same 212 scores. Fresh captures gave the same set of matches.
The saved `rt-display-blockified` includes the old report. Its float
still differs with that report absent. No diagnostic CSS was applied
to any original comparison.

The 126 focused dynamic tests, 184 hosted layout and text tests, 13
line-break checks, 72 PDF and export checks, 11 layout tests and nine
browser integrations passed. These groups overlap. The row subgrid,
named timeline, mask exports, frameset navigation and drag replays,
57 tables and 100 adoption trials passed. Both layout cast checks,
the generated name check and `make check-formal-index` passed.

`make -C radiant test-native` passed 1,345 tests. Live MIDI skipped
and two tests were disabled. `make test-radiant-baseline` recorded 8,279
passes, 288 accepted partials, 20 skips and zero failures. All 776
sizing, 139 positioning and 339 UI tests passed. Writing modes had
1,824 matches and 156 accepted partials. `make test-lambda-baseline`
passed 5,329 tests with six skips. Both baseline commands exited
successfully. The separate `wpt-css-ruby` command still exits 1.

The local evidence is under `temp/ri-five/`. The source changes and
their verification belong to the owners identified by **D9.1.3v2**.

| Evidence | Files |
|---|---|
| Original results and diagnostic variants | `M53/comparisons.csv`, `M53/controls-by-document.csv`, `M53/same-roles.csv`, `M53/mixed.csv` |
| Initial, current and browser coordinates | `M53/positions197.csv` through `M53/positions201.csv` |
| Fresh controls and comparison replay | `ext195.log`, `ext196.log`, `recheck202.log`, `replay53.log`, `controls53.log`, `checked53.log` |
| Focused verification | `r202.log`, `bidi202.log`, `break202.log`, `pdf202.log`, `layout202.log`, `online202.log` |
| Native and integrated results | `native46.log`, `baseline46.log`, `lambda-final13.log`, `ruby202.json`, `ruby202-fresh.json`, `rubylambda202.json` |

<a id="m54"></a>

## M54 — Forced breaks and right-to-left static positions

**Completed 2026-12-29.** Tested the working changes on Radiant
`c3a23e1`, Lambda `66d18b4fb`, input `a7fdfc4` and test data `59991c1d0`.
Native code and tests belong to Radiant under **D9.1.3v2**.

### Forced breaks

[RI-385](<../Radiant_Issue_Ledger (fixed).md#ri-385>) arose because the
outer bidi paragraph treated the entire isolate as one object even when
it contained a forced break. The source collector now projects one object
per uninterrupted part and carries the paragraph boundary through nested
isolates. The inner paragraph index selects the correct object across
line wrapping. The visual line end includes the break, and each inline
supplies its own start and end decoration widths. See
[CSS Writing Modes §2.2](https://www.w3.org/TR/css-writing-modes-3/#unicode-bidi).

Both hosts match all five measured coordinates on **384 of 384** M51
controls, up from 255. The regression
`ForcedBreakSplitsTheOuterBidiParagraphThroughIsolates` covers a preserved
newline, nested isolates, sliced decoration and cloned padding.

### Right-to-left Ruby

[RI-386](<../Radiant_Issue_Ledger (fixed).md#ri-386>) concerned the
inline axis of a positioned child with automatic insets. The ordinary
bidi cursor lost the space allocated to an empty or expanded base.
The hypothetical inline now uses the segment's measured advances and
alignment space. Its resolved bidi level selects the physical margin
edge. Readings can affect a hypothetical neutral's direction in source
order. They supply no base advance. Real readings keep their separate
formatting context and follow the visual order of the paired bases.
An outer isolate moves an already resolved cursor with its contents.
See [CSS Position, static-position rectangle](https://www.w3.org/TR/css-position-3/#staticpos-rect).

**D10.1.10** requires the isolation and segment order in
[CSS Ruby §3.5](https://www.w3.org/TR/css-ruby-1/#bidi). In Chromium
152.0.7977.42 the original M53 page places consecutive Latin bases
left to right between A and Z. Applying only `ruby { unicode-bidi: isolate }`
orders the segments right to left. Both browser runs were repeated.
For two 60 px segments starting at x = 160, the first reading now
occupies x = 220–280 and the second x = 160–220. A 5 px child before
the second base starts at 215. With an empty centered base in a single
60 px column at x = 220, its right edge is 250.

| M53 horizontal controls | Before | After | With explicit container isolation in Chromium |
|---|---:|---:|---:|
| Right-to-left | 12/39 | 30/39 | 39/39 |
| Other | 195/195 | 195/195 | 195/195 |

All nine original differences are at the next base or after the last
reading. All 104 further isolated numeric, punctuation and atomic
controls agree. `RtlRubyStaticPositionsFollowTheVisualColumnAndResolvedRun`
checks initial and retained layouts. The 18 pre-existing empty-base
vertical differences in `col198` are unchanged. The other M53 controls
retain their vertical scores. On the isolated horizontal controls,
`col200` and `col201` match 660/660 and 825/825 respectively.

One text node can supply visual runs on both sides of the cursor. For
Hebrew alef followed by Latin X, assigning the full advance to the first
source character moved the cursor from 268 to 220 px when an unstyled
span around X was removed. Splitting the measured advance by embedding
level preserves the glyph widths and the total. All 12 pairs now agree
with and without that span. See
`RtlRubyStaticCursorCanFallBetweenRunsOfOneTextNode` and `retest.log`.
Absolute fallback glyph metrics can still differ between hosts and
Chromium. In separate probes, two entirely empty columns and two
centered bases with punctuation-only readings also differ from Chromium.
These cases lie outside the 39 M53 controls.

All 212 original Ruby scores are identical to M53. The independent
suite still exits 1 with 155 matches and 57 differences under
[RI-367](../Radiant_Issue_Ledger.md#ri-367). No reference or tolerance
changed. The 62 hosted document checks include
`RetainedForcedBreaksKeepTheirVisualLineEnd` and
`InlineStaticPositionsUseSignedIndentAndResolvedBidiCursor`. All passed.
Local evidence under `temp/ri-four/` includes `final/col187.csv`,
`final/col198.csv`, `col198-rubybrowser.json`, `final/isoscore`,
`host-final/ctrl.log`, `hostctrl-final.log` and `ruby-final.log`.

The native suite passed 1,351 tests. Live MIDI skipped and two
performance tests were disabled. The integrated Radiant gate passed
with 8,279 full matches, 288 accepted partials, 20 skips and zero
failures. [RI-387](../Radiant_Issue_Ledger.md#ri-387) records the six
pre-existing static failures in the separate standalone gate. See
`gateowner.log`, `gatehost.log` and `origlayout.log` under `temp/ri-four/`.
