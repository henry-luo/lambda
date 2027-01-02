# HTML, CSS and SVG Support

Radiant is Lambda's HTML/CSS/SVG layout, rendering and interaction engine. It turns a document into laid-out boxes and paints them, and it is the engine behind four commands:

| Command | What Radiant does |
|---|---|
| `lambda layout page.html` | Resolves CSS, lays the page out and writes the computed view tree (every box with its position, size and resolved style) as JSON. |
| `lambda render page.html -o out.svg` | Lays the page out and paints it to SVG, PDF, PNG or JPEG, chosen by the output extension. |
| `lambda view page.html` | Opens the page in an interactive window. Page scripts run on LambdaJS; links, forms, scrolling, selection and animations are live. |
| `lambda edit doc.md` | The viewer as an editor: rich text for Markdown and HTML, a drawing editor for SVG. |

HTML and XHTML are browsing inputs. XHTML (`.xhtml`, `.xht`, or `application/xhtml+xml`) uses strict XML parsing and emits the same HTML names for the DOM/CSS/layout pipeline (**D10.1.4**); XML case sensitivity, whitespace and foreign namespaces are preserved. LaTeX, Markdown, XML, Lambda script results and diagram sources reach Radiant through document converters. Explicit paged rendering also accepts Markdown (through its browsing loader and GitHub-style stylesheet), XSL-FO (`.fo`, `.xslfo`), native Radiant page documents (`.rpd`) and fixed PDF pages. These paged inputs have a narrower formatting profile than the browsing engine; see [§8.1](#81-paged-media-and-formatting-inputs) and [Lambda_CLI.md](Lambda_CLI.md).

DocBook 5.x `.xml` documents can be opened directly with
`lambda view test/input/docbook/showcase.xml`. Namespace-aware XML dispatch
selects the shipped `lambda.doc.docbook` package and its upstream xslTNG CSS
(D9.3.4). The current profile covers core document structures, tables, notes
and navigation; [DocBook format support](Markup_Formats_Support.md#312-docbook)
records the remaining gaps. Transformation parity and Radiant layout coverage
are separate checks, and the original CSS retains external font imports.

**Document and views.** Browsing CSS and layout use the parsed Lambda/Mark DOM, and scripts mutate those same nodes. Paged composition uses the browsing layout with print styles and fragmentation hooks. The DOM-embedded views are its workspace; published editions retain independent fragments, page geometry, fonts and image resources. Returning to browsing requires a browsing relayout. Resource ownership follows **D5.5.1** and **D5.1.4** in [Lambda_Formal_Design.md](Lambda_Formal_Design.md). See [Lambda_Doc_Pipeline.md](Lambda_Doc_Pipeline.md).

> **Status (alpha, audited 2026-10-10; focused text/image/clip/focus/export checks refreshed 2026-10-12; paged Markdown, overfull-line, collapsed-border and HTML-default checks added 2026-10-14; SVG enhancements refreshed 2026-10-18).** This matrix describes the current source in `lambda/input/css/`, `lambda/dom/`, `radiant/` and `lib/font/`, with focused native, UI and export evidence. Legend: ✅ supported · ◐ partial, with remaining gaps stated · ❌ not supported. *Parsed only* means syntax is accepted without a consumer; *not verified* means implementation or runtime evidence is insufficient. Support in browsing, raster output, vector export and explicit paged composition can differ.

The 2026-10-15 qualification repair closes the registered Hebrew and gradient
edge comparisons with their original tolerances. The eight selected export
groups include marker, transform, shadow, emphasis and text-background controls;
raster/SVG/PDF wavy skip-ink patterns also pass. Fixed-PDF imports, body column
rules, caption continuations, definite-height fragment tails and the named
opacity/layered-background exports have focused passing evidence. Native text
and layout passes 127/127; the complete CSS scope passes 965/965. All eighteen
registered layout cases now match their qualified references, including the two
HTTP origin/CORS fixtures. All 53 FO/native fixture pairs pass preview and
physical-PDF comparisons; unequal column widths reflow real lines, and tall
notes continue across same-width pages. The full input gate records 4,308/4,318;
three later paged repairs pass focused replay, leaving seven export groups to
resolve. The Radiant aggregate retains additional layout failures and legacy
paged debt; kitchen-sink teardown no longer crashes but still retains tracked
allocations. Work stopped at the user's request with these limits recorded in
the [qualification register](../vibe/impl/Radiant_CSS_Qualification.md). No pixel
tolerance or imported-PDF baseline was loosened.

Recent implemented areas include namespace/language/direction selectors, live CSSOM declarations and rule interfaces, custom-property computation, typed CSS math and grid tracks, SVG text/references, responsive image selection, and explicit paged HTML/FO/native/PDF output. The remaining gaps are listed in the relevant rows. Detailed implementation history and qualification limits live in the [active CSS support plan](../vibe/impl/Radiant_Impl_CSS_Support.md), [SVG support record](../vibe/impl/Lambda_Impl_SVG_Support.md) and [paged-media record](../vibe/impl/Radiant_Impl_Paged_Media.md).

The [2026-10-18 SVG enhancement](../vibe/impl/Radiant_Impl_SVG_Support.md#14-outstanding-work-follow-up)
adds individual 2D transforms, CSS paint animation/transitions,
`feComponentTransfer`, rect/circle/ellipse CSS geometry and current-DOM saves
with selected virtual-frame snapshots (**D10.1.6–D10.1.7**). Focused interactive,
export/reopen and scoped sanitizer checks pass. Broader resource combinations,
Linux/Windows execution and a green aggregate qualification remain outstanding;
network sprites are deferred. See [§15](#15-svg) and [§17](#17-output-targets)
for the demonstrated scope.

To check a feature yourself, lay the page out and read the JSON, or render it and look:

```bash
lambda layout page.html --view-output tree.json   # boxes and resolved styles, per element
lambda render page.html -o page.png               # what the raster painter draws
lambda render page.html -o page.svg -vw 800       # vector output at an 800 px viewport
lambda render report.html --paged -o report.pdf  # physical pages from print CSS
lambda render notes.md --paged -o notes.pdf      # Markdown pages from its print stylesheet
lambda view report.html --paged                  # native print preview
```

`lambda layout` writes its JSON to the `--view-output` file. Without that option it writes `./temp/view_tree.json` under the current folder, and silently writes nothing when that folder has no `temp` subfolder. Its `-o` flag is accepted but ignored.

**Contents:** [Conformance](#1-conformance-summary) · [HTML](#2-html) · [Selectors](#3-css-selectors) · [At-rules](#4-at-rules) · [Cascade](#5-cascade-inheritance-and-custom-properties) · [Values](#6-values-units-and-functions) · [Properties](#7-css-property-coverage) · [Layout](#8-layout-modes) · [Box model](#9-box-model-and-sizing) · [Backgrounds](#10-backgrounds-and-borders) · [Text and fonts](#11-text-and-fonts) · [Effects](#12-visual-effects) · [Animation](#13-transitions-and-animations) · [Interaction](#14-interaction) · [SVG](#15-svg) · [Images](#16-image-formats) · [Output](#17-output-targets) · [Known limitations](#18-known-limitations) · [Related](#19-related-documentation)

**Custom-token serialization (2026-10-07).** Authored and computed custom properties preserve quotes, number/escape spelling, UUIDs, whitespace and comments through `var()` substitution. Shared winning declarations and caller-owned pools follow **D5.5.1**. New token boundaries receive empty comments; typed registered colors use computed serialization. Parser fixes retain comment-only values and normalize escaped EOF, strings and missing block delimiters. The permanent fixture improves from 3/43 to 43/43. The consecutive-token WPT improves from 65/72 to 69/72; three old comment-removal expectations conflict with [CSS Custom Properties 2 §4.1](https://drafts.csswg.org/css-variables-2/#serializing-custom-props). Chromium agrees on 26 checks, with seventeen explicit comment-preservation differences. Debug gates pass 6,288 Lambda/input cases and 4,054 Radiant cases plus 352 recorded partials. ASan/release pass 252 native cases, 563 assertions, repeated evaluations and dynamic layouts; release memory ceilings hold. The refreshed runtime-only CLI passes nine SQLite fixtures in both execution tiers with forced collection and zero tracked allocations. The strict boundary audit remains at 260 against 165. The registry remains 386 names; complete CSSOM, substitution limits, consumer reclassification and P0–P5 remain open. [Implementation record](<../vibe/impl/Radiant_Impl_CSS_Selector_Property_Support (retired).md>).

Network-managed image loading discovers inline CSS URL dependencies before
snapshot paint, including untouched HTML attributes, inline custom properties,
function/list values and script style edits. RI-064 reuses the stylesheet URL
walker and existing scheduler; five HTTP PNG/request controls and the116-case
online suite qualify this path. Declaration scratch follows **D5.5.1** and native
ownership **D9.1.1v4 / D9.1.3v2**. The finite resource wait and **D10.1.7** virtual
frame do not change; complete network readiness or new image consumers are not
claimed.

Horizontal intrinsic heights retain forced `<br>` lines across non-atomic inline
text descendants. RI-065 uses the existing line formatter for these structured
runs, preserving mixed fonts and restoring selected fragments under **D5.5.1**.
Direct text keeps its scalar path. Eleven PNG controls cover nested/direct breaks,
contents wrappers, mixed sizes, whitespace, consecutive lines and hidden breaks;
repeated width queries and live visibility changes have native checks. RI-066
measures auto column bases through the existing constrained basis path and uses
collected flex items across contents wrappers before centering. This
milestone covers browsing horizontal text/BR flow; vertical, paged and atomic
inline height estimation retain their existing coverage.

Intrinsic margin queries resolve custom properties and font units on the child
whose margins are measured, with vertical percentage math using its containing
inline basis (RI-104, **D5.5.1 / D9.1.3v2**). This prevents NaN contributions from
collapsing otherwise valid grid rows. Focused native tests cover live variable
changes, differing parent/child fonts, percentage math and shrink-to-fit widths;
seven corresponding geometry states agree with Chromium.

Row-flex cross-height queries distinguish available width from the assigned
content width. RI-067 measures intrinsic block-size keywords and their min/max
clamps after main-axis flexing, so a small preferred width does not keep a tall
wrapped height after an item grows. The query mode is part of the retained
height key (**D5.5.1**). Twenty-two PNG/Chromium controls cover growth, shrinkage,
normal/intrinsic/fixed cross sizes, box edges, descendant percentages and a row
inside a column; native checks cover resizing and separation of both query modes.

Horizontal grid row contributions resolve percentage widths against the solved
column area. RI-068 shares placement's preferred-size resolver with measurement
and uses the existing track-sizing algorithm for height-at-width queries, with
selected geometry restored under **D5.5.1**. Twelve PNG/Chromium controls cover
percentage, calculated, automatic, fixed and zero widths, box edges and min/max
constraints, including a grid inside a centered flex item. Native checks cover
live resizing and repeated query rollback. Vertical intrinsic height estimation
retains its existing coverage.

Intrinsic height queries resolve preferred widths from variables, math functions
and element-owned units, then apply existing min/max constraints and box sizing.
RI-069 keeps assigned flex/grid widths separate from this preferred-width path
(**D5.5.1**). Sixteen PNG/Chromium controls cover variable fallbacks, `calc`,
`min`/`max`/`clamp`, width limits, percentage and content/border-box edges, and
font-relative units. Native checks cover live style changes and query rollback.

## 1. Conformance Summary

Layout conformance is measured against a real browser. A test page is laid out with `lambda layout`, and every element box, inline span and text run is compared with the same page captured in headless Chrome through Puppeteer. The comparison allows 5 px, or a proportional allowance of 2.5–7 % where text measurement errors accumulate (`test/layout/test_radiant_layout.js`). A test passes when all three metrics match; a *partial* baseline entry records per-metric scores that must not regress. The layout corpora live in the `lambda-test` submodule and are linked as `test/layout/`.

| Suite | Result | Source | Notes |
|---|---|---|---|
| HTML parsing: html5lib tree construction | **364 / 364** | `test/test_wpt_html_parser_gtest.exe`, re-run 2026-09-28 | The test runs 7 of the 53 html5lib files in `test/html/wpt/` (`tests1`–`tests3`, `blocks`, `comments01`, `entities01`, `entities02`). The directory holds 1,560 cases; the other 1,196 are not run by any test. |
| CSS 2.1 (W3C CSS 2.1 test suite) | **9,234 of 9,857** historically recorded as passing (93.7 %) | Local `css2.1/baseline.txt`, dated 2026-05-10 | Historical audit only: this local archive/baseline is absent from the current checkout and is outside the gate. No current CSS 2.1 percentage is asserted. |
| Gated layout baselines (15 suites, below) | **1,874** recorded full passes and **1,403** partial of the 3,302-test historical inventory | `test/layout/data/<suite>/baseline.txt`, pass lists re-read 2026-10-10 | Run by `make test-layout-baseline` and `make test-radiant-baseline`; the suite list is `LAYOUT_BASELINE_SUITES` in the `Makefile`. |
| Other recorded layout baselines | CSS UI 1,354 + 101 partial of 1,459; CSS Box Alignment 312 + 2 of 335; `pretext` 428 of 488; real pages 22 + 25 of 51; website templates 1 + 169 of 170 | `baseline.txt` in `wpt-css-ui`, `wpt-css-align`, `pretext`, `page`, `web-tmpl` | Recorded but not part of the gate. `pretext` is CJK and Latin paragraph wrapping at many widths; `page` includes CSS Zen Garden and other real sites. |
| CSS Syntax (WPT `css/css-syntax`) | **38 / 44** pass, 6 skipped, 0 fail | `test/test_wpt_css_syntax_gtest.exe`, re-run 2026-10-10 | Skipped: four UTF-16 charset pages and two upstream-broken tests. |
| CSSOM View (WPT `css/cssom-view`) | 42 of 221 test files pass | `test/wpt/wpt_cssom_view_baseline.txt` | `getBoundingClientRect`, `getClientRects`, `elementFromPoint`, `offset*`, scroll APIs. |
| CSS Transitions (WPT `css/css-transitions`) | 1 of the 10 event tests the runner selects | `test/wpt/wpt_css_transitions_baseline.txt`, `test/wpt/test_wpt_css_transitions_gtest.cpp` | Only `events-*` and three transition-event files are run; see [§13](#13-transitions-and-animations). |
| HTML forms and `FormData` (WPT) | 115 passing files | `test/wpt/wpt_form_baseline.txt` | |
| DOM, events, ranges, observers | see [JS_DOM_Support.md](JS_DOM_Support.md) | `test/wpt/*_baseline.txt` | |
| Native views, paged composition and FO refinement | **500 / 500** paged; **124 / 124** retained reuse; both remaining paged export failures repaired | refreshed 2026-10-18 | Shared layout, captions/tables, provider replay/break choices, fixed/static furniture and retained paint have controls. FO/native preview and physical-PDF pairs pass. Independent raster equivalence, full PDF and release timing/size targets remain qualification limits; see the integration record. |
| SVG/vector primitives | **169 / 169** pass | normal `test_rdt_vector_gtest.exe`, re-run 2026-10-18 | Includes shared transform matrices, component-transfer arithmetic/alpha/color-space and compiled-table ownership/admission controls. The earlier 148-case ASan receipt is historical; current scoped sanitizer evidence is listed in §17. |
| SVG portable export | **162 / 162** SVG-fixture format checks pass | `test/svg/test_svg_export.cjs`, macOS 2026-10-18 | PNG/SVG/PDF at 1×/2×; initial and live edited CSS geometry also matches literal-attribute references with caches off/eager. The combined runner passes 178/180 checks; the two remaining failures are CSS-containment PDF output. See [§17](#17-output-targets). |
| Native DOM graphics/CSS providers | **78 / 78** pass | matching ASan `test_dom_range_gtest.exe`, re-run 2026-10-13 | Complete immutable publication, absence/conflicts/concurrency and lower-runtime ownership follow **D9.1.3 / D9.5.6 / D5.5.1**. 177 deferred /40 unapproved imports remain after eight removed state/layout imports; all four strict DSOs build and boundary closure is not claimed. |
| Export parity controls | **266 / 270** pass | `RenderOutputParity.*:CanvasWebGlExportTest.*`, protected `native_state45q_*`, 2026-10-13 | Independent references exercise PNG/SVG/PDF at both densities, including decorated/blurred/translucent shadows, source-ink overflow, group opacity and private capture margins. 38 raw assertions remain failed: ordered-background PDF edges, outside-stop PDF colors, styled vector clip fringes and coincident opacity-union PDF fringes. Core 6797; Radiant 5425 full /353 partial /1 skipped; scoped ASan 1169; 837 live assertions per runtime; SVG 126 formats /2466 assertions. Older PDF-input page regressions remain separate debt; this suite is not complete export conformance. |

The layout inventory below was counted on 2026-09-28. The 15-suite gate list and its recorded full/partial entries were checked again on 2026-10-10 and are unchanged; this is not a fresh browser comparison or a full current conformance percentage. Current focused checks are listed separately above.

The gated layout suites:

| Suite | Covers | Tests with a Chrome reference | Full passes | Partial |
|---|---|---:|---:|---:|
| `form` | WPT HTML forms plus form-state pages | 381 | 321 | 57 |
| `wpt-css-text` | CSS Text: breaking, bidi, hyphens, spacing, i18n | 980 | 550 | 430 |
| `wpt-css-inline` | CSS Inline Layout | 169 | 51 | 118 |
| `wpt-css-sizing` | CSS Box Sizing: intrinsic sizes, `aspect-ratio`, `stretch` | 776 | 270 | 506 |
| `wpt-css-images` | CSS Images: gradients, `image-set`, `image-orientation`, `object-view-box` | 56 | 56 | 0 |
| `wpt-css-tables` | CSS Tables | 57 | 57 | 0 |
| `wpt-css-lists` | CSS Lists and Counters | 60 | 42 | 18 |
| `wpt-css-position` | CSS Positioned Layout | 139 | 129 | 10 |
| `wpt-css-multicol` | CSS Multi-column Layout | 362 | 144 | 218 |
| `wpt-css-display` | CSS Display: `contents`, `flow-root`, … | 145 | 145 | 0 |
| `wpt-css-box` | CSS Box: `margin-trim` | 17 | – | – (no baseline recorded) |
| `puppertino` | pages built with the Puppertino CSS framework | 12 | 6 | 1 |
| `markdown` | Markdown documents rendered through HTML | 58 | 13 | 45 |
| `bootstrap` | pages built with Bootstrap | 20 | 20 | 0 |
| `tailwind` | pages built with Tailwind CSS | 70 | 70 | 0 |

## 2. HTML

The HTML parser (`lambda/input/html5/`) is a WHATWG HTML5 tokenizer and tree builder: all insertion modes, the adoption agency algorithm, foster parenting, SVG and MathML foreign content, and quirks mode, parsing with scripting enabled. Its conformance figure is in [§1](#1-conformance-summary). HTML presentational attributes are listed in [§5](#5-cascade-inheritance-and-custom-properties).

Elements with special behaviour:

| Element or feature | Status | Notes |
|---|---|---|
| `<script>` | ◐ | Parser-discovered inline and external (file and HTTP), `defer`, `async` and `type="module"`, with `DOMContentLoaded`, `document.readyState`, `load` and timers. External success dispatches the script element load event after evaluation/microtasks with restored currentScript; fetch failures dispatch error and runtime throws still complete loading (RI-184). Completion preserves pending stylesheet writes. `lambda layout`, `lambda render` and `lambda view` run page scripts. Connected DOM-created inline classics execute synchronously after insertion or a source text change. Fragment markup stays inert, reinsertion and clones of started scripts preserve that state, and nested scripts share the caller's microtask checkpoint. Connected external classics and modules prepare once and execute asynchronously, including explicit async=false ordering. Modules share the existing evaluator, imports and evaluation cache; nested source entry preserves its enclosing callback's task boundary. Dynamic inline modules and body parser-arrival replay remain open ([implementation record](../vibe/Lambda_Issue_Ledger.md#online-dynamic-script-preparation), **D9.1.3v2 / D8.4.4 / D10.1.7**). Web Workers remain unsupported, and `WebSocket` is an inert stub. See [JS_DOM_Support.md](JS_DOM_Support.md). |
| `<style>`, `<link rel="stylesheet">`, `<base href>` | ✅ | The first applicable HTML base resolves initial CSS, scripts, modules and images without replacing document identity; empty or invalid first bases do not select later bases (RI-109, **D9.1.3v2**). See [§5](#5-cascade-inheritance-and-custom-properties). |
| `<meta name="viewport">` | ◐ | Width/height and scale hints are parsed. Desktop layout retains the host's CSS viewport. Mobile adaptation and the complete viewport metadata algorithm remain unverified. |
| `<input>`: `text`, `password`, `email`, `url`, `search`, `tel`, `number` | ✅ | In `lambda view`: caret, selection, undo, IME and password masking, all native. |
| `<input>`: `checkbox`, `radio`, `range`, `submit`, `reset`, `button`, `hidden` | ✅ | `accent-color` is honoured. |
| `<input type="image">` | ◐ | A loaded `src` uses shared image paint. A native click selects an integer CSS-pixel point for dialog results and ordered form entries. The regression covers a button with explicit dimensions and an SVG source in PNG, SVG and PDF. Natural-size and broken-image fallback parity and broader pointer geometry remain open (RI-140, **D9.1.1v4 / D9.1.3v2**). |
| `<input>`: `color`, `date`, `time`, `month`, `week`, `datetime-local` | ◐ | Laid out at browser sizes but drawn as plain text boxes; no native pickers. |
| `<input type="file">` | ◐ | A painted *Choose File* button supports the tested `::file-selector-button` font, colour, padding and border styles. No OS file picker; broader native-control fidelity remains open. |
| `<select>`: drop-down, `multiple`/`size` list box, `<optgroup>` | ◐ | Ordinary controls work in `lambda view`. HTML parsing preserves the customizable button, `<selectedcontent>` and rich option descendants. Wrapped options share one order across sizing, paint, selection and DOM collections. JavaScript documents mirror selected option markup on binding, selection changes and form reset. Connected subtree changes refresh the mirror by the next microtask checkpoint. Exact parser and post-connection timing and customizable picker paint remain open (**D9.1.1v4 / D9.1.3v2**). |
| `<textarea>` | ◐ | PNG, flat SVG and PDF paint the initial text or the current value, including a script-assigned empty value. Text wraps and clips to the control. Pointer and keyboard navigation distinguish the two caret positions at a soft wrap. Page paint and editing follow **D10.1.6** and **D10.2.1**. |
| `<button>`, `<fieldset>`, `<legend>`, `<output>` | ✅ | Inline-button intrinsic boundaries and line-fill lookahead share the used-display atomic context; internal label indentation cannot force an outer wrap (RI-100, `render_inline_button_context.test.cjs`). |
| Button `command` and `commandfor` | ◐ | Buttons reflect built-in keywords and case-sensitive custom commands. The target resolves by ID in the source tree or through `commandForElement`. Trusted, cancelable `CommandEvent` dispatch precedes the popover or dialog action. Form submit and reset take precedence. The invoker is exposed through retargeted event `source` and becomes the default CSS anchor for a popover it opens (JS13-L15, **D9.1.3v2 / D9.5.6v2**). |
| `<label>` | ◐ | `HTMLLabelElement.control` and `.form` resolve explicit and nested associations in the current source tree. Labelable controls expose the same live `NodeList` across DOM moves, while a hidden input's `labels` getter returns `null`. The DOM behavior package forwards uncanceled clicks to enabled controls, preserves native device metadata, and respects interactive descendants. `focus()` delegates when the label has no focusable area. Control `:active` during a label press and wider trusted-pointer coverage remain open (**D9.1.3v2 / D9.5.6v2 / D10.2.1**). |
| `<datalist>` | ◐ | The element remains hidden. `HTMLDataListElement.options` is a live collection and eligible `HTMLInputElement.list` lookups follow the first matching ID in the input's own tree. The suggestion picker and range tick marks remain open (**D9.1.3v2 / D9.5.6v2**). |
| `<progress>`, `<meter>` | ◐ | Logical em-based UA dimensions and baseline offset follow the computed font and writing mode. Numeric DOM properties and native paint read the same normalized values. Raster, flat SVG and flat PDF draw the progress fraction or the meter's threshold color. Logical direction and `accent-color` affect the progress fill. Indeterminate snapshots have a distinct segment. Both expose live `labels`. Animation, vendor-specific pseudo-elements and paged paint remain open (**D5.5.1 / D9.1.3v2**). |
| Constraint validation | ◐ | `required`, `type`, `min`, `max`, and `step` feed a shared native validity calculation for static CSS, live CSS, and the DOM ValidityState object. `minlength`/`maxlength` and full HTML `pattern` syntax still need broader checks; static pattern matching currently uses the RE2 subset. See [Lambda_Packages.md §10.3](Lambda_Packages.md#103-dom--browser-behaviour-for-html). |
| Form submission and `FormData` events | ◐ | Button activation and `requestSubmit()` dispatch a trusted, cancelable `SubmitEvent`. Submission and `new FormData(form, submitter)` dispatch a bubbling `FormDataEvent` with editable entries in source-tree order. Direct `submit()` bypasses validation and the `submit` event. Entry-list construction blocks recursive submission on the same form. GET submission replaces the action query, preserves its fragment and honors the submitter's action and target overrides. Legacy encodings, named controls that shadow form methods and full POST navigation are deferred (JS13-L12, **D9.1.3v2 / D9.5.6v2**). |
| Tables | ✅ | `border`, `cellpadding`, `cellspacing`, `bgcolor`, `rowspan`/`colspan`, `<col span>`; layout in [§8](#8-layout-modes). |
| `<ol>`, `<ul>`, `<li>` | ✅ | `start`, `reversed`, `<li value>` and HTML `type` marker hints reach layout. The hints use author-hint precedence, so author CSS and `revert` can override them. A live `type` edit refreshes inherited markers. Native CSS/layout ownership follows **D9.1.1v4 / D9.5.6v2**. |
| `<img>` | ◐ | Intrinsic and density-corrected sizes, dimension attributes, `srcset` without `src`, density/width candidates and media-conditioned `sizes` use the shared responsive selector. Percentage maxima preserve shrinking min-content contributions with dimension hints; nine native/browser controls cover table cells, inline wrappers, authored minima and decoration through retained layout at 1×/2× (`ResponsiveImageMinimaRetainBoxAndAuthoredFloors`). A broken inline image can paint its `alt` text. Details and limits are in [§16](#16-image-formats). |
| `<picture>` | ◐ | Preceding `<source>` elements are considered in order using `media`, supported MIME `type`, `srcset` and `sizes`, before the `<img>` fallback. Rendered lazy `sizes="auto"` remains open. |
| `<video>`, `<audio>` | ◐ | Native playback uses AVFoundation on macOS. HTTP sources pass through the shared document resource cache; posters use ordinary image paint. Video boxes with percentage height in auto-height containers retain their natural/poster or default height; definite and zero-height parents, author/natural ratios and box edges have focused controls (RI-073). PNG/live raster video frames and controls now retain CSS paint order, fit/position and content clips through immutable snapshots (RI-063; **D5.5.1**, **D9.1.1v4 / D9.1.3v2**). Complete-file first frames can be painted while asynchronous playback is still opening; decoder availability determines the snapshot, and poster precedence is retained (RI-134; 21 focused first-frame, sizing and discovery checks on macOS). No capture-time clock advance or progressive streaming is added. Playback updates replay ordered page content; release playback cost is unmeasured. SVG/PDF video-frame parity and other platform decoders remain outside this qualification. |
| `<iframe>` | ◐ | `srcdoc` and admitted same-origin `src` load as nested documents laid out by Radiant; nesting depth is capped. Cross-origin `src` is deferred outside layout, but export has no deferred network-navigation path yet (RI-169; **D9.1.1v4 / D9.1.3v2 / D6.4.1**). `sandbox` loads the frame with scripting disabled, and frames nested in it inherit that. Its tokens are not honoured yet, so `allow-scripts` keeps scripts off. |
| `<frameset>`, `<frame>` | ◐ | Absolute, percentage and relative row and column tracks tile the parent viewport. Nested sets divide their assigned cell and admitted same-origin frame documents share the iframe loader and its viewport clipping. Drag capture resizes adjacent tracks and respects touching `noresize` edges. Links can target named panes across nested sets (**D9.1.3v2 / D6.4.1**). [RI-200](../vibe/Radiant_Issue_Ledger.md#ri-200). |
| `<canvas>` | ◐ | 2D context: rectangles; paths with lines, Bézier curves, arcs, tangent arcs via `arcTo` and rotated ellipses; fill, stroke and clip; `save`/`restore`; `translate`/`rotate`/`scale`, `transform`, `setTransform` (six coefficients or a 2D dictionary), `resetTransform` and `getTransform` (an independent affine `DOMMatrix`); `drawImage` with image, canvas and SVG image sources (3/5/9 arguments, crops, transforms, clips and self-copy); solid colours; line width, cap and join; `globalAlpha`; `font`, `fillText`, `measureText`, `textAlign`; `getImageData` returns independent straight-alpha RGBA8/sRGB `ImageData` with transparent out-of-bounds samples. `createImageData` allocates owned transparent pixels. `putImageData` copies the clipped region synchronously. `ImageData` has clamped-array storage, constructors and branded readonly accessors. All pixel methods use the existing budget (JS13-L77 / JS13-L95 / RI-237, **D9.5.6v2 / D6.3.3**). Wide-gamut/float16 readback and full image-origin taint tracking remain outside this qualification. Canvas gradient constructors and paint objects remain unsupported (JS13-L17). Bounded 2D PNG/SVG/PDF controls cover opaque/translucent backing pixels, saved drawing state, translation, identity brightness and group opacity at 1×/2×. WebGL controls additionally cover premultiplied/straight and preserved/discarded buffers on the full native GLFW host; file export acquires the native graphics host on demand (**D10.1.7**). Dirty GPU pixels refresh before owned vector paint snapshots, while repeated reads retain the current surface. Hosts without a graphics provider return a null context. Gradients and patterns, `strokeText`, shadows and compositing modes remain incomplete. The `webgl` WebGL1 identifier remains outside this profile ([context gap](../vibe/Lambda_Issue_Ledger.md#dom-canvas-webgl1)). Native `webgl2` supports the [selected Three.js/WebGL profile](../test/webgl/README.md), including PBR, image/canvas textures, shadows, postprocessing and shared native animation; full browser conformance is not claimed. At most 4,096 px per side. |
| `<scene>` | ◐ | Native retained meshes, points, anchored sprites and clipped bevel lines, conservative frustum culling and distance LOD; cameras, lighting, clearcoat/sheen/transmission PBR, HDR environments, shadows, per-map UV0/UV1 transforms, RGBA vertex colors, imported cameras, instancing and shared bone/morph animation. Custom GLSL materials, GPU simulations and selected bloom/FXAA/custom color passes are available. See [the package profile](Lambda_Packages.md#27-scene--native-scenes) and [native demos](../test/demo/scene3d/README.md); full Three.js parity is not claimed. |
| Inline `<svg>` | ◐ | See [§15](#15-svg). |
| `<math>` (MathML) | ◐ | The math package paints the documented Presentation MathML subset through retained SVG layers: tokens, fractions, scripts/limits, roots, accents, spacing, phantoms and basic matrices. The source DOM remains intact and annotations stay inert. Native reflow and font-constant checks cover the subset; full Core/CSS, descendant font-face and accessibility conformance remain open (**D10.2.3**, [Math_Support.md](Math_Support.md)). |
| `<details>`, `<summary>` | ✅ | Disclosure marker, `open`, and exclusive groups through `name`. Parsed and created details elements expose their distinct `HTMLDetailsElement` interface through the shared native registry (D9.1.1v4 / D9.1.3v2). |
| `<dialog>` | ◐ | Closed dialogs are hidden. `show()` uses non-modal layout. `showModal()` enters the shared top layer and blocks outside focus and pointer targeting, including when modals are nested. Modal boxes and their `::backdrop` paint above ordinary stacking contexts. Opening selects an autofocus control, a sequential control or the dialog itself. Closing restores previous focus in verified cases. Scripted transitions dispatch synchronous `beforetoggle` and coalesced `toggle`. Successful `requestClose()` and `method="dialog"` submissions queue `close`. Native close watcher behavior and complete keyboard focus order remain open (JS13-L12, JS13-L13, RI-029, **D9.1.3v2 / D9.5.6v2**). |
| `popover` attribute | ◐ | Scripts, buttons and button-type inputs share visibility transitions, automatic and hint stacks, and retargeted toggle source. Attribute mode changes, removal and trusted outside clicks close eligible popovers. Open popovers join dialogs in top-layer insertion order. An eligible invoker supplies the default CSS anchor. Authored autofocus and explicit close use the shared focus transition. Keyboard focus order and close watchers remain open (JS13-L13, **D9.1.3v2 / D9.5.6v2**). |
| `<template>` | ◐ | Ordinary HTML template styles, scripts and dependencies stay inert, and selector and ID queries stop at the template boundary. A valid `shadowrootmode` declaration during navigation or opt-in HTML parsing creates a shadow root. Duplicate declarations and ineligible hosts use the ordinary template path. Foreign SVG templates retain their own namespace. Full template insertion-mode and streaming parser reentry conformance remain unqualified (LI-074, RI-110, JS13-L2, **D9.1.1v4 / D9.1.3v2**). |
| Shadow DOM, `<slot>` | ◐ | Open and closed imperative or declarative roots reflow and paint through the same composed tree. Navigation and `setHTMLUnsafe()`/`Document.parseHTMLUnsafe()` opt into declarative roots. `innerHTML` and `DOMParser` keep declarations as templates. Matching `attachShadow()` reuses and clears a declarative root. Clonable roots copy with their hosts, and `getHTML()` can serialize eligible or explicitly listed roots. Named and manual slots project boxes and text, including nested projection, live reassignment, fallback and hit testing. Focus, events and assignment APIs follow the corresponding tree boundaries. Initial scoped style and link elements participate in the root cascade. Shadow stylesheets support `:host` and `:host(...)`, including inherited host variables, nested roots and cascade priority between the enclosing and inner tree. Broader slot layout and inheritance, `:host-context()`, `::slotted`, adopted sheets, live linked sheet lifecycle and some parser integration remain open (**D9.1.1v4 / D9.1.3v2 / D5.5.1**). See [JS13-L2](../vibe/jube/JS_Issue_Ledger.md#js13-l2--shadowroot-apis-do-not-provide-full-composed-tree-rendering--partial). |
| `<hr>`, `<br>`, `<wbr>`, `<pre>` | ✅ | |
| `<ruby>`, `<rt>`, `<rp>` | ◐ | Multiple bases and readings pair into columns. Misplaced internal boxes can form an anonymous Ruby container. Horizontal layout supports empty bases, generated content, nested readings, shared breaks and same-line floats inside readings. Spaces between empty readings collapse and wrap on the base line. A surrounding inline paints its background behind the base. At `min-content`, adjacent text can share an edge segment's width contribution. Fixed widths retain ordinary wrap opportunities, including between Han characters in separate bidi scopes. A leading empty bidi scope keeps its position at zero height when the next atomic inline wraps away. In single-line left-to-right Ruby, absolutely positioned inline children with automatic insets follow the column alignment. Right-to-left columns measure text and atomic children before reordering. Some static positions still differ in right-to-left text. The `ruby-overhang` values `auto` and `none` control overlap with neighbors. In a multicolumn container, text around one block Ruby keeps its source order. A single line in an auto-sized horizontal block can move to another column independently of its opening and closing borders and padding. PNG, SVG and PDF preserve the gaps between these fragments when painting solid backgrounds and simple borders. Multiline decorated blocks, missing or spanning columns, vertical or RTL fragmentation and complex floats remain partial. See the [layout](../vibe/impl/Radiant_Impl_CSS_Ruby_WPT.md#m45), [paint](../vibe/impl/Radiant_Impl_CSS_Ruby_WPT.md#m46), [column](../vibe/impl/Radiant_Impl_CSS_Ruby_WPT.md#m48), [export](../vibe/impl/Radiant_Impl_CSS_Ruby_WPT.md#m50) and [positioning](../vibe/impl/Radiant_Impl_CSS_Ruby_WPT.md#m53) results (**D5.1.4 / D5.5.1 / D9.1.3v2 / D10.1.10**, FT-20 through FT-23). |
| `<bdo>`, `<bdi>` | ◐ | HTML direction defaults, `<bdi>` isolation and `dir="auto"` first-strong lookup are tested, including live mutations and shadow/slot ancestry (see `:dir()` in §3). Actual glyph reordering still has the bidi limits in [§11](#11-text-and-fonts). |
| `<embed>`, `<object>` | ◐ | Image/SVG sources and embedded HTML object navigation; readiness controls include the child document before parent load. |
| `<marquee>` | ❌ | Parsed, not animated. |

## 3. CSS Selectors

Selectors are parsed in `lambda/input/css/css_parser.cpp` and matched in `lambda/input/css/selector_matcher.cpp`; the same matcher serves stylesheets and the DOM query APIs (`querySelector`, `matches`, `closest`).

Internal Document and DocumentFragment storage does not act as an element
ancestor or query result. Explicit virtual `:scope` roots remain featureless,
including logical combinations; ordinary element scope and language
inheritance retain their behavior (**D9.1.1v4 / D9.5.6v2**;
[LI-115](<../vibe/Lib_Input_Issue_Ledger (fixed).md#li-115>)).

Direction-sensitive mutation invalidation follows the existing automatic
direction context. Ordinary text/control edits keep their fixed direction;
`dir=auto`, BDI and hidden first-strong text retain their updates
(**D9.1.3v2 / D9.5.6v2**;
[RI-240](<../vibe/Radiant_Issue_Ledger (fixed).md#ri-240>)).

| Selector | Status | Notes |
|---|---|---|
| Type, universal `*`, class, ID | ✅ | Type names are case-insensitive for HTML and case-sensitive in XML/XHTML documents (D10.1.4); class and ID are case-sensitive, with the quirks-mode exception. |
| Attribute `[a]`, `[a=v]`, `[a~=v]`, `[a\|=v]`, `[a^=v]`, `[a$=v]`, `[a*=v]`, the `i` and `s` flags | ✅ | `s` forces a case-sensitive value comparison even when the matcher is in a case-insensitive mode. |
| Namespaces `ns\|E`, `\|E`, `[ns\|a]`, `[\|a]`, `[*\|a]` | ✅ | `@namespace` resolves named and default type namespaces; attributes without a prefix stay in the null namespace. Qualified, null and wildcard attribute selectors match parsed attributes and live `setAttributeNS` state, including independent values for identical qualified names in different namespaces. DOM queries reject undeclared named prefixes but accept null and wildcard forms. |
| Combinators: descendant, `>`, `+`, `~` | ✅ | |
| Column combinator `\|\|` | ◐ | HTML `<col>`/`<colgroup>` membership selects `<td>`/`<th>` through the table slot model, including column and cell spans; queries and live stylesheet restyling are tested. Other host-language grids remain open ([Selectors 5 §9.1](https://drafts.csswg.org/selectors-5/#the-column-combinator), [HTML table model](https://html.spec.whatwg.org/multipage/tables.html#forming-a-table)). Temporary occupancy follows **D5.5.1**. |
| `:root`, `:first-child`, `:last-child`, `:only-child`, `:nth-child()`, `:nth-last-child()`, `:first-of-type`, `:last-of-type`, `:only-of-type` | ✅ | An+B syntax including `odd`/`even`. |
| `:nth-of-type()`, `:nth-last-of-type()` | ✅ | Count same-type element siblings. |
| `:nth-child(An+B of S)`, `:nth-last-child(An+B of S)` | ✅ | Filter element siblings through `S` before applying An+B, including negative steps. |
| `:empty` | ✅ | Comments do not make an element nonempty. |
| `:is()`, `:where()`, `:not()` with selector lists and complex selectors | ✅ | `:where()` contributes zero specificity. |
| `:has()` | ✅ | Descendant, child, adjacent-sibling and following-sibling arguments match. DOM tests cover attach/remove; child insertion and sibling class changes restyle stylesheet matches (`RenderOutputParity.HasSelectorRestylesAfterChildAndSiblingMutation`). |
| `:link` | ✅ | Any element with an `href`. |
| `:visited` | ❌ | Never matches (there is no history). |
| `:any-link`, `:local-link` | ✅ | `:any-link` uses link state. `:local-link` compares a resolved link URL with the document URL, ignoring fragments. |
| `:hover`, `:active`, `:focus`, `:focus-within`, `:focus-visible`, `:target` | ◐ | Live in `lambda view` (`:focus-visible` follows keyboard focus; `:target` follows fragment navigation). A static `layout` or `render` has no pointer or focus, so they never match there. |
| `:checked`, `:disabled`, `:enabled`, `:required`, `:optional`, `:read-only`, `:read-write`, `:open` | ✅ | From the element's attributes in static output, and from live state in `lambda view`. |
| `:placeholder-shown`, `:valid`, `:invalid` | ◐ | Initial stylesheet matching now reads native control values and shared validity, including invalid form/fieldset descendants; static render and live submit/value tests pass (`RenderOutputParity.StaticValidityAndPlaceholderSelectorsPaint`, `RenderOutputParity.ValiditySelectorsUseInitialAndLiveConstraints`). `pattern` and less common controls remain partial. |
| `:default` | ✅ | Uses default checked/selected attributes and the form's first submit button, including a disabled first button (`RenderOutputParity.DefaultSelectorUsesFormDefaults`). |
| `:indeterminate` | ✅ | Uses the checkbox IDL state, unchecked radio groups, and progress without a value; checkbox state changes restyle the document (`RenderOutputParity.IndeterminateSelectorTracksFormState`). |
| `:in-range`, `:out-of-range` | ✅ | Numeric/date/time controls with valid range limits use the shared input value codec. Live value changes invalidate value-sensitive stylesheet selectors (`RenderOutputParity.RangeSelectorsTrackLiveNumericValue`). |
| `:user-invalid`, `:user-valid` | ◐ | User validity starts false, changes on committed control edits or `requestSubmit()`, and clears on reset. The selectors follow subsequent value changes; submit/reset/query/render are covered by `RenderOutputParity.ValiditySelectorsUseInitialAndLiveConstraints`. Other interaction paths need broader checks. |
| `:lang()` | ◐ | Identifier/string lists, escaped and quoted ranges, RFC 4647 extended filtering and singleton barriers work in queries and stylesheet paint. Both operands use IANA preferred values and RFC 5646 extlang form, including grandfathered aliases, language/region/variant aliases and extension ordering; BCP 47 grammar checks reject malformed tags. Inherited HTML/SVG/XML language, shadow-host inheritance, explicit unknown language and live restyling work. HTML metadata retains its insertion-time default; final HTTP response language supplies a lower-priority fallback. Empty ranges match untagged language. Language hints use expanded attribute names; foreign `lang` values cannot override null-namespace or XML language attributes, including through Attr mutation, cloning, import and verified XML/HTML serialization. Valid element factories and parsed XML retain namespace/local-name identity through reparenting; adopted serialized nodes retain one DOM/backing identity. Complete registry/extension validity and the remaining loader/mutation-route audits remain open. |
| `:dir()` | ◐ | Resolved HTML direction uses live control values and Unicode 17 strong classes, including supplementary scripts; bdi isolation, invalid descendant `dir`, telephone defaults, foreign namespace inheritance and live restyling are tested. Unknown identifiers are valid but never match. CSS direction, selectors and `dirname` share host hints while author CSS can override computed direction. Shadow-host inheritance, named/default slot assignments, duplicate-slot fallback, live text/slot-name changes and foreign-element text scanning are tested. HTML hint classification uses the namespace and exact local name; prefixed HTML controls and slots work in the verified text/attribute routes, while foreign `dir`, `slot` and `name` attributes are ignored. Manual slot assignment, further factory validation/control routes and the broader shadow-tree CSS/invalidation audit remain open. |
| `:scope` | ✅ | Uses the query root in DOM APIs and the document root in stylesheets. |
| `:modal`, `:popover-open` | ✅ | Match dialog/popover DOM state. Opening and removal/hiding restyle sibling selectors in live output (`RenderOutputParity.DialogAndPopoverStateSelectorsRestyle`). |
| `:defined` | ✅ | Built-in elements match; autonomous custom elements match after `customElements.define()`. A definition triggers stylesheet recascade, and DOM queries see the new state (`RenderOutputParity.DefinedSelectorRestylesAfterCustomElementRegistration`). |
| `:fullscreen`, `:autofill`, `:playing`, `:paused` | ❌ | No matching state source yet. |
| `::before`, `::after`, `::first-line`, `::first-letter`, and the legacy single-colon spellings | ✅ | |
| `::marker` | ◐ | `color` paints on the marker without recoloring list text; pseudo font size, family, weight and style feed marker measurement and raster/SVG text paint. `RenderOutputParity.MarkerColorPaintsSeparatelyFromListText` and `MarkerPseudoFontSizesMeasuredAndPaintedGlyphs` check color and a live font restyle. Other allowed marker properties need broader checks. |
| `::placeholder` (and the `-webkit-`/`-moz-` spellings) | ✅ | |
| `::selection` | ◐ | `background-color` and the color part of `background` paint in contenteditable text and text controls; `color` paints selected ordinary-text, input, and textarea glyphs. The highlight cascade keeps these declarations off the host. Scoped subtree replacement preserves sibling highlights, and controls acquire owned highlight storage; 64 native replacement cycles and twenty live focus/restyle/DPR pixel checks pass (`StyleEpochTest.SubtreeReplacementPreservesUnrelatedSelectionCascades`, `test/ui/css_selection_colors.json`). The corrected `RenderOutputParity.SelectionBackgroundUsesPseudoStyle` fixture activates its original four color bounds; fresh aggregate qualification is running. Other allowed highlight properties remain unsupported. |
| `::backdrop` | ◐ | Modal dialogs and popovers generate a viewport box behind their own top-layer entry. Modal backdrops retarget hits to the originating dialog. Popover backdrops allow pointer hits to pass through by default. Authored color and suppression with `display:none` or `content:none` are supported. Discrete `overlay` transition lifetimes remain open (RI-029, **D9.1.1v4 / D9.1.3v2**). |
| `::file-selector-button` | ◐ | File inputs paint a separate raster button with pseudo font, text color, background color, border shorthand and padding shorthand; its label retains the host color after live restyling (`DomIntegrationTest.FileSelectorButtonKeepsStyleOffHost`, `RenderOutputParity.FileSelectorButtonPaintsSeparateFromHostAfterRestyle`). Other button properties, SVG/PDF output, and styled intrinsic height remain unsupported. |
| `::slotted()` | ◐ | Shadow-DOM slots; not verified on real pages. |
| `::part()`, `::cue`, `::highlight()`, `::-webkit-*` | ❌ | Never match. |

Specificity and selector-list handling now count supported pseudo-classes, pseudo-elements, and `:nth-child(... of S)` arguments. A stylesheet rule uses the greatest specificity among its matching list branches. Invalid ordinary selector lists are rejected; only `:is()` and `:where()` use forgiving-list recovery, including undeclared namespace prefixes. CSS pseudo-class, at-rule and property names are normalized without changing case-sensitive IDs, classes or custom-property names. Logical and physical side declarations now honor layer order, including its reversal for `!important` (`RenderOutputParity.LogicalAndPhysicalBordersRespectLayerOrder`). The column combinator handles HTML table slots; other host-language grids remain open.

## 4. At-Rules

| At-rule | Status | Notes |
|---|---|---|
| `@media` | ◐ | Supported: `all`, `screen`, and `print` when exporting HTML to PDF; `width` and `height` with `min-`/`max-`, exact, and one/two-sided range comparisons (px, em, rem, with em fixed at the 16 px initial font size); `aspect-ratio` with ratio values; `resolution` with dppx/x, dpi and dpcm, following the window's device scale, which layout synchronizes into the document cascade (`test/ui/media_resolution_device_scale.json`; the legacy `-webkit-min-device-pixel-ratio` is not recognized); `orientation`; `prefers-color-scheme` (defaults to `light`); `prefers-reduced-motion` (defaults to `no-preference`); `and`, `or`, `not`, `only` and comma lists. Boolean `width`, `height`, `aspect-ratio`, `resolution`, `color`, `monochrome` and `orientation` are evaluated; unknown features and media types do not match. `hover`, `pointer`, `any-hover` and `any-pointer` support keyword/boolean queries and native environment updates. Primary and aggregate devices remain distinct; desktop GLFW publishes mouse capabilities, while headless fixtures set explicit values. Unknown capabilities stay unknown and are never inferred from viewport width. `css_input_capabilities` checks live control geometry/paint, event payloads and one listener notification per effective change under AST/MIR; broader platform/hotplug contexts remain unqualified. `speech` never matches. `CssEngineTest.MediaQueryRangeBooleanAndOrUseFeatureValues`, `MediaRatioAndResolutionUseTypedRangeValues`, `MediaQueryPrintContextInvalidatesCachedResults`, `RenderOutputParity.MediaRangeAndOrSelectVisibleRules`, and `PdfPrintMediaSelectsRulesAndLinkedStylesheet` check evaluation and paint. The temporary condition parser follows **D5.5.1**. |
| `@import` | ◐ | Local files and http(s), nested up to 5 levels. Imported rules apply at the import rule's source position. `layer()`/anonymous `layer`, `supports()` and media conditions use the corresponding layer/supports/media evaluators; imports after ordinary rules are ignored. Media feature coverage remains partial. |
| `@font-face` | ◐ | `font-family`; `src` with `url()` plus `format()` (woff2, woff, truetype, opentype) and the first `local()`; `font-style` normal, italic or oblique (no angle); `font-weight` automatic/default or a single fixed value (no ranges); `unicode-range`. Automatic weights match as normal and retain the requested variable instance; fixed descriptors stay clamped (LI-068, `render_font_face_auto_weight.test.cjs`). `font-display` is parsed and ignored. Top-level rules only. Remote (http/https) font URLs are skipped by the synchronous loader (see [§11](#11-text-and-fonts)). |
| `@keyframes` | ◐ | Top-level rules with validated supported endpoints; important declarations are ignored. Per-stop timing and property-specific intervals are sampled; selector lists and broader value grammar remain partial; see §13. `@-webkit-keyframes` is dropped. |
| `@supports` | ◐ | `not`, `and`, `or`, parentheses, `selector()` and property-value checks work for validated properties. `(display: bogus)` is false. Value validation is still incomplete across the full property registry. |
| `@layer` | ◐ | Named, nested, anonymous and order-statement layers rank declarations across stylesheets and layered imports; `!important` reverses that order, and `revert-layer` rolls back longhands and `all` across layers. |
| `@container` | ◐ | Browsing size queries apply named/unnamed/nested conditions, comma lists, physical/logical axes, ratio/orientation and boolean/range/math values. Owner fonts/custom properties and live resize/viewport changes have native and UI controls (`css_container_*`). Independent print/secondary views retain their own measurements and stabilize before commit, with fragmented content-size and export controls. Unknown features cannot select a container. Broader containment/consumer coverage, full shadow/pseudo contexts, style/scroll-state queries and broader grammar remain open. |
| CSS nesting (`&`, nested rules) | ◐ | Nested style rules apply at multiple depths, including implicit descendants, `&` in compounds or elsewhere in the selector, parent selector lists with `:is()` specificity, and declarations interleaved with child rules. Type-prefixed pseudo selectors preserve following rules in style/media/supports blocks (`test/online/render_nested_pseudo.test.cjs`, LI-028). Nested `@media`/`@supports` conditions apply relative selectors and direct declarations. Standalone `&` uses `:scope` in stylesheets and DOM selector parsing. CSSOM serializes nested rules and declaration runs in source order, reflects declaration edits, and rebinds descendants when an outer `selectorText` changes (`RenderOutputParity.NestedCssomSerializesAndRebindsAfterSelectorMutation`). Focused parser, query, paint, live restyling and CSS Syntax WPT ambiguity/error-recovery cases pass. Nested size `@container` rules apply in browsing and independent-view consumers; broader condition contexts remain open. Nested style/group lists now remain live through insertion and deletion; relative rules, declaration runs, ownership, namespace restrictions and named mutation errors pass 38 live assertions (`test/ui/css_nested_rule_mutation.json`). `test/ui/cssom_identity.json` verifies stable sheet/rule/declaration/list wrappers, distinct declarations, sheet/rule expandos, rule prototypes, empty descriptor styles and detached access (36 checks). Native tests cover forced collection, parent retention, imported-sheet detachment, worker handoff and direct document destruction. Declaration method/priority writes and stylesheet ownership/disabled state add 53 live assertions. Complete interface member semantics and realm crossing remain open. The parsed rule source follows **D5.5.1** ownership. |
| `@page` | ◐ | Explicit paged composition applies named pages, `:first`/`:left`/`:right`/`:blank`, paper size/orientation, percentage margins, page backgrounds and selected margin-box styles/content. Page counters, named strings and running content have focused coverage. Flat PDF export applies active paper size/margins to one page; full publishing/page-context coverage remains incomplete. See [§8.1](#81-paged-media-and-formatting-inputs). |
| `@namespace` | ✅ | Named declarations bind type, universal and attribute selectors; the default declaration binds only type and universal selectors. Quoted and `url(...)` forms work; declarations after ordinary rules are ignored. DOM queries have no stylesheet namespace context. |
| `@scope` | ◐ | Start/end boundaries, implicit owner scopes, nested roots, relative selectors, direct declarations, specificity/proximity order and live class changes apply. CSSOM exposes boundaries and live scoped insertion/deletion. Parser/cascade checks, 27 browser-confirmed live assertions and raster/SVG/PDF export checks pass (`test/ui/css_scope_rules.json`, `RenderOutputParity.ScopeRootsLimitsAndProximityReachRasterSvgAndPdf`). Broader shadow/import contexts and wrapper interfaces need audit. State follows **D5.5.1**. |
| `@property` | ◐ | Valid registrations control defaults, inheritance and computed-value validation. Tested numeric math and absolute/viewport/`em`/`rem`, angle/time/resolution units compute on the declaration owner, including transform lengths and integer lists; mixed percentages remain available to the final consumer. Font-size and direct variable cycles invalidate their dependencies. CSSOM descriptors, computed values and live insertion/deletion pass 35 browser-confirmed assertions; registered math passes 18 more. PNG/SVG/PDF output matches explicit-value references. Other relative units, full image/color/URL computation, nonlinear percentage/nonfinite math edges, broader contexts, interfaces and registered-property interpolation remain open (`test/ui/css_registered_properties.json`, `css_registered_math.json`). Ownership follows **D5.5.1**. |
| `@counter-style`, `@starting-style`, `@font-feature-values`, `@view-transition` | ❌ | Skipped with their block; rules inside `@starting-style` are lost. |
| `@charset` | ✅ | Used to decode external stylesheets. |

The viewport that `@media` sees depends on the command; `-vw` and `-vh` override all of them:

| Command | Viewport for `@media` |
|---|---|
| `lambda layout` | 1200 × 800 |
| `lambda render` to SVG, PNG or JPEG | 1200 × 800; the output canvas is then sized to the content |
| `lambda render` to PDF | 800 × 1200 |
| `lambda view` | the window, 1200 × 800 at start |

In `lambda view`, media queries (including `<link media>` and `<style media>`) are evaluated once when the page loads; resizing the window reflows the page but does not re-run the cascade. This was read in the code, not observed live.

## 5. Cascade, Inheritance and Custom Properties

Stylesheets are collected in document order, each rule is matched against every element, and the winning declaration per property is chosen by importance, specificity and source order. The user-agent stylesheet is not a `.css` file: it is built into the engine (`radiant/resolve_htm_style.cpp`) and applied before author CSS.

| Feature | Status | Notes |
|---|---|---|
| `<style>`, `<link rel="stylesheet">`, the `media` attribute | ✅ | Local files and http(s); alternate stylesheets are ignored; `lambda layout -c file.css` adds an extra sheet. |
| Inline `style` attribute | ✅ | Beats stylesheet rules of normal importance. |
| `!important` | ◐ | Beats normal declarations; an inline author `!important` wins over an author stylesheet `!important`, including layered declarations. User stylesheets remain unavailable. |
| Origins | ◐ | Built-in UA styles and author styles only; there are no user stylesheets. |
| Specificity and source order | ◐ | Display initial/unset uses the CSS initial role (RI-166); clip-path none/initial/unset and inherited none bypass shape clipping (RI-168). Supported selectors and matching list branches are ranked correctly; layer order precedes specificity. Some selector and CSS-wide value cases remain partial ([§3](#3-css-selectors)). |
| Inheritance, `inherit` | ◐ | Child-first live computed reads refresh ancestor selector and variable sources before serialization. `test/ui/cssom_inherited_live_cascade.json` covers 32 language/class/attribute, inline/rule, stylesheet-disable, reparenting, relative-font and SVG checks; a pixel regression verifies the live value reaches paint. `cssom_deep_inheritance.json` adds 36 checks through 384 ancestors, including live mutation, relative fonts, explicit keywords, line-height bases and reparenting. Declaration and font inheritance use complete iterative ancestry rather than artificial recursion cutoffs. Explicit background inheritance and initial color serialization use the shared computed path. Typed line-height and font-shorthand reads also preserve declaration ownership and originating pseudo fonts (`cssom_line_height_values.json`, 63 checks). Computed accessors preserve full-length declarations, font lists and pseudo content; bounded native reads reject insufficient buffers instead of truncating. Complete property computation, pseudo variable scopes and slot inheritance remain open. |
| `initial`, `unset` | ◐ | `width` and `height` now resolve to `auto`. Other properties still need a complete computed-value audit. |
| `revert` | ◐ | Falls back to the built-in UA default. |
| `revert-layer` | ◐ | Resolves an ordinary property's or `all` shorthand's earlier layer or origin. Computed-value coverage across all property consumers still needs an audit. |
| `all` | ◐ | `initial`, `unset`, `inherit`, `revert` and `revert-layer` participate in the property cascade beyond fonts. Visual fixtures check inherited display, dimensions, padding, border, background, color and opacity, plus `revert` clearing author background and color; other property consumers need an audit. `direction`, `unicode-bidi` and custom properties remain excluded. |
| Custom properties and `var()` | ◐ | Focused layout checks cover declaration-site inheritance, a cycle with fallback, `var()` in `calc()`, and invalid substitutions falling back from `width` to `auto`. Space-separated tokens expand inside `margin` and `padding` shorthands, with invalid substitution resetting the shorthand at computed-value time. Commas regroup substituted function arguments and surrounding tokens; SVG color/spacing and exact raster gradient comparisons verify comma fallback lists, empty fallbacks and empty custom properties. Paint fixtures verify keyword defaulting, active-cycle invalidation with consumer fallbacks, declaration-owner lookup in SVG, and case-sensitive custom names. Custom-property origin/layer rollback shares the regular cascade rules. Computed `var()` names follow the current CSS Variables draft: nested name substitutions, escaped names, registered defaults and declaration-owner inheritance reach CSSOM, committed geometry and HTML/SVG raster consumers in focused tests; Chromium 152 still rejects many of these newer forms. Focused authored/computed CSSOM checks preserve token spelling, quotes, UUIDs and comments through substitution, including typed registered colors; only new token boundaries gain separators. Document-configurable byte/component bounds reject oversized computed values before output growth, with consumer fallbacks and registered defaults verified through CSSOM, HTML layout/paint and inherited SVG fill. Scoped dependency memoization bounds repeated empty substitutions. A document-configurable 128-dependency default bounds deep chains, including cached shared paths; consumer fallbacks, registered defaults and live recovery have native/CSSOM/layout controls. DOM ancestry is iterative and does not consume dependency depth. Complete computed serialization, rollback obtained through substitution and broader property/shorthand validation remain open. |
| `@property` registration / `CSS.registerProperty()` | ◐ | Typed defaults/inheritance and tested computed values apply, including RGB/HSL/HWB math, registered color lists and inherited `currentColor` (21 live color assertions). The script API overrides stylesheet registrations and passes 66 browser-confirmed conversion, validation, name, ownership and live-style checks. Cross-realm contexts, complete computation, complete CSSOM member semantics and interpolation remain open; see [§4](#4-at-rules). |
| Cascade layers | ◐ | Named, nested, anonymous, cross-sheet and `!important` ordering are active; see [§4](#4-at-rules) for remaining gaps. |
| HTML presentational attributes | ✅ | `body` `bgcolor`/`marginwidth`/`marginheight`/`leftmargin`/`topmargin`; `table` `bgcolor`/`border`/`align`/`cellpadding`/`cellspacing`/`rules`/`width`/`height`; `tr`/`td`/`th` `bgcolor`/`align`/`valign`/`nowrap`/`width`/`height`; `font` `color`/`size`/`face`; `width`/`height` on `img`, `iframe`, `video`, `canvas`, `embed` and `object`; `align` on `hr`/`div`/`p`; `dir`; `hidden`; `ol` `start`/`reversed` and `li` `value`; `size` on `input`/`select`; `cols`/`rows` on `textarea`. |
| `hidden` and `hidden="until-found"` | ◐ | `HTMLElement.hidden` reflects boolean, numeric and string setter values. The ordinary state suppresses default display. The until-found state retains its box and participates in the `content-visibility` cascade. Hash writes and anchor activation reveal until-found ancestors and closed details before scrolling. Text fragment and find-in-page reveal remain open (**D9.1.1v4 / D9.1.3v2**). See [JS13-L11](../vibe/jube/JS_Issue_Ledger.md#js13-l11--until-found-reflection-rendering-and-fragment-reveal--partial). |

In `lambda view`, a change of interaction state (hover, focus, checked, …) re-runs the cascade when a stylesheet uses the affected pseudo-class, then reflows the page. Static `layout` and `render` run the cascade once, before layout.

## 6. Values, Units and Functions

Unsupported functions and units remain a source of differences from a browser. The length parser rejects unknown unit tokens, but registered units and math functions still need a property-by-property computed-value audit; some unsupported consumers produce an unresolved value or zero.

### 6.1 Units

| Unit | Status | Notes |
|---|---|---|
| `px`, `cm`, `mm`, `Q`, `in`, `pt`, `pc` | ✅ | |
| `em`, `rem`, `ex`, `ch` | ◐ | CSSOM font-size/line-height and horizontal layout use current font metrics. Root rem font-size uses initial metrics, then publishes its computed, unzoomed basis for descendant fonts and lengths; clamp, math, variables, shorthand, viewport/zoom and live recascade have native, Chromium and PNG checks (RI-049; D9.1.1v4 / D9.1.3v2; `root_rem_basis`, `render_rem.test.cjs`). `cssom_font_metric_units.json` verifies live family/weight/slant and declaration-owner bases. Native metric tests retain horizontal/vertical advances through caches at 1×/2×. Complete property, SVG instance and inherited native orientation consumers remain open. |
| `%` | ✅ | Resolved against the right reference per property, including deferred resolution for absolutely positioned boxes. |
| `vw`, `vh`, `vmin`, `vmax` | ✅ | Against the layout viewport ([§4](#4-at-rules)). |
| `lh` | ◐ | Font-size/line-height use parent leading and initial root bases; other layout lengths use computed element leading. CSSOM checks live leading, numbers, lengths, zero fonts and originating pseudos; PNG/SVG/PDF compare multiline output with explicit lengths. Other font-affecting and alternate-view consumers remain open. |
| `rlh`, `cap`, `ic` | ◐ | Used widths resolve against root line-height, font cap height, and the CJK water ideograph's advance, respectively (`RenderOutputParity.FontAndViewportRelativeUnitsResolveUsedWidths`). The 58-check metric fixture covers font-size/line-height, parent/root self-reference and live fonts; two paint regressions and 1×/2× exports verify leading and metric lengths. Other font-affecting, orientation and SVG instance consumers remain open. |
| `vi`, `vb`, `sv*`, `lv*`, `dv*` | ◐ | Widths resolve against the viewport's physical or writing-mode logical axes; viewport-relative font sizes also resolve. The headless engine has no retractable viewport UI, so small, large, and dynamic variants share its current viewport. Other property consumers and live UI changes need checks. |
| `cqw`, `cqh`, `cqi`, `cqb`, `cqmin`, `cqmax` | ◐ | Lengths use the selected view's nearest eligible content-box axis, with separate containers permitted for inline/block axes and small-viewport fallback when none exists. Browsing writing-mode and live nested/resize/viewport fixtures pass; independent-view geometry, fragmented extents and flat/paged exports have focused controls. Full consumer coverage remains open. |
| `deg`, `rad`, `grad`, `turn` | ✅ | A shared angle converter feeds transforms, linear and conic gradients, `hue-rotate()` and `hsl()` hue (`RenderOutputParity.AngleUnitsAgreeAcrossColorGradientAndFilter`). |
| `s`, `ms` | ✅ | |
| `fr` | ✅ | Grid tracks. |
| `dpi`, `dpcm`, `dppx`, `x` | ◐ | Typed resolution values in media queries and registered custom properties; limited `image-set()` support as described below. |

### 6.2 Functions

| Function | Status | Notes |
|---|---|---|
| `calc()` | ✅ | Mixed units, precedence, nesting, `var()` inside. A percentage inside `calc()` on an absolutely positioned box is resolved against the parent element instead of the containing block. |
| `min()`, `max()`, `clamp()` | ✅ | |
| `round()`, `mod()`, `rem()`, `abs()`, `sign()`, `sin()`/`cos()`/`tan()`/`asin()`/`acos()`/`atan()`/`atan2()`, `pow()`, `sqrt()`, `hypot()`, `log()`, `exp()`, `pi`, `e`, `infinity` | ◐ | Typed length expressions reject unknown identifiers/functions and incompatible dimensions before cascade. Numeric math now reaches used widths, including `calc(100px * sin(30deg))` at 50px, rounding strategies, modulus, and nested expressions (`RenderOutputParity.MathFunctionsAndInvalidCalcResolveUsedWidths`). Transform scale/angle `calc()` arguments now reach sampled matrices and paint (`AnimationTransformMathSpatialAndMatrixValuesReachPaintAndClientRects`). Broader angle/numeric domains, other non-length consumers, full infinity handling, and computed-style serialization remain open. |
| `var()` | ◐ | As a whole value, inside `calc()`/`min()`/`max()`, in colours and in `border`; a space-separated variable also expands into surrounding `margin`/`padding` shorthand and modern `rgb()` tokens. `display: var(--mode)` controls box generation, and separately substituted outside/inside keywords form a flex display value. A variable track list works as the whole `grid-template-columns` value and inside fixed or `auto-fill` `repeat()`; other grid forms and the wider function inventory need verification. See also [§5](#5-cascade-inheritance-and-custom-properties). |
| `anchor()`, `anchor-size()` | ◐ | Resolve against eligible anchor boxes, including inside CSS length math and with authored fallback values. See [positioning](#8-layout-modes). |
| `env()` | ❌ | Evaluates to 0; the fallback is ignored. |
| `attr()` | ◐ | In `content` only; typed `attr()` elsewhere gives 0. |
| `counter()`, `counters()` | ✅ | With a list-style argument. |
| `url()` | ◐ | `background-image`, `list-style-image`, `content`, `@font-face`, `@import`, raster `border-image`, and native image `cursor` sources. SVG paint/resource consumers also resolve URLs, including filters and clips (§15). URL masks/filters/clips and vector `border-image` sources remain unsupported. |
| `image-set()` | ◐ | Density/type selection in a single `background`/`background-image` layer, generated image replacement, URL/gradient list markers and raster border-image sources, including `-webkit-image-set()`, string URLs (remote string-source discovery has native/HTTP controls, RI-183), default resolution, dpi/dpcm/dppx/x and typed resolution math. Unsupported types are filtered before equal-density source order; raster natural size respects selected density. Live source changes, inherited gradient ownership and PNG/SVG/PDF 1×/2× controls pass, including translated URL markers and border tiles/clips with matching export bounds. Linear/radial/conic markers, repeating and zero-length periods, transparent colors and identity-filter captures have independent PNG/SVG/PDF 1×/2× controls with retained payload ownership. File raster resources decode before recording and embed in relocatable SVG. Outside-marker placement and default gradient-marker size/baseline differ from Chromium; broader gradient grammar/interpolation, border sources, multilayer ordering, generated replacement gradients and independent/paged consumers remain open. |
| `cross-fade()`, `element()` | ❌ | |

### 6.3 Colours

| Syntax | Status | Notes |
|---|---|---|
| Hex: `#rgb`, `#rgba`, `#rrggbb`, `#rrggbbaa` | ✅ | |
| Named colours, `transparent`, `currentColor` | ✅ | All 148 CSS named colours. |
| System colours | ◐ | `Canvas`, `CanvasText`, `Field`, `FieldText`, `ButtonFace`, `ButtonText`, `ButtonBorder` and `GrayText` resolve for light and dark schemes in ordinary text, background and border paint. Computed style reads share the palette for tested declarations (**D5.5.3 / D9.1.3v2**). Other system keywords and contextual colour functions remain open. [RI-328](../vibe/Radiant_Issue_Ledger.md#ri-328). |
| `rgb()`, `rgba()` | ✅ | Comma and space/slash syntax; number and percentage alpha both paint (`RenderOutputParity.RgbPercentageAlphaPaintsLikeNumericAlpha`). |
| `hsl()`, `hsla()` | ✅ | Hue numbers and all four CSS angle units. |
| `hwb()` | ◐ | Hue numbers, CSS angle units and channel math share computation with RGB/HSL. Whiteness/blackness normalization and missing alpha paint correctly. Registered CSSOM preserves missing components; native round-trip checks follow CSS Color 4's September 2026 serialization rules, which differ from Chromium 154. Interpolation and complete ordinary-property contexts remain open. |
| `color(srgb …)` | ◐ | Registered computation, model-preserving CSSOM and PNG/PDF/SVG paint are verified. Computed components retain extended range and missing channels; paint rounds/clamps to sRGB bytes. Other predefined spaces and animation contexts remain open. |
| `oklab()`, `oklch()` | ◐ | Absolute number/percentage channels, CSS hue angles and alpha use shared computation, preserve computed components and reach text, backgrounds and borders. In-gamut sRGB reference patches and causal theme updates pass focused checks; required aggregates retain separately recorded [qualification debt](../vibe/impl/Radiant_CSS_Qualification.md). Missing components now retain `none` through parsing, computed serialization and used sRGB conversion. Relative Oklab/Oklch channels share the bounded relative-color path below (LI-089). Missing-component interpolation, gamut mapping and new interpolation spaces remain open. |
| `color-mix(in srgb, …)`, `color-mix(in oklab, …)`, `color-mix(in lab, …)` | ◐ | Two colors, complementary/normalized weights, premultiplied alpha, `currentColor` and variables. Zero-total weights produce transparent output per [CSS Color 5](https://www.w3.org/TR/css-color-5/#color-mix); captured Chromium 152 rejects that newer form. Broader spaces and grammar remain open. |
| `lab()` | ◐ | Absolute numbers/percentages, alpha, computed component transport and serialization, D50/sRGB conversion, and rectangular Lab mixing use the shared color path (LI-078; **D9.1.1v4 / D5.5.1**). Five Chromium paint controls, native conversion round trips, and focused color/condition/stylesheet checks pass. LCH/polar mixing, relative channels, missing-component interpolation, gamut mapping and Lab gradient interpolation remain open. |
| Relative `rgb(from …)`, `hsl(from …)`, `oklab(from …)`, `oklch(from …)` | ◐ | Origin conversion, channel references and math, alpha inheritance, `currentColor` and computed-style reflection share typed computation (LI-084; **D9.1.1v4 / D5.5.1**). Extended relative RGB and perceptual source-model components are retained until paint. Oklab/Oklch reuse channel math and conversions, including variables, deferred currentColor and analogous missing references (LI-089; **D9.1.3v2 / D5.5.1**). Sixteen focused parser/condition/color tests and three new native paint controls pass. Chromium148 differs on extended-range and missing-reference serialization; current CSS Color5 behavior is retained. Other relative color spaces remain open. |
| `light-dark()`, `color-scheme` | ◐ | Authored color branches select the used offer from the cascade, including inherited variables and pseudo contexts; CSSOM shares the resolver (RI-146). Automatic UA palettes, default backdrops, form themes and scrollbars remain unsupported (RI-147). Twenty Chromium pixel/mirror controls and seven parser controls qualify this bounded increment. |
| `lch()`, other `color()` spaces, relative HWB/Lab/LCH | ❌ | Unsupported. |
| System colours (`Canvas`, `ButtonText`, …) | ❌ | Recognized but have no value; render black. |

Colours are sRGB throughout; there is no wide-gamut output.

### 6.4 Gradients

A sole color with two positions expands into two stops for linear, radial,
conic and repeating gradients. Twelve shared PNG/Chromium controls cover
forms with and without geometry preludes (`render_gradient_double_stop.test.cjs`,
LI-096 / RI-186; **D9.1.1v4 / D9.1.3v2**). A sole color without two positions
remains unsupported.

| Function | Status | Notes |
|---|---|---|
| `linear-gradient()` | ◐ | All CSS angle units, `to` sides and corners (corner angles use the painted box's aspect ratio), several stops, two-position stops. Colour hints and `in <colorspace>` are ignored. `RenderOutputParity.GradientCornerDirectionUsesPaintedBoxAspectRatio` checks a non-square box. Non-repeating outside-range linear colors match in raster/SVG at 1×/2× and PDF at 1×; the eleven linear/radial 2× PDF perimeter comparisons now pass after preserving the gradient fill contour. |
| `repeating-linear-gradient()` | ◐ | Correct in raster output; wrong offsets in SVG output. |
| `radial-gradient()` | ◐ | `circle`/`ellipse` and `at <position>` with side/center keywords, percentages and lengths; a positioned first color stop is preserved. Size keywords (`closest-side`, `farthest-corner`, …) are not parsed. `RenderOutputParity.GradientCentersResolveKeywordsPercentagesAndLengths` and `ConicAngleStopsSetRepeatPeriod` check paint. Existing negative/overshoot radial ranges preserve visible colors; the registered PDF perimeter comparisons now pass alongside the linear ranges. |
| `repeating-radial-gradient()` | ◐ | Circle gradients repeat by the first-to-last stop span in raster output (`RenderOutputParity.RepeatingRadialGradientUsesColorStopPeriod`). Ellipse geometry and vector output remain incomplete. |
| `conic-gradient()` | ◐ | `from <angle>` and `at <position>` with side/center keywords, percentages and lengths. Stops accept angles, percentages and two-position forms, with ordered stop fixup. `RenderOutputParity.GradientCentersResolveKeywordsPercentagesAndLengths` and `ConicAngleStopsSetRepeatPeriod` check raster paint; vector output is still absent ([§17](#17-output-targets)). |
| `repeating-conic-gradient()` | ◐ | Repeats by the span from its first to last color stop in raster output, through both `background` and `background-image` (`RenderOutputParity.ConicAngleStopsSetRepeatPeriod`). Vector output remains absent. |

### 6.5 Transform, filter, easing and shape functions

| Family | Status | Notes |
|---|---|---|
| Transform functions | ◐ | `translate()`/`X`/`Y`/`Z`/`3d`, `rotate()`/`X`/`Y`/`Z`/`3d`, `skew()`/`X`/`Y`, `matrix()`, `matrix3d()`, `perspective()`, all angle units. Percentage `scale()` and axis/3D variants resolve to numeric factors (`RenderOutputParity.PercentageScaleMatchesNumericTransform`). Individual `translate`, `rotate` and `scale` properties compose before the transform list in HTML raster/SVG paint and live geometry; literal 2D/3D components, variables, percentages and resets are checked by `RenderOutputParity.IndividualTransformsComposeBeforeTransformAndSurviveRestyle`, `IndividualThreeDimensionalTransformsReuseFunctionMatrices`, `IndividualTransformsKeepIndependentResetAndInheritance`, and `test/ui/individual_transforms.json`. SVG shape/group/local-use descendants now share 2D individual composition with paint, bounds and hits (`svg_individual_transforms`). Affine length/percentage calculations in individual `translate` reuse typed argument validation and preserve reference-box percentages (`test/online/render_individual_translate_math.test.cjs`, RI-094 / LI-066). Individual-property animation, 3D SVG and broader math remain open. |
| Filter functions | ◐ | `blur()`, `brightness()`, `contrast()`, `grayscale()`, `invert()`, `opacity()`, `saturate()` and `sepia()` work. `hue-rotate()` accepts all CSS angle units; `drop-shadow()` paints named, functional and `currentColor` values (`RenderOutputParity.DropShadowUsesNamedAndCurrentColor`). `url()` filters are not supported. |
| Easing | ◐ | `linear`, `ease`, `ease-in`, `ease-out`, `ease-in-out`, `cubic-bezier()`, `step-start`, `step-end`. `steps()` samples start/end/both/none jumps with the specified input intervals and endpoint jumps (`TimingFunctionTest.StepsEndpointModesKeepInputIntervals`); phase-boundary before flags are also checked in `test/ui/css_animation_shorthand.json`. `linear()` now parses numeric stops, distributed/paired percentage inputs and repeated-position jumps, with shared animation/transition sampling and canonical computed lists. Calculated stop components and broader motion models remain unqualified. |
| Grid functions | ◐ | `repeat()` with `auto-fill`/`auto-fit`, `minmax()`, `fit-content()`, named lines, `grid-template-areas`. Fixed `repeat()` expands a space-separated track list supplied literally or through `var()` (`RenderOutputParity.GridRepeatExpandsLiteralAndVariableTrackLists`). Calculated repeat counts share typed integer validation, owner-font computation, rounding and range clamping. Literal decimal/exponent counts reject before cascade; invalid substituted dimensions default at computation. Specified grouping, nonfinite controls, inherited values, causal font/variable changes and repeated caller-pool reads have native/CSSOM/layout tests (`css_grid_repeat_math`, `css_grid_repeat_structure`, `css_grid_repeat_mutation`), with independent PNG/SVG/PDF pixels at 1×/2× (`GridCalculatedRepeatCountsReachEveryOutput`). Three Chromium 152 trailing auto-repeat name comparisons remain explicit reference differences; the normative fixture retains the final name set. Supported length units and typed mixed length/percentage math reach sizing, including automatic repetition and `minmax()`/`fit-content()` limits; percentages use the full inner box independently of gaps. Live geometry and PNG/SVG/PDF reference pairs cover these forms (`css_grid_track_math`, `GridTrackMathMatchesLiteralSizesAcrossOutputs`). Post-placement auto-fit collapse, overlapping gutters, negative implicit offsets and frame-settled resize/font/variable changes have native/Chromium geometry and raster controls plus independent absolute-box PNG/SVG/PDF comparisons at 1×/2× (`css_grid_auto_fit`, `GridAutoFitCollapsesTracksAndGuttersAcrossOutputs`). Locked-axis placement and cursor traversal now transpose with row/column flow. Sparse locked items retain order without backfilling, and definite-primary items share the automatic cursor. Native/Chromium fixtures cover live packing/flow changes and restoration (`css_grid_flow`); three-item absolute-reference PNG/SVG/PDF checks cover the reproduced sparse ordering cases (`GridLockedAxesAndSparseCursorReachEveryOutput`). Multiple decoded aliases, repeat-boundary unions, positive/negative occurrences, anchored named spans, implicit-name fallback and live retargeting have native/Chromium geometry checks and absolute-box PNG/SVG/PDF comparisons at 1×/2× (`css_grid_named_lines`, `GridNamedLinesRetainAliasesAndOccurrencesAcrossOutputs`). Area strings now share decoded-row/rectangle validation, canonical specified/computed serialization and parse-rejection versus substituted-default handling (`css_grid_area_grammar`: 66 native/Chromium assertions, plus PNG/SVG/PDF absolute-reference pairs at 1×/2×). Grid-definition shorthand grammar, overlapping longhand priority, specified/computed reads and live mutation have 145 native/Chromium checks and seven PNG/SVG/PDF reference cases (`css_grid_definition`, `css_grid_definition_geometry`, `GridDefinitionShorthandsReachEveryOutput`). Pseudo CSSOM, broader math/line-name contexts and broader extent/export contexts remain open. Nested row subgrids share parent tracks, including projected intrinsic sizes, named lines and local gaps ([RI-264](../vibe/Radiant_Issue_Ledger.md#ri-264)). Column subgrids and masonry remain unsupported. |
| Basic shapes for `clip-path` | ◐ | `inset()`, `circle()`, `ellipse()`, `polygon()` and the supported `path()` commands clip in raster, SVG and PDF output. Basic-shape lengths now share the CSS variable/math/unit resolver; inset percentages use each physical axis and circle percentages use the normalized diagonal (RI-047; D9.1.1v4 / D9.1.3v2). Reduced PNG/SVG and live variable/resize controls cover the repair. Numeric/keyword centers and closest/farthest-side radii are supported. Inset rounding remains a single uniform circular radius; full corner/slash rounding, polygon fill rules, `rect()`, `xywh()`, full `shape()`, `url(#svg-clip)` and geometry boxes remain incomplete. |

Grid item automatic minima are zero for multi-track flexible spans, including
zero-fr tracks; explicit item and intrinsic track minima remain effective.
Grid alignment preserves a nested flex formatter's completed height instead
of re-estimating it. Nine new native cases and matching Chromium controls
qualify these paths (**D9.1.1v4 / D9.1.3v2**;
[RI-176/177](<../vibe/Radiant_Issue_Ledger (fixed).md#ri-176>)).

## 7. CSS Property Coverage

A source recount on **2026-10-11** finds **410 unique definitions** in [css_properties.cpp](../lambda/input/css/css_properties.cpp). Registration does not imply layout or paint support. The older 2026-09-28 inventory had 342 properties, classified as 244 with an effect, 43 partial and 55 parsed only; that historical split does not classify the current 410. The table below describes known consumers without claiming a new complete effect census. Unknown names are dropped; recognized vendor-prefixed aliases map to the standard property. Shorthands marked `*` are resolved directly rather than expanded into longhands at parse time. Paged views also consume dedicated page/generated-content traits; their bounded profile is described in §8.1.

| Area | Applied | Partial (what is missing) | Parsed only (no effect) |
|---|---|---|---|
| Box model | `display`, `box-sizing`, `margin`\*, `padding`\* and their physical and logical (`-block`, `-inline`, `-start`, `-end`) longhands | | `margin-trim` |
| Sizing | `width`, `height`, `min-`/`max-` of both, `block-size`, `inline-size` and their `min-`/`max-` forms | | |
| Anchor positioning | | `anchor-name`, `anchor-scope`, `position-anchor`, `position-area`, `anchor-center` | |
| Positioning | `position`, `top`, `right`, `bottom`, `left`, `inset`\*, `inset-block`\*, `inset-inline`\* and their longhands, `z-index` | | |
| Floats | | `float`, `clear` (physical values and horizontal logical side floats in browsing; top/bottom page floats, `float-reference: page` and numeric `float-defer` in explicit pagination). Vertical logical side floats and broader float policies remain open | `float-offset`, `wrap-flow`, `wrap-through` |
| CSS Shapes | | `shape-outside`, `shape-margin`, `shape-image-threshold` (horizontal float contours, basic shapes and rounded reference boxes, variables and length/percentage margins, local/data raster alpha thresholds and retained edits; vertical/fragmented contours, remote CORS admission, gradient images, animation and broader shape grammar remain open; see the [Radiant qualification](../vibe/impl/Radiant_Impl_CSS_Shapes.md)) | |
| Overflow and scrolling | `overflow`\*, `overflow-x`, `overflow-y`, `scrollbar-gutter` | `overflow-block`, `overflow-inline` (logical axis values reach raster clipping and compete with physical properties and the shorthand; physical/logical/shorthand dirty reads, component rollback and open-axis paint/hit behavior have browser/native controls, with axis-aligned PNG/SVG/PDF and transformed interior checks; transformed fringe equality and broader independent/effect consumers remain open); `overscroll-behavior` and physical `-x`/`-y` (wheel chaining obeys `contain`/`none` and later longhands in nested panes; component rollback and dirty physical/shorthand CSSOM reads have native/live controls; keyboard/touch paths remain open); `scroll-margin`, `scroll-padding` and their physical/logical longhands (`scrollIntoView()` uses lengths, percentages and mixed math in nested panes and the viewport; CSSOM computed serialization and other scrolling operations need work); `overflow-clip-margin` (raster clip geometry handles visual boxes and signed offsets, with scroll-container clamping; rounded corners, vector/PDF output and CSSOM serialization need verification); `scroll-snap-type`, `scroll-snap-align` (mandatory/proximity positions, paired-axis selection, oversized-area interior scrolling and mixed scroll-padding math apply to live scrolling; paired-axis oversized areas, relayout resnapping and CSSOM reads during dirty host callbacks remain open); `scroll-behavior` (`auto`/`smooth` affects CSSOM element writes and `scrollIntoView()` in panes and the viewport; anchor navigation follows root smooth scrolling; other scroll producers need verification) | |
| Flexbox | `flex`\*, `flex-flow`\*, `flex-direction`, `flex-wrap`, `flex-grow`, `flex-shrink`, `flex-basis`, `order` | | |
| Grid | `grid`\*, `grid-template`\*, `grid-template-areas`, `grid-gap`\*, `grid-row-gap`, `grid-column-gap`, `grid-auto-flow` (`row`/`column` and `dense` backfill, including both axes; `RenderOutputParity.GridAutoFlowDenseBackfillsEarlierHole`) | `grid-area`\*, `grid-row`\*, `grid-column`\* and their start/end longhands (typed line math, owned specified expressions, owner-font computation/inheritance and component cascade; invalid substitution and CSS-wide resets; live font/value edits and restoration. `css_grid_line_math` passes 342 assertions with six explicit implementation-limit reference differences; eight PNG/SVG/PDF absolute-reference cases pass at 1×/2×. Pseudo, broader owner-unit, logical/alignment and paged contexts remain partial), `grid-template-columns`, `grid-template-rows`, `grid-auto-rows`, `grid-auto-columns` (supported length units and typed mixed length/percentage math reach explicit/implicit sizing, `minmax()`, `fit-content()` and automatic repetition; inheritance and live resize/font/variable changes have coverage. Used track CSSOM reads retain individual explicit/implicit/collapsed pixel tracks and names; computed non-grid reads retain repeat/math syntax and owner-font lengths (`css_grid_computed`: 50 native/Chromium assertions). Grid-definition shorthands now share validation, component cascade and specified/computed serialization; 145 native/Chromium checks cover reset/preservation, dense flow, importance, inheritance, layer rollback and inline/rule/variable mutations, with seven PNG/SVG/PDF absolute-reference cases at 1×/2× (`css_grid_definition`, `css_grid_definition_geometry`, `GridDefinitionShorthandsReachEveryOutput`). Pseudo-element CSSOM, additional value forms and effect sampling remain open) | |
| Box alignment | `justify-content`, `justify-items`, `justify-self`, `align-content`, `align-items`, `align-self`, `place-content`\*, `place-items`\*, `place-self`\*, `gap`\*, `row-gap`, `column-gap` | | |
| Tables | `border-collapse`, `border-spacing`, `caption-side`, `empty-cells`, `table-layout` | | |
| Multi-column | `columns`\*, `column-count`, `column-width`, `column-fill`, `column-span`, `column-rule`\*, `column-rule-width`, `column-rule-style`, `column-rule-color`, `column-height`, `column-wrap` | | |
| Fragmentation | | `box-decoration-break`, `break-before`, `break-after`, `break-inside`, `page-break-*`, `orphans`, `widows` (multi-column and the explicit paged profile; tested page continuations, avoidance and slice/clone decoration, with remaining layout contexts open) | |
| Lists and generated content | `list-style`\*, `list-style-type`, `list-style-position`, `list-style-image`, `counter-reset`, `counter-increment`, `counter-set`, `content`, `quotes` | | `marker-offset` |
| Text | `white-space`, `text-wrap`\*, `text-wrap-mode`, `word-break`, `line-break`, `overflow-wrap`, `word-wrap`, `hyphens`, `hyphenate-character`, `text-align`, `text-align-all`, `text-align-last`, `letter-spacing`, `text-decoration-style`, `text-decoration-color`, `vertical-align`, `text-spacing-trim`, `text-autospace`, `initial-letter`, `text-box`\*, `text-box-trim`, `text-box-edge`, `dominant-baseline`, `baseline-source`, `ruby-position`, `tab-size`, `text-indent`, `text-decoration-line`, `text-decoration-thickness` | `text-shadow` (bounded selected-font ordering/capture and 1x/2x native/SVG paint; PDF blur edges and broader text contexts remain open), `word-spacing` (computed spacing reaches horizontal ASCII-space paint, overflow fitting and effect fallback; collapse/preservation, negative lengths and live inheritance have PNG/SVG/PDF references; tabs, complete Unicode separators, shaping and vertical contexts remain open), `text-transform` (validated keyword sets and inherited/defaulted computed reads; retained slices preserve source capitalization boundaries; combined/full-width/math-auto paint and language-sensitive word mapping remain open), `text-overflow`, `line-clamp` (horizontal LTR and RTL ellipsis fits across runs, preserves source rectangles, and uses the block marker style. Includes positive-integer clamp grammar, calculated counts, owner-font math, inheritance, and live updates. Mixed bidi, RTL atoms, vertical writing, scrolling, and richer clamp syntax remain open), `line-height` (typed numbers/percentages/length math, variables, shorthand leading, deep/live inheritance and PNG/SVG/PDF consumers are verified; font metric units and parent/root leading are verified in CSSOM and horizontal paint; other font-affecting/orientation consumers remain open), `text-decoration` (multiple line, color, and thickness components paint; skip controls remain incomplete), `text-underline-offset` (lengths and inherited percentages paint in raster and serialize in SVG; PDF remains unverified), `text-underline-position` (`under` uses font descent in horizontal raster, `auto`/`from-font` use the font metric, and SVG serializes the value; vertical placement remains open), `text-decoration-skip-ink` (`auto` and `all` skip solid/dashed/dotted/double/wavy decoration strokes at glyph ink in raster; `none` paints continuously; SVG serializes the value), `text-wrap-style` (`balance` only), `text-justify` (`none` prevents paint-time spacing, `inter-word` distributes only at spaces, and raster/SVG `auto` expands CJK gaps; PDF CJK and general `inter-character` remain incomplete), `text-emphasis`, `text-emphasis-style`, `text-emphasis-color`, `text-emphasis-position` (selected-font horizontal marks, effects and shadows reach native/SVG/PDF at 1×/2×; shorthand projection and live edits are verified; one 1× sips open-circle coverage comparison and broader shaping/vertical/ruby contexts remain open) | `hanging-punctuation`, `alignment-baseline`, `baseline-shift`, `ruby-align` |
| Fonts | `font`\*, `font-family`, `font-size`, `font-weight`, `font-style`, `font-kerning` | `font-variant` (`small-caps` only) | `font-stretch`, `font-size-adjust`, `font-variant-ligatures`, `-caps`, `-numeric`, `-alternates`, `-east-asian`, `font-feature-settings`, `font-variation-settings`, `font-language-override`, `font-optical-sizing`, `font-display` |
| Writing modes | `writing-mode`, `direction`, `unicode-bidi`, `text-combine-upright` | `text-orientation` (no `sideways`) | |
| Colour and background | `color`, `background-color`, `background-position`, `-position-x`, `-position-y`, `background-size`, `background-repeat`, `background-origin`, `background-clip` (box values) | `background-clip:text` (bounded solid/linear/radial layers reach nested block/inline descendants with owner-space coordinates; fragmented inline owners and broader transforms/image/effect consumers remain partial), `background`\* (one selected URL or `image-set()` layer paints in raster/SVG/PDF; multilayer images and broader shorthand components remain partial), `background-image` (one selected image layer; no `cross-fade()`), `background-blend-mode` (image over the background colour only), `background-attachment` (`fixed` and `local` position single raster image/gradient layers to the viewport and scrollable content respectively; vector and multilayer output remain open) | |
| Borders and outline | `border`\* and physical and logical side/axis width, style and colour properties, including one/two-value `border-inline-width`/`-style`/`-color` and `border-block-style` (`RenderOutputParity.LogicalBorderPairsMapByDirectionAndWritingMode`), `border-radius`\* and physical/logical corner radii (`RenderOutputParity.LogicalCornerRadiiMapAndCompeteWithPhysicalCorners`), `outline`\*, `outline-width`, `outline-style`, `outline-color`, `outline-offset` | `border-image`\* and its source, slice, width, outset and repeat longhands paint linear gradients and raster URL sources through the nine-slice raster path; vector output and other image functions remain partial. Physical/logical corner math now shares final border-box percentage bases, computed-unit inheritance and the overlap constraint (`RenderOutputParity.CornerMathUsesFinalBoxAndComputedInheritedLengths`); complete computed CSSOM serialization remains partial. | |
| Effects | `box-shadow`, `opacity`, `mix-blend-mode` | `visibility` (bounded paint/hit/focus and export controls; see visibility rows below), `filter`, `backdrop-filter` (see [§6.5](#65-transform-filter-easing-and-shape-functions)), `clip-path` (basic shapes, raster output only), `mask-image` (stacked URL images and gradients on block boxes), `isolation` (stacking boundaries) | `clip`, `mask-type` |
| Transforms | `transform`, `transform-origin` (including unitless-zero length components), `transform-style`, `perspective`, `perspective-origin` | `translate`, `rotate`, `scale` (literal components affect HTML paint, hit testing, computed style and containing blocks; math, animation and SVG descendant consumers remain open); `backface-visibility` (HTML face culling, raster/SVG output, live hit testing and restyle; complete 3D stacking, grouping and SVG descendant scenes remain open) | |
| Transitions and animations | `transition`\* and its longhands, `animation-name`, `-duration`, `-delay`, `-iteration-count`, `-direction`, `-fill-mode`, `-play-state`, `-timing-function` | `animation`\* (eight CSS Animations 1 components, comma lists, variables and live restyling; typed time math and numeric `linear()` are implemented; broader composition remains partial) | |
| UI | `cursor`, `pointer-events`, `accent-color`, `caret-color`, `caret-shape`, `field-sizing` | `user-select` (computed none/auto/text, native pointer suppression, auto descendants and explicit text overrides; full all/contain pointer behavior remains open), `resize` (desktop none/horizontal/vertical/both on overflow auto/scroll blocks and textarea; min/max, box sizing, inline CSSOM writes and drag cancellation), `appearance` (`none` suppresses native checkbox, radio, range, button, text-control and select chrome in raster; `base-select` has a select consumer; `base` and full compatibility behavior remain open) | `nav-index`, `nav-up`, `nav-right`, `nav-down`, `nav-left` |
| Replaced elements | `object-fit`, `object-position`, `object-view-box`, `image-orientation`, `aspect-ratio` | `image-rendering` (`crisp-edges`/`optimizeSpeed` select nearest sampling; `pixelated` scales to the closest integer multiple with nearest sampling, then smooths to the raster target; `<img>` and background images, including inherited values, are tested by `RenderOutputParity.ImageRenderingCrispEdgesUsesSourcePixels` and `ImageRenderingPixelatedBlendsAtNonintegerScale`. Originating-item marker sampling, affine crisp scaling and retained filters have independent PNG controls at both densities; computed inheritance/defaulting and live edits are tested. Affine pixelated device footprints for images/backgrounds/markers have literal PNG controls for flips, quarter turns, anisotropic scaling and retained effects. Projective footprints, noninteger browser filtering, other image consumers and vector/paged sampling remain partial.) | |
| Containment | | `contain-intrinsic-size`\* and its longhands (strict axis grammar, `auto none`, owner-relative math, shorthand/logical priority, computed inheritance, live flex sizing and per-axis browsing memory lifecycle and independent committed memory have tests; all five getters preserve auto/none and owner-relative computed lengths through dirty changes, inheritance and pseudo reads without retained pool growth; explicit automatic fallbacks reach intrinsic measurement and PNG/SVG/PDF controls; broader independent CSSOM/lifecycle and applicability remain open), `contain` (tested size/inline-size, layout/paint formatting contexts, horizontal column end-gap breaks, zero-level stacking, rounded descendant paint/hits, counter/quote scoping in browsing and independent views, and live reset; broader applicability remains open), `container`\*, `container-name`, `container-type` (tested browsing size/inline-size query selection, size containment and independent formatting context), `content-visibility` (tested browsing `visible`/`hidden`/`auto`, viewport/nested-pane/focus/selection relevance, remembered placeholders with auto removal/display-none/detachment controls, connected proximity history, descendant paint/hits, deferred motion/observers, explicit skipped-opacity queries, queued typed state-change events, post-scroll `scrollIntoView()` activation and `innerText`; hidden block placeholders and print `auto` contents have independent-view and PNG/SVG/PDF tests. Independent memory has commit/failure/retained-page pixel controls; broader fragmentation, top-layer relevance, event flags/task-order interop and complete query/applicability coverage remain open) | |
| SVG | `fill`, `stroke`, `stroke-width` (inline SVG descendants share the cascade and computed getters; see [§15](#15-svg)) | `fill-opacity`, `stroke-opacity`, `stroke-dasharray`, `stroke-dashoffset`, `stroke-linecap`, `stroke-linejoin`, `stroke-miterlimit`, `fill-rule`, `clip-rule`, `paint-order`, `stop-color`, `stop-opacity`, `flood-color`, `flood-opacity`, `lighting-color`; `marker-start`, `marker-mid`, `marker-end`, `marker`*, `vector-effect`, `color-interpolation`, `color-interpolation-filters`, `text-anchor` (registered validation and computed getters reach existing paint/interaction consumers; marker shorthand mutation and live vector hit tests are verified. Animation/transition sampling, full shorthand serialization, broader color interpolation and extended grammars remain open) | |
| Other | `zoom` | `all` (tested `initial`, `unset`, `inherit`, `revert` and `revert-layer` behavior; full property coverage remains open) | |

**Not recognized at all** (dropped): `will-change`; `touch-action`; `offset-*`; `font-synthesis`; `font-palette`; named scroll-progress timelines; `transition-behavior`; and SVG properties outside the registered families above (for example resource/effect properties without registered validation and general CSSOM consumers).

## 8. Layout Modes

Every mode below lays out the same tree, and all positions and sizes are fractional CSS pixels. Flex, grid and table layout share a measure-then-place engine for intrinsic (min-content, max-content, fit-content) sizes.

| Mode | Status | Notes |
|---|---|---|
| Block flow | ✅ | Margin collapsing (siblings, parent and child, empty blocks), block formatting contexts (`display: flow-root`, `overflow`, floats, inline-blocks), `auto` margins for centering. |
| Inline formatting | ✅ | Line boxes, `vertical-align`, `line-height`, `inline-block`, `inline-flex`, `inline-grid`, replaced elements on the line; text details in [§11](#11-text-and-fonts). |
| `display` values | ✅ | `block`, `inline`, `inline-block`, `flex`, `inline-flex`, `grid`, `inline-grid`, `flow-root`, `list-item`, `contents`, `none`, the `table-*` family and `ruby` (annotation placed above the base) were checked. |
| Flexbox | ◐ | Direction, wrapping, `gap`, `flex-grow`/`-shrink`/`-basis`, `order`, `justify-content` (including `space-evenly`), `align-items`/`-self`/`-content`, auto margins and baseline alignment. Items flattened through `display:contents` use the real flex box's padding/border offsets across rows, columns, reverse flow, wrapping, RTL and vertical writing (`render_flex_contents_position.test.cjs`, RI-136). Numeric `flex` shorthands retain an omitted `0%` basis for browser interoperability (LI-067; the specification discrepancy is documented in [CSSWG #5742](https://github.com/w3c/csswg-drafts/issues/5742)); explicit zero lengths keep their distinct behavior (`test/online/render_flex_omitted_basis.test.cjs`). Nested row intrinsic minima retain cyclic percentage preferred sizes as auto, including substituted math/logical widths and live changes (`test/online/render_flex_percentage.test.cjs`, RI-062). `align-items: last baseline` is not fully spec-correct, and flex containers nested more than 16 deep are not laid out further. |
| Grid | ◐ | Named/numeric absolute placement supplies the grid-area containing block before child sizing, preserving percentages, constraints and static/fixed containing-block controls (RI-058). Nested grids retain formatter geometry and natural versus assigned block sizing under common alignment changes (RI-059); native, Chromium, real PNG and live event controls cover these increments (D9.1.1v4 / D9.1.3v2). Percentage preferred widths contribute with an unsolved grid-area basis during track sizing; percentage math is then resolved in the solved area with owner fonts/variables. Native and event tests cover the column path, constraints and reflow (RI-048; D9.1.1v4 / D9.1.3v2). Track lists with `px`, `%`, `fr`, `auto`, `min-content`, `max-content`, `minmax()` and `fit-content()`; `repeat()` with `auto-fill` and `auto-fit`; named lines and areas; line-number placement and spans; implicit tracks; gaps; box alignment. Font-relative track lengths and pure-length `calc()` now resolve through the common unit resolver, including in fixed `repeat()`, `minmax()` and implicit rows (`RenderOutputParity.GridTracksResolveFontUnitsAndLengthCalc`); `grid-auto-flow: dense` backfills earlier holes (`RenderOutputParity.GridAutoFlowDenseBackfillsEarlierHole`). Mixed length/percentage `calc()`, `min()`/`max()`/`clamp()` and inherited computed lengths now use the full inner grid reference box, independently of gaps; explicit/implicit tracks, cyclic auto-height rows and auto-repeat have live and PNG/SVG/PDF checks (`css_grid_track_math`, `GridTrackMathMatchesLiteralSizesAcrossOutputs`). Post-placement `auto-fit` now preserves explicit/negative line placement and collapses empty tracks/gutters on both axes, including preceding implicit tracks; surviving-track alignment and zero-size contributions have native/Chromium live and raster controls plus independent absolute-reference PNG/SVG/PDF pixels at 1×/2× (`css_grid_auto_fit`, `GridAutoFitCollapsesTracksAndGuttersAcrossOutputs`). Multiple decoded aliases, repeat-boundary unions, positive/negative occurrences, anchored named spans, implicit-name fallback and live retargeting have native/Chromium geometry checks and absolute-box PNG/SVG/PDF comparisons at 1×/2× (`css_grid_named_lines`, `GridNamedLinesRetainAliasesAndOccurrencesAcrossOutputs`). Growable tracks, placements, intrinsic contributions and sizing indices replace the 64-track/256-item loss; sparse occupancy preserves negative expansion without a dense-cell cap. Full area names and dimensions, including unnamed cells and unsized explicit tracks, have native/Chromium controls (`css_grid_capacity`, 24 assertions). Radiant limits explicit tracks to 10,000 and origin-zero lines to [-10000,10000]; crossing areas clip and wholly outside areas move to the edge track, with eight native UI policy controls (`css_grid_extent_policy`). Used-track, computed non-grid, placement/definition shorthand and decoded-area CSSOM now have focused native/Chromium checks, including causal mutations and owner-pool retirement; area and definition controls reach PNG/SVG/PDF at 1×/2×. Anonymous child text now participates in track sizing and auto-placement; ten horizontal native/Chromium controls cover fixed/auto tracks, indentation, alignment, contents flattening, whitespace suppression and retained reflow (`layout_grid_anonymous_text`, `AnonymousGridTextParticipatesInTracksAndRetainedLayout`). **Gaps:** pseudo CSSOM, repeat integer math, broader math/line-name contexts, logical-axis/intrinsic/alignment cases and independent paged grid remain open. Broader named-line contexts remain unqualified. |
| Tables | ✅ | Automatic and fixed layout (CSS 2.1 §17), `border-collapse` with conflict resolution, `border-spacing`, row and column spans, captions, row groups, anonymous table boxes, `display: table*` on any element. Originating column/group and row/group backgrounds share cell coverage while retaining source image positioning; 21 native/browser controls cover spanning solid/gradient/image layers, gaps, missing/hidden cells, alpha and retained reflow at both densities, with focused continuous SVG/PDF exports (`TableBackgroundsUseSourcePositioningAndCellCoverage`). Complete fragmented-table paint remains unqualified. |
| Floats and `clear` | ◐ | Fixed-size floats pack and clear on the line/block axes in horizontal, vertical and sideways flows, including asymmetric/signed margins and automatic BFC block-size containment ([writing-mode milestone 32](../vibe/impl/Radiant_Impl_Writing_Modes_WPT.md#milestone-32-bfc-float-placement-shares-one-logical-coordinate-contract)). Horizontal `inline-start`/`inline-end` use the containing block's direction. Definite-size BFC/replaced boxes avoid floats on the containing line/block axes, including sideways contexts and root containment ([milestone 33](../vibe/impl/Radiant_Impl_Writing_Modes_WPT.md#milestone-33-block-float-avoidance-consumes-the-containing-flow-axes)). Clearance recomputes available inline space before BFC sizing and wrapping, including selective sides and retained reflow ([milestone 34](../vibe/impl/Radiant_Impl_Writing_Modes_WPT.md#milestone-34-clearance-and-avoidance-share-the-final-placement-interval)). General nested shared-BFC conversion, collapsing-through margin chains, fragmented and intrinsic float sizing remain partial. `shape-outside` applies the qualified horizontal contours described above; float placement and `clear` retain margin-box geometry. |
| Positioning | ◐ | `relative`, `absolute` and `sticky` (re-resolved as the page scrolls), `inset` and its longhands, `z-index`. Atomic inline line alignment retains enclosing relative-inline offsets (**RI-072 / D5.5.1**). `fixed` boxes use the initial containing block (or a transformed or contained ancestor); they scroll with the page in `lambda view` instead of staying pinned, which was not verified here. |
| Anchor positioning | ◐ | Named and popover-invoker anchors support absolute and fixed box placement, size queries, position areas, scoped name lookup, default-anchor scrolling and anchor-center alignment. Retained layout responds to anchor moves. Position-try rules, position visibility, fragmented containing blocks and broader transform and scrolling cases remain open (RI-142, **D9.1.1v4 / D9.1.3v2**). |
| Multi-column | ◐ | `column-count`, `column-width`, `columns`, `column-gap`, `column-rule`, `column-fill`, balancing, `column-span: all`, and `break-before`/`-after`/`-inside`, `orphans` and `widows` inside columns. Named, `rgb()` and default `currentColor` column rules paint in SVG. Fragmentation is simplified; the multi-column WPT suite records 144 full and 218 partial passes of 362. |
| Lists and counters | ◐ | Markers inside and outside, selected URL/gradient `image-set()` markers with density-aware natural size or 1em default size, live source/none changes and active paint transforms; bounded repeating/transparent marker images export through PNG/SVG/PDF at 1×/2×, `list-style-type` (decimal, roman, alpha, bullet, `japanese-informal` and `cjk-decimal` styles checked), `list-style-image`, `<ol start>`, `<ol reversed>`, `<li value>`, `counter-reset`/`-increment`/`-set`, `counter()` and `counters()` with a style argument. Japanese informal uses the CSS −9999…9999 range and CJK decimal fallback. `::marker` styling is partial (see [§3](#3-css-selectors)); `@counter-style` is not supported. |
| Writing modes and bidi | ◐ | Vertical and sideways flows have bounded geometry coverage, with remaining compound-flow and glyph-paint gaps detailed in [§11](#11-text-and-fonts). `direction` and `unicode-bidi` apply; reordering of mixed-direction text needs the optional FriBidi library. |

Gap consumers in flex, grid and multicolumn layout resolve length-valued
`calc()`, `min()`, `max()` and `clamp()`, including substituted custom properties
and owner-relative font units. The native live-mutation regression and Chromium
coordinates agree (RI-042; D5.5.1). Pure percentages retain their existing
container-size handling; percentage-containing math gaps still need a retained
expression and used-container basis.

Intrinsic width contributions classify variable-backed width/max-width values
after substitution, preserving definite length caps and genuine cyclic
percentages (RI-043; D5.5.1). Image contributions also preserve authored CSS
width overrides over HTML dimension hints, including automatic and cyclic
percentage widths; bare hints retain their existing behavior (RI-044).

### 8.1 Paged Media and Formatting Inputs

`lambda render report.html --paged -o report.pdf` and `lambda view report.html --paged` use the browsing layout with page-break hooks and a separate page composer. Markdown (`.md`, `.markdown`) uses its browsing loader and stylesheet; print rules add 15 mm `@page` margins, keep headings with the following block and wrap code blocks. This is a **partial publishing profile**: flex/grid and other monolithic boxes can move whole or be sliced, while their finer fragmentation and full paint fidelity remain unqualified. Page geometry, resource, reference and budget errors still produce diagnostics. The [integration record](../vibe/impl/Radiant_Impl_Paged_Integration.md) tracks this transition and its outstanding gates.

| Feature | Status | Implemented scope and remaining limits |
|---|---|---|
| HTML/CSS page flow | ◐ | Blocks and paragraphs, nested inline text, lists/counters, atomic images, forced and avoided page breaks, `orphans`/`widows`, page-side breaks, and slice/clone box decoration. A line with no break that fits its measure (preserved or `nowrap` text, a long word, an atomic box with no-break neighbors) is placed start-aligned and overflows the end edge (CSS 2.2 §9.4.2, CSS Text 3 §6.1) instead of failing the edition. HTML element defaults apply at UA origin from the same table as the browsing view: headings, paragraphs, inline text styles, `pre`/`code` (including the 13/16 monospace medium size), lists and nested markers, quotations, definition lists, links and table cells. Presentational attributes and non-solid UA chrome such as `hr` and `fieldset` borders are outside the paged profile. Percentage/containing-block and source-font behavior have focused tests. Browsing layout handles flex, grid, inline-block, positioned boxes, side floats and element multicol. Monolithic containers move whole when possible and otherwise slice; row-level flex/grid fragmentation is deferred. Page-fixed content repeats on every physical sheet, including blank pages, and re-layouts percentage dimensions/offsets when the sheet changes size. Retained boundary commands preserve supported gradients, images/layers, border images, styled/rounded borders and outer shadows; inline span and text decorations have focused retention controls. Masks, inset shadows, transforms/effect ordering, mixed atomic inline decorations and broader percentage-height/fragment combinations remain open. |
| Page rules and generated furniture | ◐ | Named/sided/first/blank `@page` rules, page/page-total counters, named strings, running elements, target text/counter references and convergence. Headers/footers and styled margin content are tested; complete CSS Paged Media/Generated Content conformance is not claimed. |
| Tables across pages | ◐ | Automatic/fixed columns, repeated headers/footers, cell and caption continuations, spans, missing cells, column/group backgrounds, spacing, vertical/baseline alignment, break avoidance and conditional furniture have controls. Collapsed borders resolve each grid edge by CSS 2.2 §17.6.2.1 (hidden, width, style; cell, row, row group, column, column group, table), lay out half widths, paint whole widths centered on the grid lines, and treat the table width as including half its outer borders. Repeated groups and cell slices use the browsing grid's resolved borders and slice/clone fragment edges. Split cells align each slice independently. Caption wrappers and painted grids are separate; source-order caption counters, bottom-caption border placement, fixed caption minimum sizing and retained continuation output have focused controls. The FO/native preview and physical-PDF pair gate passes; complete table/fragmentation combinations and FOP comparison remain open. |
| Notes and page floats | ◐ | Footnotes with auto/line/block call policies and top/bottom page floats reserve space beside their anchors. Notes continue across areas, rewrap at changed widths and retain their original percentage indents. Calls and markers use the normal cascade; heading `counter-set` declarations update following notes. Deferred page-float scheduling and broader fragmentation combinations remain open. |
| Native page documents (`.rpd`) | ◐ | Namespace-aware page masters, conditional/repeated master sequences, logical folios, named body/edge regions and static flows. Native presentational hints feed the browsing cascade; static regions, folios and terminal masters use the page composer. Typed whitespace and line stacking, body leaders and native/FO output pairs have focused coverage. Multiline/RTL/intrinsic leaders and further FO refinements remain partial. Arbitrary width changes inside an open flow run are diagnosed. |
| XSL-FO (`.fo`, `.xslfo`) | ◐ | Formatting-preserving XML intake translates the admitted master/sequence/region, block/inline, table, list, graphic, note, float and leader subset into native controls and CSS. Selected property expressions, inheritance, compound spaces/keeps and original-source diagnostics are tested. SVG instream graphics use namespace-aware geometry/resources. Full XSL-FO property applicability/refinement and FOP equivalence remain open; no XSLT execution. |
| Fixed PDF pages | ◐ | Import all pages or explicit source ranges, retaining page boxes/origins, quarter-turn rotation and source labels through common preview/export. Page-budget overflow fails rather than silently truncating. General PDF import fidelity is still limited by the PDF package. |
| Native typesetting providers | ◐ | `PagedNativeFlowBinding` connects replayable body/static/nested providers to shared page-flow struts and line minima. Producer-owned line alternatives, signed break preferences, forced/forbidden boundaries, ordered vertical glue, body marks and forward targets retain source identities and immutable paint owners. Native insertion/float scheduling and static mark/target events remain diagnosed outside this profile. The old page-plan/policy and hold/reinsert engine stays removed; a complete TeX frontend is not implemented. |

Paged editions retain their own fragment generations and resource ownership under **D5.5.1 / D5.1.4**. Historical passing totals for the old item engine do not qualify the new flow; the migrated paged/reuse suites and FO/native pair controls qualify their admitted behavior; aggregate, independent-reference, platform and release/performance results remain recorded separately. Native/FO equivalence alone does not establish FOP conformance. See the [integration record](../vibe/impl/Radiant_Impl_Paged_Integration.md) and [output options in §17.1](#171-paged-preview-and-export).

## 9. Box Model and Sizing

| Feature | Status | Notes |
|---|---|---|
| `margin`, `padding`, `border-width`, percentages against the containing block's width | ✅ | Checked: `padding-top: 10%` resolves against the width. Spacing shorthands reject unsupported values before cascade; in quirks-mode HTML, unitless numbers in `margin`/`padding` are parsed as px, while standards-mode declarations reject them. |
| `box-sizing: content-box \| border-box` | ✅ | Focused CSSOM checks distinguish resolved CSS width/height from border geometry, including constraints and visual transforms (RI-202; `render_relational_mutations.test.cjs`). |
| `width`, `height`, `min-*`, `max-*` | ◐ | Lengths, percentages, `auto`, `min-content`, `max-content`, `fit-content`, `fit-content()` and `stretch`. `initial`/`unset` now give `auto` for width and height; intrinsic inline separators cross transparent wrappers without duplicating adjacent spaces (RI-150); growth in known auto-column passes retains indefinite percentage bases, explicit flex bases retain sizing-box edges (RI-151), and intrinsic ratio bases transfer cross bounds (RI-152); other sizing cases need broader checks ([§5](#5-cascade-inheritance-and-custom-properties)). |
| `aspect-ratio` | ✅ | Width transfers to auto height in block and flex layout. Verified for row and column flex, flex growth, overflow, max-height, border-box sizing and parent-assigned height through nested flex layout (RI-256, **D9.1.3v2 / D5.5.1**). |
| Margin collapsing | ✅ | |
| `overflow: visible \| hidden \| clip \| scroll \| auto` | ✅ | Establishes a block formatting context, clips painting (including rounded corners), and creates a scroll container in `lambda view`. |
| Logical properties (`margin-inline`, `inset-block`, …) | ◐ | Margins, paddings, insets, `inline-size`/`block-size`, logical border sides/axis pairs and the four logical corner radii map by `direction` and `writing-mode` (checked: `padding-inline-end` lands on the left under `rtl`, `inline-size` becomes the height under `vertical-rl`, and logical border colors/widths and radii map to physical edges/corners). Logical corner `calc()`, `min()` and `clamp()` share the physical radius consumer and keep percentages until the final border box ([§7](#7-css-property-coverage)); complete computed CSSOM serialization remains partial. |

## 10. Backgrounds and Borders

Status is for the raster painter (PNG, JPEG and the `lambda view` window); SVG and PDF output differ in places, listed in [§17](#17-output-targets).

| Feature | Status | Notes |
|---|---|---|
| `background-color` | ✅ | |
| `background-image: url()`, one layer | ✅ | Local files, relative paths and `data:` URIs, with `background-repeat`, `background-position`, `background-size` (lengths, `cover`, `contain`) and `background-origin`. |
| Several background layers | ◐ | Ordered URL, selected-image, linear/radial/conic and `none` layers share the tile/gradient producer in raster, SVG and PDF. Independent position/size/repeat/origin/clip/attachment/blend periods survive image-count changes and explicit inheritance; shorthand/longhand validation preserves invalid literal winners and applies substituted defaults. Physical positions and sizes retain owner-normalized percentage/nonlinear math. Uniform repeats preserve fractional coverage and actual `space` gaps. Mixed attachment/scroll and causal 1×/2× mutations have live pixels. Nine computed component getters share the cascade/shorthand decoder, owner fonts, generated before/after contexts and caller-owned full-length serialization. Explicit radial radii infer circle/ellipse, keep owner font units and per-tile percentage axes, and deep-clone/reclaim computed syntax. Full radial/conic centers retain edge origins and owner-normalized math; caseless gradient metadata corrects the uppercase radius-validator regression. Gradient stops retain owned computed math; used-line fixup is shared by backgrounds, borders, raster text and masks. Typed stop/body validation preserves earlier invalid literal winners and selected-image grammar. The frozen mask checkpoint passes 6,647 Lambda/input; 4,304 full /349 partial Radiant; 241/242 export groups; matching 131-input ASan (1,098 native cases, 708 background/geometry/read/mask, four raster mask/text and 600 marker comparisons, 270 live assertions per runtime, Canvas JS golden). Two ordered PDF edge assertions and 226 deferred /89 unapproved imports remain open. SVG/PDF clipped-gradient-text and visibility omissions are separately reproduced P2.2 work; the existing radial-mask export repair is qualified below. Image/shorthand getters, effect sampling, complete gradient body/stop/hint/interpolation grammar, broader transformed sampling and family acceptance remain open under [CI-18](../vibe/radiant/Radiant_CSS_Cascade.md#318-ordered-background-layers-delivery-contract-implementation-pending). |
| `background` shorthand with an image | ◐ | Ordered URL/selected-image/gradient layers share component decoding with the longhands and computed reads. Native validation, causal live changes and `BackgroundShorthandValidationReachesPaintAndComputedFallback` exercise combined position/size/box/repeat/attachment grammar and substituted defaults through all outputs. Full shorthand reflection, image acceptance, transformed/independent/paged consumers and family acceptance remain open (**CI-18**). |
| `image-set()` generated replacement | ◐ | Density/type-selected raster images have natural sizing and live source changes. A single pseudo image follows CSS Content 3 replacement behavior; Chromium 152 retains a two-CSS-pixel inline baseline offset in the bounded reference (CSSWG issue 2889). Broader generated-image grammar, gradients and paged producers remain unqualified. |
| `linear-gradient()`, `radial-gradient()`, `conic-gradient()`, `repeating-*` | ◐ | Qualified linear/radial stop computation and range colors reach raster/SVG/PDF; all eleven registered 2× PDF range edge comparisons pass. Broader conic/repeating output contexts remain partial. |
| `background-clip`, including `text` | ◐ | PNG and SVG record bounded text-clipped backgrounds through nested block/inline descendants, including radial paint, nested owners and owner-space offsets (RI-130; **D9.1.1v4 / D5.5.1**). Fragmented inline owners, broader descendant transforms/effects and independent PDF qualification remain open. |
| `background-blend-mode` | ❌ | `multiply` over two gradient layers did not blend in a spot check. |
| `background-attachment` | ◐ | `scroll`, `fixed` and `local` validate before cascade. Raster `fixed` uses the viewport positioning area while keeping the element's background clip; `local` sizes the positioning area to scrollable overflow and follows its live scroll position. Both work through the longhand and a single-layer `background` shorthand. `inherit` copies the parent's computed attachment. `RenderOutputParity.FixedBackgroundAttachmentUsesViewportPosition`, `LocalBackgroundAttachmentSizesToScrollableContent` and `LocalBackgroundAttachmentMovesWithScrollContent` compare pixels. Multilayer backgrounds, transformed containing blocks and independent SVG/PDF attachment qualification remain open; vector image producers now share the raster positioning and clip plan. The computed state follows **D5.5.1**. |
| `border-style` | ✅ | `solid`, `dashed`, `dotted`, `double`, `groove`, `ridge`, `inset`, `outset`, mixed per side. SVG and PDF output draw `dashed` and `dotted` borders as solid. |
| `border-radius` | ✅ | Per-corner and elliptical radii; backgrounds, borders and overflow clipping follow the curve. Focused math, inherited units and resizing checks pass; complete computed CSSOM serialization remains partial. |
| `border-image` | ◐ | Linear-gradient and raster `url()` sources paint from longhands or the shorthand with nine-slice source cuts, one-to-four slice/width/outset values, `fill`, and two-axis `stretch`/`repeat`/`round`/`space` tiling. The shorthand competes with explicit longhands by cascade order (`RenderOutputParity.BorderImageShorthandCompetesWithLonghandsInCascade`). The `enhance5_spec_border_image_gradient_01` browser reference matches exactly; focused raster cases check used areas, repeat tiles, URL crops, intrinsic `auto` width and center fill. Raster/SVG/PDF share the nine-slice producer for raster URL and linear-gradient sources, including selected `image-set()` density and owned gradient stops under deferred effects. Focused untranslated/translated 1×/2× references require visible selected-color coverage. Slice clips follow the tiles' transform and export bounds include translated content. Radial/conic and SVG URL/vector sources, broader transformed sampling and projective export and independent/paged consumers remain open. |
| `box-shadow` | ✅ | Outer and `inset`, spread, blur, several shadows, rounded corners. SVG and PDF output embed it as a raster image. |
| `outline`, `outline-offset` | ✅ | SVG output approximates `dotted` with dashes. |

## 11. Text and Fonts

Radiant uses Lambda's own font engine (`lib/font/`) for font loading, glyph metrics, kerning, fallback and rasterization, with the platform font service underneath: CoreText on macOS, fontconfig on Linux, DirectWrite on Windows. **Text shaping is the largest gap:** there is no HarfBuzz or equivalent shaper, so glyphs are placed one per character. Latin, Greek, Cyrillic and CJK text lay out well; Arabic, Indic and other complex scripts do not.

### 11.1 Fonts

| Feature | Status | Notes |
|---|---|---|
| TrueType, OpenType, collections (`.ttc`) | ✅ | CFF-flavoured OpenType outside macOS was not verified. |
| WOFF, WOFF2 | ✅ | Checked: a WOFF2 face loaded through `@font-face` changes the measured text. |
| `@font-face` | ◐ | `url()`, `local()`, `format()` and `unicode-range` (per glyph). Remote sources load asynchronously through Input (**D9.1.2v2**). Radiant validates the font bytes before installing the downloaded source, which preserves a decoded fallback when an earlier HTTP response contains invalid bytes. The JS `document.fonts.load()` consumer verifies this path against Chromium (JS13-L33). Automatic/default weight retains the requested variation and size/weight cache identity (LI-068); explicit single weights retain their clamp. `font-display` and weight ranges remain partial; see [§4](#4-at-rules). |
| System fonts and fallback | ✅ | Per-character fallback through the platform font service; `serif`, `sans-serif` and `monospace` were checked. HTML UA `pre` and relative heading code now preserve Chromium's 13/16 fixed-font scaling (`RenderOutputParity.UaMonospaceKeepsRelativeHeadingAndPreSizes`). The generic families `emoji`, `math` and `fangsong` are not mapped. |
| Variable family lists | ✅ | Pending substitutions may appear before or after other font families, with commas in their fallbacks retained until substitution. Declaration and property-value parsing share this path (LI-072, **D9.1.3v2**). Focused parser/native controls cover font selection, invalid variables and live changes; the same font metrics and admission cases pass in Chromium. |
| `font` shorthand computation | ◐ | Loader-time normal/pseudo component reads share cascade selection and source-grammar substitution. Native inheritance preserves a local shorthand, inherits computed parent weight/style/variant and retains local UA defaults. Fifteen font cases match Chromium; Coda's zero-specificity heading retains700 after layout (RI-178/179, LI-092; **D9.1.1v4 / D9.1.3v2**). Complete CSS-wide reset, system-font and relative-weight contexts remain unqualified. |
| Kerning | ✅ | Pair kerning from `GPOS`/`kern`; `font-kerning` is honoured. |
| Ligatures, OpenType features | ❌ | No `GSUB`: no ligatures, and `font-feature-settings` and `font-variant-*` are parsed only. `font-variant: small-caps` is synthesized. |
| Variable fonts | ◐ | Only the `wght` axis, driven by `font-weight`, on macOS. `font-variation-settings` is parsed only. |
| Synthetic bold and italic | ◐ | Synthetic bold on Linux and Windows, synthetic italic on macOS. The `font-synthesis` property is not recognized. |
| Colour fonts | ◐ | macOS draws colour glyphs through CoreText, so Apple Color Emoji works. Linux and Windows support `COLR` v0 and `CBDT`/`CBLC` only: no `COLR` v1, `sbix` or SVG-in-OpenType. |
| Emoji | ◐ | Colour emoji and the VS16 presentation selector work. ZWJ sequences are drawn as their separate glyphs, and skin-tone modifiers are dropped. |
| `font-stretch`, `font-size-adjust`, `font-optical-sizing` | ❌ | Parsed only. |

### 11.2 Text layout

| Feature | Status | Notes |
|---|---|---|
| `white-space` (all values, including `break-spaces`), `text-wrap` (`wrap`, `nowrap`) | ✅ | WPT white-space: 223 of 291 tests match fully. |
| `white-space-collapse` | ◐ | Supports `collapse`, `preserve`, `preserve-breaks` and `break-spaces`. Shorthand order and inherited wrapping are covered by `RubyBaseSpaceCollapseCompetesWithTheShorthand`. |
| `text-wrap: balance`, `text-wrap-style: balance` | ◐ | Forced-break groups balance independently; preserved newlines, normal line counts through ten lines, center alignment, float exclusion/clearance and retained reflow have native controls. Atomic inline-flow line-count probes avoid self-recursive balancing (RI-131). Candidate content widths remain assigned during balance/intrinsic-axis height queries (RI-132). Collected-text probes reuse contextual inline flow, and intrinsic separator advances retain authored tracking (RI-148). Mixed-font paragraph probes, complete shaping, paragraph-wide float optimization and exact clamped-prefix selection remain partial. |
| Line breaking | ◐ | A subset of UAX #14 covering ideographs, small kana, break-after/glue classes and ZWJ; `word-break`, `overflow-wrap` and `line-break` values. Closing-punctuation candidates retain following context across inline boxes and share EX/IS/SY restrictions; twelve native/browser controls cover nested/padded spans, preserved spaces, nowrap and anywhere at 1×/2×. CJK wraps in the `pretext` suite. On macOS the platform line-break resource supplements this subset, with native Thai/Khmer boundary checks; broader platform/language conformance remains partial. |
| Hyphenation | ◐ | `hyphens: auto` for English only (`lang="en"`, `en-US`). Soft hyphens and `hyphenate-character` work. |
| `text-align` (including `justify`), `text-align-all`, `text-align-last`, `letter-spacing` | ✅ | `text-align-all` wins against the shorthand by cascade priority; `text-align-last` inherits and can override the shorthand's last-line reset. |
| `word-spacing` | ◐ | Computed spacing reaches horizontal ASCII-space paint, ellipsis fitting and effect fallback after whitespace collapse/preservation. Eight browser references pass PNG/SVG/PDF at 1×/2×; 139 live checks cover computation, inherited mutation, frame-committed geometry and pixels. `normal` computes to `0px`. Tabs, complete Unicode separators, cross-node/shaping/vertical contexts and decoration placement remain open. |
| `text-transform` | ◐ | Keyword-set validation rejects unknown, duplicate and conflicting case tokens. Shared computed reads preserve inheritance, invalid-substitution defaulting and combined values; repeated native reads release scratch. Suffix painting preserves source capitalization boundaries across raster, shadows and exports (`css_text_overflow_rtl`). Full-width/combined/math-auto paint, language-sensitive case mapping and general Unicode word boundaries remain unqualified. |
| `text-indent` | ✅ | Lengths, percentages, `calc()`, `hanging` and `each-line`; the modifier WPT browser comparison matches all boxes and text runs. |
| `line-height` | ◐ | Shared typed computation preserves inherited number multipliers and declaration-owned percentages/lengths, including math, variables, font-shorthand leading, zero fonts, deep/live reads and originating pseudo fonts. Invalid dimensional math preserves earlier declarations; negative/NaN math clamps after computation. `cssom_line_height_values.json` verifies 63 Chromium-confirmed values. Two render regressions verify line boxes, live mutation, zoom once, and multiline PNG/SVG/PDF output. Retained lengths follow **D5.5.1**. `cssom_font_metric_units.json` adds 58 Chromium-confirmed metric and parent/root leading checks. Shared font metrics and two additional paint regressions verify inherited metric lengths, live family/root-leading mutation and PNG/SVG/PDF at 1×/2×. Other font-affecting properties, native inherited orientation, complete pseudo variable scopes and infinity handling remain open. |
| `vertical-align` | ✅ | Replaced HTML `align=center/middle` uses the parent baseline; CSS `middle` also uses parent x-height. Hint/author precedence, rollback and retained transitions have native controls. The legacy `bottom` hint's spec/browser disagreement remains open. |
| `text-decoration` | ◐ | Horizontal solid/dashed/dotted/double/wavy lines use shared native/SVG/PDF metrics and complete ink gaps at 1×/2×. Current/transparent color state, resets/inheritance and shorthand component winners have live references. Decorations participate in complete shadow silhouettes, foreground lines follow shadows, and translated solid/wavy paint matches placed geometry. Exact patterned vector clip fringes remain failed; broader decorating-box/fragment geometry, emphasis, shaping and vertical contexts remain open. |
| `text-shadow` | ◐ | Selected-font horizontal grayscale glyphs and decorations preserve authored layer and background/shadow/foreground order. Retained descendants refresh the parent's computed shadows after custom-property/font changes; implicit inheritance and explicit `inherit`/`unset` retain parent-relative offsets, child overrides and initial resets (`test/online/render_text_shadow_inheritance.test.cjs`). Owned list copies follow **D5.5.1**. Sharp/blurred/partial-alpha layers, colored backdrops, translation and smaller source owners have exact PNG/SVG/PDF references at both densities. Each complete silhouette receives layer alpha once; private zero-alpha capture margins are trimmed before publication. Live mutation, font/source retirement and atomic failure have normal/ASan controls. Emphasis, color fonts, fragmented/ancestor geometry, nonuniform/projective transforms and independent/paged contexts remain open. |
| `text-overflow: ellipsis` | ◐ | Shared horizontal LTR/RTL fitting paints one block-styled marker across inline runs without changing source rectangles. Combining clusters, first-cluster clipping, case expansion, inherited/live font-color changes and disable/restore are covered. Fourteen LTR and fourteen RTL visible-reference cases pass in Chromium and PNG/SVG/PDF at 1×/2×. The RTL fixture passes 114 assertions, including inherited direction/font/color mutation, disabling/restoration and source capitalization boundaries. Native SVG plain text uses selected-font outlines. Horizontal LTR inline-block/image contributions now share paint/hit suppression, with six output references and live width restoration. Mixed bidi, RTL atoms, pure-atom lines without a text host, vertical, scroll and decorated/transformed contexts remain open. |
| `line-clamp` | ◐ | The shared paint plan fits the final line and suppresses the marker when nothing was discarded. Supports positive integer counts, calculated rounding, owner-font math, computed inheritance, and invalid substitution defaults. Coverage includes horizontal LTR and plain Latin/Hebrew RTL clamp cases. Richer shorthand and longhand syntax, mixed bidi, and broader layout contexts remain open. |
| WebKit box display, `-webkit-box-orient`, `-webkit-line-clamp` | ◐ | Input emits standard `display`, `flex-direction` and `line-clamp` declarations (D10.1.9). A complete vertical clamp block uses a flow box. See the [view property groups design](../vibe/radiant/Radiant_Design_View_Prop_Groups.md#dv65v2--normalize-webkit-box-syntax-at-css-input). |
| `text-emphasis` | ◐ | Shared selected-font half-size horizontal marks use normalized em metrics and owned hinted resources in native/SVG/PDF. Placement, currentColor, longhand order, transforms, shadows and live edits pass at 1×/2×; shorthand member reads/replacement, priorities, pending/global values and removal have browser controls. One 1× sips open-circle strong-coverage comparison remains failed; SVG and direct Poppler pass its unchanged threshold. Output-density resources do not qualify arbitrary-resolution vector text. Broader shaping/grapheme, fragmented/ancestor/selection, vertical/ruby and computed/API contexts remain open (**FT-15 / FT-16 / FT-17 / CI-18**). |
| `tab-size` | ✅ | Non-negative numbers, including fractions, and lengths. Lengths inherit as computed pixels; line layout and intrinsic sizing both use the chosen tab period. |
| Complex scripts | ❌ | Arabic is drawn as isolated letter forms in logical order, and Indic reordering is not done (WPT css-text shaping: 1 of 29 tests match). |
| Bidirectional text | ◐ | `direction` sets alignment and the inline base direction, and every `unicode-bidi` value resolves. Reordering of mixed-direction runs uses FriBidi when the build found it (an optional dependency); otherwise a simplified fallback is used, under which a right-to-left paragraph keeps its runs in left-to-right order. Mirrored brackets are not substituted. The macOS build checked for this document had no FriBidi. Text-range geometry now retains measured advances through reordering, including preserved LF/CRLF, fallback Arabic/Hebrew, tabs and styled runs; retained 1×/2× controls pass. Bitmap ink no longer replaces range advances. Literal HTML CR/CRLF normalizes before tokenization; surviving DOM CR retains CSS space geometry and paint. Separator-created wraps follow the source inline's policy. Complex-script paint, contextual font matching and broader inline wrapping remain separate limits. |
| `writing-mode: vertical-rl`, `vertical-lr`, `sideways-*` | ◐ | Geometry coverage includes parallel/orthogonal block flow, logical margins, fixed-size floats and BFC avoidance. Automatic vertical inline sizing excludes block-axis margins; nested atomic boxes use the source line's axes, and text-based native control metrics and UA padding follow logical axes. Native input-button labels preserve forced lines, share selected/fallback normal metrics, retain explicit zero leading, and publish logical first/last baselines after content centering. Orthogonal buttons export their anonymous content's baseline. Vertical flex containers derive automatic block sizes from line extents, including empty/zero and min/max cases; nested flex preserves the parent's assigned physical width. Native range defaults follow the writing-mode axes; flex natural minima and used cross sizes read current physical control metrics, including zero content sizes. Grid intrinsic range tracks and non-stretch replaced boxes preserve padding and border. Direct text and `<br>` lines whose block extent is independent of soft wrapping share physical flex main/cross intrinsic sizes, including forced columns and zero leading; HTML buttons retain their DOM path. Structured inline contributions remain partial. Horizontal shrink-to-fit parents omit cyclic percentage padding from intrinsic sizing while retaining fixed math terms and borders; final padding uses the containing inline size. Padding math retains its nonnegative used range. Primitive select automatic inline sizes use complete displayed option labels and actual logical CSS box edges; removing authored padding restores its UA default. Native select font-cell sizing and inner padding follow logical axes, including retained font changes. Intrinsic grid contributions and broader theme/baseline fidelity remain partial. Forced button lines from `<br>` and preserved newlines keep separate physical columns and per-line inline alignment after auto sizing, with retained leading, dimensions, RTL and mode changes. Compound table/ruby flow, automatic orthogonal flex-item sizing, font-metric precision, broader control baselines and sideways combinations remain partial. These geometry checks do not qualify glyph paint; see the [writing-mode implementation record](../vibe/impl/Radiant_Impl_Writing_Modes_WPT.md) for the current milestone and raw WPT results. |
| `text-combine-upright` | ◐ | Plain vertical `all` runs share one-em layout/intrinsic units and horizontal glyph/range frames, with width variants, inverse full-width normalization and ignored internal tracking/breaks. Native 1×/2×, SVG and PDF controls pass. Mixed fallback faces, nested/decorated runs and general `digits` recognition remain partial ([writing-mode M64](../vibe/impl/Radiant_Impl_Writing_Modes_WPT.md#m64--compose-usable-horizontal-text-inside-vertical-lines)). |

## 12. Visual Effects

Status is for the raster painter; SVG and PDF output differ as listed in [§17](#17-output-targets). Paint is covered by a pixel-comparison suite against Chrome ([§1](#1-conformance-summary)).

| Feature | Status | Notes |
|---|---|---|
| 2D transforms, `transform-origin` | ✅ | |
| 3D transforms, `perspective`, `perspective-origin`, `transform-style`, `backface-visibility` | ◐ | 4×4 matrices are projected with perspective; intersecting planes have no depth sorting. Hidden backfaces use the accumulated context's inverse-transpose normal in HTML paint and hit testing. Independent preserved child planes can paint while input excludes their hidden ancestor. Existing opacity, overflow, filter, blend, radial-mask and paint-containment state flattens the used context while CSSOM retains the computed keyword. `RenderOutputParity.BackfacesRespectThreeDimensionalContextsInRasterAndSvg` and `test/ui/backface_visibility.json` check raster/SVG, live changes, input and containing blocks. The six PDF face samples match an untransformed PDF reference after rasterization. Unsupported grouping effects, SVG descendant scenes and broader PDF scenes remain open. The draft and Chrome 154 differ on three additional grouping/containing-block checks; see the [implementation record](<../vibe/impl/Radiant_Impl_CSS_Selector_Property_Support (retired).md#p4--make-parsed-only-properties-effective-by-subsystem>). State follows **D5.5.1**. |
| `opacity` | ✅ | |
| `filter` | ◐ | `blur()`, `brightness()`, `contrast()`, `grayscale()`, `hue-rotate()`, `invert()`, `opacity()`, `saturate()`, `sepia()`, `drop-shadow()`, with the limits in [§6.5](#65-transform-filter-easing-and-shape-functions). Functions execute in authored order; `url()` has a native SVG-graph consumer. Glyph blur device-length conversion has 1×/2× references; broader computation, URL/transform/backdrop contexts and exact PDF export parity remain partial (CI-18 / D5.5.1). |
| `backdrop-filter` | ◐ | Same supported functions as `filter`; raster output and SVG/PDF raster fallbacks use the recorded page backdrop. Hidden boxes do not sample the backdrop; visible descendants retain their own effects (RI-149). Vector output flattens this fallback to an opaque image; broader backdrop/stacking fidelity remains open. |
| `mix-blend-mode`, `background-blend-mode` | ◐ | The 11 separable modes (`multiply`, `screen`, `overlay`, `darken`, `lighten`, `color-dodge`, `color-burn`, `hard-light`, `soft-light`, `difference`, `exclusion`). `hue`, `saturation`, `color`, `luminosity` and `plus-lighter` fall back to `normal`. `background-blend-mode` now composites ordered layers against the isolated background color/layer backdrop through the shared plan (**CI-18**). Live component-period controls and actual outputs pass; two preserved 2× PDF edge assertions remain in the ordered-background group. |
| `isolation` | ◐ | `auto`/`isolate` resolve through computed styles; canonical style sharing preserves their distinction, including negative block layers with a containing block outside the isolated ancestor (RI-111, **D9.1.3v2**). Blend-group isolation remains partial. |
| `clip-path` | ◐ | Basic shapes and supported `path()` commands in raster, SVG and PDF output ([§6.5](#65-transform-filter-easing-and-shape-functions)); native inline solid backgrounds use the shared constrained rounded path so oversized pill radii cannot invert outside text fragments (RI-099, `render_inline_rounded_background.test.cjs`); uniform rounded-inset radii are constrained before shape publication so glyph clipping and native hits match vector geometry, including transforms (RI-098, `render_rounded_clip_text.test.cjs`); HTML URL clips and geometry boxes remain unsupported; SVG URL clips use the separate §15 resource path. |
| `clip` (legacy `rect()`) | ❌ | Ignored (verified). |
| `mask`, `mask-image`, `mask-composite` | ◐ | Block and inline boxes use alpha or luminance from independently tiled URL, linear, radial and conic layers. The flattened subtree receives the result of `add`, `subtract`, `intersect` or `exclude`. Standalone SVG and WebP controls cover relative resources, stacking, rotation and reset, with transparent coverage for an unavailable URL. Radial PNG/SVG/PDF effect capture has 30 comparisons at 1×/2×, and [live mutations](../test/ui/css_radial_masks.json) pass 30 assertions. Inline fragments support sliced and cloned masks. Page snapshots retain the composited subtree. Local and external SVG `mask` references use the SVG resolver. Masked groups in SVG and PDF are rasterized (LI-126, RI-041, RI-167, **CI-18 / D5.5.1 / D9.1.2v2**). [Layered mask fixtures](../test/online/render_css_image_masks.test.cjs) |
| `box-shadow` | ✅ | See [§10](#10-backgrounds-and-borders). |
| `z-index`, stacking contexts | ◐ | Empty mask/filter payloads do not create contexts (RI-167). Signed positioned block layers belong to their nearest real context across paragraph/ordinary-block ancestors. Negative layers precede flow content; positive layers follow it. Both retain ancestor clips, containing-block coordinates and reverse hit order. Numeric zero and auto differ. Zero-level relative/sticky and absolute descendants are collected at their real block stacking context across ordinary wrappers, retaining ancestor clips and reverse hit order. Inline effect contexts and custom layouts keep their separate traversal. Computed preserve-3d retains its own context even without a transform list (RI-071 / RI-097; `render_nested_positioned.test.cjs`). Static flex/grid items honor signed and explicit-zero stack levels without changing position; formatting-parent checks preserve ordinary blocks and display:contents ancestry (RI-096, `render_flex_grid_z_index.test.cjs`). Negative inline spans and broader inline-effect/isolation context rules remain partial. |
| `overflow` clipping | ◐ | Bounded hidden-overflow clips retain owning-box coordinates through translation, scale/reflection, rounded and nested geometry in PNG/SVG/PDF at 1x/2x. Forty causal live pixels and 18 transformed plus 36 sharp intersection comparisons pass. Full logical/axis-specific clipping, clip-margin boxes, gradient/image boundaries and broader paged/effect consumers remain unqualified (CI-18). |
| `visibility: hidden` | ◐ | Hidden own paint and ordinary non-table collapse are suppressed in PNG/SVG/PDF; explicitly visible descendants retain paint and pointer targets. Sixty export comparisons and 72 live paint/hit assertions pass at 1x/2x. HTML script/keyboard focus observes live visibility and display ancestry; hiding a focused anchor settles blur/focusout and body fallback. Another 104 focus assertions and 4,096 native reads pass. Ten flat PDF annotation controls omit hidden/inherited-hidden/collapsed own links while preserving visible-descendant links. Table collapse, broader fragment/effect/backface link semantics and independent/paged contexts remain open (CI-18). |
| `outline` | ✅ | |

## 13. Transitions and Animations

Elapsed-load snapshots preserve CSS animation/transition age while pre-load
rAF services host timelines. The selected post-load interval advances those
CSS clocks; authored pauses retain their elapsed age. Focused AST/MIR,
Chromium and native scheduler controls qualify this boundary
([RI-253](<../vibe/Radiant_Issue_Ledger (fixed).md#ri-253>),
**D9.1.3v2 / D10.1.7**).

Retained recascade restores initial opacity before current declarations and
effects apply, including completion of no-fill animations without authored
opacity ([RI-189](<../vibe/Radiant_Issue_Ledger (fixed).md#ri-189>),
**D9.1.3v2 / D10.1.7**). Explicit Web Animation seeks accept the existing
background color shorthand track through the same property normalizer as the
native parser ([JS13-L44](../vibe/jube/JS_Issue_Ledger.md#js13-l44),
**D8.4.4 / D9.5.6v2**). Automatic Web playback remains unqualified.

Time-based animations run on the frame clock of `lambda view`. Size-affecting samples request reflow before native or headless frames paint (`RenderOutputParity.AnimationFrameTicksReflowAnimatedSizes`, `TransitionRetargetRestartAndCancellationReachPaint`). Static `lambda layout` and `lambda render` sample time-based keyframe animations at time 0, including negative delays, paused effects and fill modes (`RenderOutputParity.AnimationShorthandProjectsCascadeAndVariableValues`, `AnimationNamesRetainCaseAndTimingEndpointsPaint`).

| Feature | Status | Notes |
|---|---|---|
| `@keyframes` | ◐ | Last valid supported longhand wins within a stop; invalid or important declarations leave the earlier endpoint eligible, including composition and timing descriptors. Equal offsets cascade in source order, and CSS easing applies within each property interval. Authored math whitespace survives parsing. Up to 64 stops and 32 supported properties per stop; selector lists and broader grammar remain to audit. |
| `animation-name`, `-duration`, `-timing-function`, `-delay`, `-iteration-count`, `-direction`, `-fill-mode`, `-play-state` | ◐ | Comma lists repeat shorter property lists. Fractional/zero iteration counts, paused sampling and live timing updates are tested. Typed s/ms math, variables, signed delays and calculated duration clamping now reach sampling. General effect composition and display-none cancellation remain open. |
| `animation` shorthand | ◐ | Validates and projects the eight CSS Animations 1 components through cascade and variable substitution. Multiple names, longhand priority, quoted/case-sensitive names and live restyling are tested. Typed s/ms math and numeric piecewise `linear()` now share computed state and sampling with transitions; fixed-clock opacity/translateX animation and opacity retarget/removal are covered. Broader motion models remain open. |
| `view-timeline`, `animation-timeline`, `animation-range` and longhands | ◐ | Named view timelines on the target or ancestors use viewport or element scrolling. Axis, insets, attachment ranges, reverse scrolling and size changes have [native coverage](../radiant/test/test_layout_dynamic_gtest.cpp). Anonymous `view()` and `timeline-scope` remain outside this coverage ([RI-122](../vibe/Radiant_Issue_Ledger.md#ri-122), **D10.1.7**). |
| Animatable properties | ◐ | Sampling writes all 32 registry properties: `opacity`, `transform`, text/background colors, six sizing longhands, `aspect-ratio`, discrete `display`, and the four physical sides of border colors/widths, insets, margins and padding. Side geometry, flow neighbors and colors have static/live render coverage; HTML default margins resolve before sampling. CSS and explicit Web effects preserve important longhand/shorthand/logical/all winners through live restyling; transitions retain higher priority. Keyframe lengths, deferred opacity/colors and context-dependent transforms use shared typed resolvers with per-element caches refreshed after style/layout changes. Invalid substitution defaults through inheritance or the initial value; numeric/keyword pairs sample discretely. Length math and easing results clamp after interpolation while signed margins/insets remain legal. Opacity percentages and numeric/percentage math use the same resolver as ordinary declarations and CSSOM; opacity endpoints clamp before interpolation. `em`, `rem`, physical units, percentages, mixed `calc()`, variables and Web Animation seeks have paint coverage. Missing property stops are ignored; neutral/default endpoints and interior stops interpolate through captured underlying values. Compatible transform functions pad with identity, including `none`; translations preserve pixel and reference-box percentage components. Scale/angle math, 3D translation/scale, named/arbitrary-axis rotation, common primitive conversion and planar/spatial matrix sampling have paint coverage. Normalized equal rotation axes preserve numeric turns; different axes use quaternion interpolation. Matching matrix/perspective pairs interpolate locally before later functions. Perspective uses reciprocal-distance interpolation, accepts `none`, and clamps subpixel endpoint distances to 1 px. Compatible rotation prefixes retain their turns before matrix fallback, and damage bounds use the shared visual geometry. Translation calculations retain absolute lengths and unresolved percentages until the sized reference box is available, including nonlinear math and percentage-dependent planar/spatial matrix suffixes; resizing and simultaneous width animation are tested. Sampled trees are reclaimed between ticks. Length composition runs before interpolation. Legacy color interpolation premultiplies alpha. Standalone CSSOM opacity/color reads sample effects before a geometry read; transform reads synchronize geometry and serialize the sampled `matrix()`/`matrix3d()` without transform-origin; the transform fixtures also check transformed client rectangles. Variable/modern RGB colors and authored `currentColor` have paint/CSSOM coverage; explicit Web seeks refresh opacity/color after variable changes and transforms after width/font/variable changes. Intrinsic functions, broader color values and complete color grammar, broader transform expression domains, planar shear/reflection interoperability, near-identity 2D/3D serialization, broader matrix conditioning, projective export, live Web underlying refresh, host-handler computed sampling and wider composition remain open. `filter`, `box-shadow` and `font-size` do not interpolate. |
| Web Animations keyframes | ◐ | `Element.animate()` and `KeyframeEffect` accept multi-property sequence frames and property-indexed scalar/iterable lists for the 32 sampling properties. Chromium-backed tests cover offsets, per-frame easing, getter/iterator order and validation. The background shorthand supplies its color component through the shared parser (RI-128 / LR12-56). `Element.animate()` starts playback on the document timeline, and pause, seek and cancellation share the effect state. Delay, duration, iterations and fill participate in the selected frame, including overlapping effects (JS13-L89, **D9.1.1v4 / D9.5.6v2 / D10.1.7**). Further shorthand, logical and custom properties, alternate timelines, other composition modes, playback-rate control and live underlying refresh remain open. |
| Timing functions | ◐ | See [§6.5](#65-transform-filter-easing-and-shape-functions). |
| Transitions | ◐ | Wired for 30 properties: `opacity`, text/background colors, six sizing longhands, `aspect-ratio`, and all four physical border colors/widths, insets, margins and paddings. Snapshot tracks grow with the property set; 20 concurrent side effects and retargeting after growth are tested. Lists preserve all names, repeat shorter timing lists and use the last matching entry, including `all`. Shorthand/longhand cascade, variables, `none`, computed lists, live geometry/paint and completed-effect release are tested. Transform/discrete targets, calculated times and faster reversal remain open. Of the 10 WPT transition-event tests that are run, 1 passes. |
| Events | ◐ | `animationstart`, `animationiteration`, `animationend`, `animationcancel`, `transitionend`, `transitioncancel`. CSS/SVG timing delivery is queued outside layout through traced timer arguments under **D6.3.3** and **D5.5.1**. Delayed/negative-delay/zero-duration starts, iteration/end elapsed time, cancellation and a layout-changing start handler pass 17 live assertions in `test/ui/css_animation_events.json`. Complete phase changes, `transitionrun` and `transitionstart` remain open. |
| SVG SMIL animation | ◐ | Live document-time animation and timeline controls; see [§15](#15-svg) for the supported classes and timing limits. |
| SVG CSS paint animation and transitions | ◐ | `fill`, `stroke`, `fill-opacity`, `stroke-opacity`, `stroke-width` and `stroke-dashoffset` sample through the shared SVG presentation adapter. Colors, scalars and compatible lengths reach paint, computed reads and hit geometry; live retargeting, priority/inheritance, pause/resume and removal are covered. Paint-server/`none` and dash-list interpolation, geometry animation, additive CSS/SMIL composition and CSS effects inside use-instance trees remain outside this increment. Isolated SVG image documents use their own cascade and image clock for existing CSS effects; focused opacity, variable percentage, midpoint, delay, pause and pixel-transform controls cover raster and selected SVG export. CSS background image clocks start during committed layout before the selected interval advances. This does not qualify arbitrary font-relative effects, all CSS properties, or PDF export. |
| Animated GIF | ◐ | GIF plays in `lambda view` and explicit timed captures. Finite playback holds the final frame. |

Opacity math accepts numbers or percentages; adding them together is invalid under [CSS Values 4 §5.6](https://www.w3.org/TR/css-values-4/#mixed-percentages). Out-of-range opacity keyframes follow computed-value clamping in [CSS Color 4 §3.3](https://www.w3.org/TR/css-color-4/#transparency); Chromium currently clamps those keyframe samples differently ([CSSWG issue 3340](https://github.com/w3c/csswg-drafts/issues/3340)). Chromium also switches the tested percentage-math keyframes discretely while Radiant interpolates their computed numbers. These differences remain recorded separately from the six passing original scalar/color browser comparisons.

## 14. Interaction

`lambda view` is a browsing shell around the same engine: platform input goes through one event funnel, interaction state (hover, focus, selection, scroll) lives on the document, and page scripts and the `dom` package respond to events. Everything in this section applies to `lambda view` and `lambda edit` only.

| Feature | Status | Notes |
|---|---|---|
| Documents and navigation | ◐ | Local files in every supported format and http(s) URLs; links; back and forward through a history of up to 100 entries; fragment navigation, which drives `:target`. One document per window, with no tabs. Top-level SVG and image documents have no zoom or pan. |
| Mouse, keyboard, wheel, drag and drop, context menu | ✅ | The context menu has five fixed items. |
| Focus | ✅ | Tab order follows `tabindex`, plus `autofocus`; `:focus-visible` follows keyboard focus. Focus behaviour is written in Lambda in the `dom` package ([Lambda_Packages.md §10.3](Lambda_Packages.md#103-dom--browser-behaviour-for-html)). |
| Interaction pseudo-classes | ✅ | `:hover`, `:active`, `:focus`, `:focus-within`, `:focus-visible`, `:target`, `:checked`, `:valid`/`:invalid` and `:placeholder-shown` restyle live; see [§3](#3-css-selectors). |
| Scrolling | ◐ | Mouse wheel and scrollbar dragging, overlay scrollbars (shown on hover or drag for `overflow: auto`, always for `scroll`), `scrollbar-gutter`, and sticky positioning that follows the scroll. `scroll-snap-type`/`scroll-snap-align` affect wheel and programmatic scroll positions in live view; `overscroll-behavior` controls wheel and native Arrow/Page/Space chaining on each axis. Horizontal-writing, one-axis mandatory snap panes retain a validated selected target through committed relayout, removal and eligibility changes (`scroll_snap_relayout`); paired/vertical-writing resnap and touch chaining remain unqualified. `scroll-behavior: smooth` animates CSSOM scroll writes and `scrollIntoView()` in live panes and the viewport; anchor navigation also follows the root smooth scrolling value. Fixed containing-block sizing and percentage math have bounded viewport/transformed-ancestor coverage; broader fixed scrolling and fragmentation remain partial. |
| `contenteditable` (rich and `plaintext-only`) | ✅ | Radiant fires `beforeinput` and the `dom` package performs the edit, per ruling D10.2.1 in [Lambda_Formal_Design.md](Lambda_Formal_Design.md): editing policy belongs to the Lambda DOM behaviour package, not to native code. 50+ `inputType`s; WPT input-events: 20 files pass. |
| Form text controls | ✅ | Native caret, selection, undo and IME; see [§2](#2-html). |
| Text selection, `Selection` and `Range` | ◐ | Native selection and live range/selection behavior have UI coverage, including drag and scroll-edge selection. HTML/SVG `createContextualFragment()` contexts and script insertion have focused AST/MIR/Chromium coverage (JS13-L53). XML fragment parsing is unsupported. Word/sentence movement in `Selection.modify()` remains approximate; complete browser Range/Selection conformance is not claimed. |
| Clipboard | ◐ | An in-memory clipboard plus plain text through the OS; no rich (HTML) OS clipboard. |
| IME | ◐ | macOS and Windows; no reconversion and no clause underlines. |
| `cursor` | ◐ | Native image cursors accept raster or SVG `url()` alternatives with optional hotspot coordinates and a keyword fallback; the OS pointer follows mouse movement without a painted overlay. Text, pointer, crosshair, column/row and horizontal/vertical resize shapes are shown. GLFW 3.4 also supplies diagonal resize and move shapes; grab/grabbing use its hand cursor. Other predefined shapes remain unsupported. |
| `lambda edit` | ✅ | Rich-text editing for Markdown and HTML and a drawing editor for SVG, built as Lambda packages on the DOM layer; see [Lambda_Doc_Pipeline.md §3.6](Lambda_Doc_Pipeline.md#36-edit). |

`lambda view --paged` opens the separate print-preview mode described in [§17.1](#171-paged-preview-and-export). It scrolls arranged physical pages and repaints on window/DPR changes; it does not forward page clicks, form input or editing to the source DOM.

## 15. SVG

Radiant parses and paints SVG itself, whichever way it arrives: inline `<svg>` in HTML, a standalone `.svg` file given to `lambda render` or `lambda view`, `<img src="x.svg">`, CSS `url(x.svg)`, `data:` SVG URIs, SVG `<image href="x.svg">`, and external `<use href="f.svg#id">`. ThorVG is the rasterizer underneath; its own SVG loader is not used. SVG *output* is covered in [§17](#17-output-targets).

**Parsing policy (2026-10-18):** SVG embedded in HTML follows browser-standard
HTML5 foreign-content parsing (**D10.1.5**). External SVG uses that same parser
and Mark element model (**D10.1.5**), including HTML name adjustments, namespace
rules and HTML integration points. XML-only prefix bindings and self-closing
XHTML syntax therefore follow the same behavior as inline HTML SVG. This is
Lambda's external-SVG admission profile; explicit XML/XHTML documents retain
their XML syntax (**D10.1.4**). See the
[shared-parser record](../vibe/impl/Radiant_Impl_SVG_Support.md#12-shared-svg-parser-implementation-record).

**2026-10-18 enhancement:** interactive icons and diagrams now have individual
2D transforms, CSS fill/stroke effects, component-transfer filters and CSS
rect/circle/ellipse geometry. Paint, DOM geometry and pointer targeting share
the resolved state. Current-DOM saves preserve edits; selected virtual-frame
saves retain sampled state when reopened (**D10.1.6–D10.1.7**). The
[enhancement record](../vibe/impl/Radiant_Impl_SVG_Support.md#14-outstanding-work-follow-up)
records acceptance and remaining resource/platform limits. Earlier text,
paint-server, clip/mask, marker, filter, embedded-HTML and SMIL work is recorded
in the [SVG closeout](../vibe/impl/Lambda_Impl_SVG_Support.md#716-p12-remaining-timing-instance-dom-and-final-closeout).
Retained source/sample ownership follows **D5.2.5/D5.5.1**,
“pin, gen-check, copy-as-value.”

### 15.1 Elements

| Element | Status | Notes |
|---|---|---|
| SVG namespace identity | ✅ | XML/XHTML-hosted SVG and FO instream graphics retain expanded namespace/local-name identity, including geometry/text dispatch and namespaced references. Inline HTML and external SVG use HTML namespace assignment under **D10.1.5–D10.1.5**. Actual foreign-namespace elements are excluded; native namespace controls pass. |
| `<svg>`, nested `<svg>` | ✅ | `viewBox` and `preserveAspectRatio` (alignment, `meet`, `slice`, `none`). Default size 300 × 150; with only a `viewBox` it fills the container width at the viewBox ratio. Root and nested overflow follow authored CSS/presentation values; visible ink can extend beyond the viewport, while hidden overflow clips in viewport space. |
| `<g>` | ✅ | Group opacity composites overlapping shapes once, with or without a root `viewBox`, including nested groups and a nonzero viewBox origin. |
| `<path>` | ✅ | All commands (`M L H V C S Q T A Z`, absolute and relative), arcs included. Invalid data retains complete preceding segments; incomplete parameter sets are not emitted. |
| `<rect>` | ✅ | Either omitted radius uses the other radius; used radii are clamped to half the corresponding dimension. An explicit zero radius gives square corners. |
| `<circle>`, `<ellipse>`, `<polygon>`, `<polyline>` | ✅ | |
| `<line>` | ✅ | The default stroke is `none`; explicit, inherited and inline CSS strokes use normal paint resolution. |
| `<text>`, `<tspan>` | ◐ | Addressable-character `x`/`y`/`dx`/`dy` lists, repeated `rotate`, `text-anchor`, inherited font family/size/weight/style, fill/stroke and inherited paint opacity, text/tspan compositing, spacing, baseline alignment/shift, decorations, nested `textLength`/`lengthAdjust`, `xml:space`, and character-cell targeting. Glyph outlines and bitmap coverage share paint geometry. Gradient/pattern text paint and complete clip/mask/filter boundaries are implemented; general shaping retains the font engine limitations. Specification fixtures record Chromium 143 differences in supplementary-character lists, nested length calibration and SVG 2 decoration styles/colors. |
| `<textPath>` | ✅ | Local/external paths and SVG2 basic-shape/inline references, calibrated offsets, anchoring, side, align/stretch, closed contours, nested positioning/textLength, decoration and character-cell hits. Specification references identify Chromium gaps and live reference-mutation differences. |
| `<a>` | ✅ | Uses the shared group transform/paint/font state; transformed children retain link click bubbling. |
| `<use>`, `<symbol>`, `<defs>` | ✅ | `href` and `xlink:href`, `x`/`y`, the symbol's `viewBox` and `preserveAspectRatio`, external `file.svg#id`, a cycle guard, nesting up to 16 levels. |
| `<image>` | ✅ | Shared PNG/JPEG/GIF/WebP/SVG and data-URI resources; document-relative URLs, x/y, all aspect alignments, meet/slice/none, transformed clipping and opacity. GIF frames invalidate recorded paint. Referenced SVG images isolate styles and block external file references; standalone SVG has a live document DOM. |
| `<switch>` | ✅ | First eligible child, conditional language/extension checks, no-match behavior and live mutation. |
| `<foreignObject>` | ✅ | Transformed/clipped HTML layout, paint, input and mutation. Prefixed XHTML names are preserved in XML/XHTML hosts; external SVG follows HTML parsing under **D10.1.5**. SVG images use isolated styles and secure image restrictions. |
| `<style>` inside SVG | ✅ | Uses the shared CSS parser, selector matcher and cascade, including lists, combinators, specificity and `!important`; external image documents retain isolated styles. |
| `<title>`, `<desc>` | ✅ | Not painted, as in browsers; no tooltip. |
| `<linearGradient>`, `<radialGradient>` | ✅ | See the paint-server table below. |
| `<pattern>` | ✅ | Tile/content units, x/y/width/height, affine transforms, viewBox/PAR and local/external href templates. Tiles are clipped and sampled once for fill/stroke; tiny periods have bounded traversal. |
| `<clipPath>` | ✅ | Child contour unions, transforms, object-bounding-box/user units, CSS references, nonzero/even-odd rules and shared clipped pointer geometry. |
| `<mask>` | ✅ | Ordinary shape/text/image/paint-server mask content, alpha/luminance and color-space conversion; shared source capture and final compositing. Missing/circular masks are transparent. |
| `<marker>` | ✅ | Start/mid/end on paths, lines, polylines and polygons, including closed/degenerate segment tangents; orientation, reference points, units, viewBox/aspect fitting, overflow and context paint. |
| `<filter>` | ◐ | Named multi-primitive graphs on shapes, groups, text, images, use and viewports; standard paint/backdrop inputs, primitive/filter regions, bounding-box/user units, color spaces and bounded execution. The 16 implemented primitives are listed below; convolution remains unsupported. |
| `feGaussianBlur`, `feDropShadow`, `feOffset`, `feMerge`, `feColorMatrix`, `feFlood` | ✅ | Anisotropic blur and edge extension; complete chains and named intermediate results. Wide Gaussian kernels use the Filter Effects three-box method with original-input extension and line-sized scratch; small kernels retain exact convolution. Work and memory remain bounded (RI-085; D5.5.1 / D9.1.1v4 / D9.1.3v2). |
| `feBlend`, `feComposite`, `feMorphology` | ✅ | 16 blend modes, seven composite operators, arithmetic coefficients and axis-separated erosion/dilation. |
| `feTurbulence`, `feDisplacementMap`, `feImage`, `feTile` | ✅ | Deterministic stitched noise, selected-channel bilinear displacement, local/external images and fragments, and fractional repeat periods. |
| `feDiffuseLighting`, `feSpecularLighting` | ✅ | Distant/point/spot children, Sobel boundaries, cone edges and premultiplied output. |
| `feComponentTransfer`, `feFuncR/G/B/A` | ◐ | Identity/table/discrete/linear/gamma operate on straight color channels, then clamp and repremultiply with the remapped alpha; sRGB and linearRGB are covered. Last function per channel wins; omitted/empty functions are identity. Inline and SVG-image output, parameter edits and a named color-matrix → blur → composite → transfer chain on a group containing text and an image are verified. Tables are program-owned and capped at 4,096 values per channel. Animated transfer parameters and new filter DOM interfaces are outside this increment. |
| `feConvolveMatrix` | ❌ | Outside this increment; unavailable primitives reject the graph with a diagnostic. |
| SMIL animation (`<animate>`, `<animateTransform>`, `<set>`) | ◐ | Document clocks, pause/seek, begin/end/restart, repeats, freeze/remove, event/syncbase timing, keyTimes/keySplines, discrete/linear/paced/spline, additive/accumulate. Numeric, integer, length/list, color/paint, matching path/point lists, discrete attributes and translate/scale/rotate/skew transforms are implemented on rendered targets. Resource caches follow samples; external use follows its host clock and SVG images run in isolated mode. Access-key/wallclock timing, isolated local/external/nested use events, ID-qualified broadcasts and animation DOM queries/TimeEvents are implemented. Expired intervals before parent zero are excluded. Initial CLI paint and selected virtual-frame saves are distinguished in [§17](#17-output-targets). Motion/discard and general SVG DOM expansion remain outside the inventory; animation does not add unavailable filter/text capabilities. [Class inventory and closeout](../vibe/impl/Lambda_Impl_SVG_Support.md#716-p12-remaining-timing-instance-dom-and-final-closeout). |

### 15.2 Attributes, styling and paint servers

| Feature | Status | Notes |
|---|---|---|
| `transform` attribute | ✅ | Attribute transforms and authored CSS transforms with CSS precedence, transform origins, and view/fill reference boxes; paint and geometric hit testing share decoding. |
| Individual CSS `translate`, `rotate`, `scale` | ◐ | Static 2D properties compose before the transform list on SVG shapes, groups and local-use descendants. Paint, DOM matrices/bounds and pointer targeting agree after live edits, including percentage reference boxes (`svg_individual_transforms`). SVG 3D/perspective, individual-property animation, broader resource contexts and new stroke-box accuracy are outside this increment. |
| Colours | ✅ | Hex, `rgb()`/`rgba()` including percentages, `hsl()`/`hsla()` with number/degree/radian/gradian/turn hues, and CSS named colours including `rebeccapurple`. SVG uses the shared CSS color parser. |
| `currentColor` | ✅ | Inherited paint resolves against each receiving element's CSS/presentation `color`, including live computed-style reads. |
| `context-fill`, `context-stroke` | ✅ | Use and marker instances retain source paint, geometry bounds, coordinates and document/base. No context produces no paint. |
| `fill="url(#gradient)"` | ✅ | Inherited typed paints apply to basic/curved shapes and text using tight geometry bounds; text glyphs share the complete text paint domain. |
| `stroke="url(#gradient)"` | ✅ | Gradient strokes share caps, joins, dashes and paint opacity with solid strokes. |
| `gradientUnits` | ✅ | |
| `gradientTransform`, `spreadMethod`, gradient `href` templates, `fx`/`fy`/`fr` | ✅ | Affine transforms, pad/repeat/reflect, local/external templates with cycles, styled stops and two-circle radial cones. Lambda-side raster lowering covers ThorVG focal-circle limitations. |
| `stop-color`, `stop-opacity` | ✅ | Presentation attributes and authored CSS, including inherited `currentColor` and percentage stop opacity. |
| `fill-rule` | ✅ | |
| `clip-rule` | ✅ | Nonzero/even-odd child contours inside shared clipping. |
| `opacity`, `fill-opacity`, `stroke-opacity` | ✅ | Shapes, containers, text and referenced content share source capture, filter, clip/mask and final opacity ordering. |
| `stroke-width`, `stroke-linecap`, `stroke-linejoin`, `stroke-dashoffset` | ✅ | Stroke width validates nonnegative authored numbers/lengths/percentages and typed math; number-only calculations reach paint, and negative computed widths clamp. |
| `stroke-dasharray` | ✅ | Preserves zero-length round-cap dots, repeats odd lists, treats all-zero/invalid negative lists as solid, and resolves percentages against the viewport diagonal. |
| Registered SVG reference and keyword CSS | ◐ | Eight marker, vector-effect, interpolation and anchor names share defaults, inheritance, grammar, cascade and generated CSSOM accessors. `test/ui/cssom_svg_references.json` checks 64 browser-matched values, shorthand/member priority and removal, pending variables, live stroke hits and a positioned SVG matrix. `marker` has three longhands and no presentation-attribute form. PNG/SVG/PDF comparisons verify markers, affine non-scaling strokes, text anchoring, mask luminance and filter color space. Native snapshots follow **D5.5.1** and IDs follow **D5.6.1**; SVG matrix construction stays rooted under **D6.3.3**. General shorthand serialization, effect sampling, use-instance inheritance, gradient/compositing interpolation and broader vector/text behavior remain open. |
| Registered SVG presentation CSS | ◐ | Fifteen additional opacity, stroke, winding/order and gradient/filter color properties now share registered grammar, cascade and full-length computed getters with SVG painting. `test/ui/cssom_svg_properties.json` checks 55 values against Chromium; `RenderOutputParity.SvgPresentationMathKeywordsAndInheritedLengthsReachPaint` checks visible output. Math and inherited font-relative dashes reach PNG/SVG/PDF consumers. Native output follows **D5.5.1**; appended property names retain existing **D5.6.1** identities. The six selected fill/stroke color, opacity, width and dash-offset properties now sample CSS keyframes/transitions through the shared SVG presentation adapter (`svg_css_motion`, `svg_css_transition`). Additional joins, paint-server/discrete interpolation, geometry animation and complete serialization remain open. |
| `stroke-miterlimit`, `paint-order` | ✅ | Acute miter cutoffs and every fill/stroke/marker permutation; paint and pointer geometry share stroke facts. |
| `vector-effect` | ◐ | `none` and affine `non-scaling-stroke`. SVG2's at-risk `non-scaling-size`, `non-rotation`, `fixed-position`, combined effects and explicit `viewport`/`screen` selectors remain unsupported ([§8.13](https://www.w3.org/TR/SVG2/coords.html#VectorEffects)). |
| `text-anchor` | ✅ | |
| Presentation attributes vs CSS | ✅ | Shared author cascade, including inline importance and selector-list specificity; presentation attributes have specificity zero. Invalid paint declarations preserve earlier valid declarations. |
| **Page stylesheets reaching SVG content** | ✅ | Host selectors style inline SVG descendants. Host class/style changes and stylesheet text replacement invalidate retained SVG paint; external image documents remain isolated. |
| Computed `fill`, `stroke`, `stroke-width` | ◐ | Shared CSS/presentation cascade, inheritance, invalid-substitution fallback, currentColor, absolute/font-relative lengths, percentages, math, URL fallback colors and complete strings are verified by `test/ui/cssom_svg_paint.json` (36 checks). Paint and CSSOM share stylesheet/import URL bases; local fragments and empty URLs remain literal. Caller-owned output follows **D5.5.1**, with existing generated names under **D5.6.1**. Selected CSS fill/stroke effects now reach these getters and paint; pseudo values and broader SVG CSSOM remain open. |
| CSS shape geometry | ◐ | `rect`: x/y/width/height/rx/ry; `circle`: cx/cy/r; `ellipse`: cx/cy/rx/ry. Applicable CSS overrides attributes; unitless numbers, px, percentages, em/rem, linear length-percentage math, variables, CSS-wide defaults and auto radii reach shared paint/bounds/hits and object-bounding-box gradients/clips. Live variable/font edits, invalid substitution and attribute restoration after CSS removal are covered. Initial and edited PNG/SVG/PDF match literal-attribute references at 1×/2× with caches off/eager. Other element contexts, CSS path data and geometry animation remain outside this increment. |
| Current SVG DOM source save | ✅ | **D10.1.6:** shared namespace-aware serialization preserves current elements, text, attributes, styles and references, including edits. Standalone SVG-to-SVG saves retain authored dimensions and animation declarations; ordinary `XMLSerializer` also serializes the current DOM. General HTML-page SVG/PDF retains paint export. |
| Selected virtual-frame SVG snapshot | ◐ | **D10.1.7:** targeted interactive SVG saves project the selected CSS/SMIL frame and disable animation/script drivers in the output without mutating live DOM/time. Repeated fixed-frame files are byte-identical. Reopened-frame controls include independent local/file-backed use instances with rewritten IDs/references, sibling filter resources and an embedded frozen SVG image. Nested resource closure, SVG images inside use templates and complete host inheritance remain unqualified. See [§17](#17-output-targets) for capture usage. |
| Font properties on `<g>` | ✅ | Presentation attributes and shared CSS inherit family, size, weight and slant into descendant text. |
| `display="none"` | ✅ | |
| `visibility` | ◐ | Inherited hidden content retains geometry; explicit visible descendants paint and receive pointer targets, including programmatically scrolled hidden panes. Hidden/collapsed ordinary text retains advances. Qualified PNG/SVG/PDF and causal live controls cover the bounded paint/hit behavior; flat hidden-link annotations have bounded PDF tests; table collapse and broader fragment/effect/backface/focus contexts remain open. |
| Units | ◐ | `px`, `pt`, `pc`, `mm`, `cm`, `in`. Shape geometry, transforms and stroke/dash values resolve `em`/`ex` from computed font metrics and `%` from the viewport axis/diagonal. Positioned text and resource-specific consumers use shared viewport/font bases, including declaration-font filter regions. Newer CSS units and general CSS expression limits remain those in §6. |

## 16. Image Formats

Late image downloads within the existing snapshot resource window publish
their native image state, load/error events and decode promises before export.
The retained document's selected virtual clock stays fixed (**D6.4.1 /
D10.1.7**; RI-187, `render_late_resources.test.cjs`). Downloads beyond that
bounded window can still remain absent.

Raster images use the shared image codecs (`lib/image.h`). Radiant renders SVG, including frames generated by `lambda.image.lottie` (D9.3.4).

| Format | `<img>`, CSS images | Notes |
|---|---|---|
| PNG | ✅ | Including `data:` URIs. |
| JPEG | ✅ | EXIF orientation is ◐: for orientations 5–8 the box is swapped but the pixels are not rotated, so the image is stretched. |
| GIF | ✅ | Animated in `lambda view`; timed exports sample frame delays and repeat counts, including final-frame retention (**D9.1.3v2 / D10.1.7**, RI-185). |
| SVG | ✅ | See [§15](#15-svg). |
| WebP | ✅ | Shared static and animated initial-frame decoder for files and data URIs, including SVG images. The first animated subframe retains canvas offsets and alpha; limits and strict-thumbnail refusal have focused native controls (LI-030, D5.5.1 / D10.1.7). Maple's title now renders. Playback and later-frame selection remain unsupported. |
| AVIF | ❌ | D10.1.13 excludes AVIF from core decoding. A typed AVIF source in `<picture>` is skipped. |
| BMP, TIFF, ICO | ✅ | Representative files render in `<img>` and CSS backgrounds; `<img>` also supports data URLs. Decoder limits apply, including no 12-bit JPEG-compressed TIFF. |
| Lottie JSON | ◐ | The [Lambda package](Lambda_Image.md#lottie-json-animation) supplies static SVG and a live player. No automatic `<img>` handling or ZIP-based `.lottie` support. |
| Remote `http(s)` images | ◐ | Snapshot discovery uses the bounded asynchronous loader, including a local HTML document's first remote image or video poster (RI-181), and first selected CSS background, variable or pseudo-element URL (RI-182). Cached SVG natural/explicit/max/contain sizing has focused native export controls; remote CSS/base/template discovery has HTTP controls. Markup `fetchpriority` on images, links and scripts adjusts the existing scheduler default (RI-180); passive decoding preserves low hints. Complete loading-policy and IDL reflection coverage is not claimed. |

| Image feature | Status | Notes |
|---|---|---|
| `width`/`height` attributes, intrinsic size, CSS `aspect-ratio` | ✅ | The intrinsic auto-height contribution uses the natural ratio and a definite CSS viewport width (**D9.1.3v2 / D5.5.1**). [RI-257](<../vibe/Radiant_Issue_Ledger (fixed).md#ri-257>). |
| `object-fit`, `object-position` | ✅ | Raster output and raster/SVG image placement in SVG/PDF export share the fitted image rectangle. Complete overflow/cropping fidelity still depends on the target clipping path. |
| `object-view-box`, `image-orientation` | ✅ | Resolved and laid out (WPT CSS Images suite). |
| `image-rendering` | ◐ | Raster `<img>` and background images support nearest sampling for `crisp-edges`/`optimizeSpeed`, and integer nearest scaling followed by smoothing for `pixelated`. Computed keyword/default/inheritance/pseudo/substitution reads and live edits are tested. URL markers use their originating item’s sampling policy; nearest/integer-pixelated markers, affine crisp scaling and retained filters match independent literal PNG references at both densities. Affine pixelated device footprints also have literal PNG controls for flips, quarter turns, anisotropic scaling and retained effects. Projective footprints, noninteger browser filtering/marker scaling, extreme geometry and border/generated/vector/paged consumers remain partial. |
| `srcset`, `sizes` | ◐ | Shared loader/browsing/paged selection handles `x`/`w` descriptors, data-URL commas, invalid candidates, density-corrected intrinsic sizes and media-conditioned source lengths/math. It chooses the smallest sufficient density or largest fallback, with source-order ties; `src` supplies a 1× fallback where applicable. Eager `sizes="auto"` falls through to later sizes or 100vw; rendered lazy auto sizing remains open. |
| `<picture>` | ◐ | Preceding `<source>` elements are considered in order using `media`, supported MIME `type`, `srcset` and `sizes`, before the `<img>` fallback. Rendered lazy `sizes="auto"` remains open. |
| Broken image and `alt` text | ◐ | Ordinary broken inline images can paint their alternative text. Authored display and sizing affect whether the fallback paints as text or retains the replaced image box. Ownership follows **D9.1.1v4 / D5.5.1**. |

## 17. Output Targets

`lambda render` lowers shared paint operations to raster, SVG or PDF. PNG/JPEG use the window's raster painter; vector exports preserve supported geometry and use raster fallbacks for selected effects. The table below describes **flat HTML export**; explicit paged output has separate page geometry and preview behavior in [§17.1](#171-paged-preview-and-export). Inline SVG and retained native glyph runs can have better vector fidelity than general HTML paint.

| Feature | PNG / JPEG | SVG | PDF |
|---|---|---|---|
| Text | ✅ glyphs from Lambda's font engine | ◐ plain resolved HTML text uses selected-font outlines and accessible titles, preserving local/document fonts without viewer substitution; effect fallback retains glyph runs. Unavailable-outline text can still emit live `<text>`; decorated/shadowed text shares selected-font geometry; outlined text is not searchable/selectable | ◐ font outlines from Lambda's font engine, including Unicode glyphs; no built-in-font-only restriction. Outlined text is not searchable/selectable, and shaping/decorations retain separate limits |
| Colours, borders, `border-radius` | ✅ | ◐ `dashed` and `dotted` borders drawn solid | ◐ `dashed` and `dotted` borders drawn solid |
| Linear and radial gradients | ✅ | ◐ native gradients, but a CSS radial gradient's radius is always half the smaller side | ◐ rasterized at 1 px per CSS pixel; same radius caveat |
| Conic gradients | ✅ | ❌ dropped | ❌ dropped |
| `box-shadow`, `filter`, blend modes | ✅ | ◐ embedded PNG at 1× | ◐ embedded raster at 1× |
| `backdrop-filter` | ✅ | ◐ embedded raster fallback composited with the recorded backdrop | ◐ embedded raster fallback composited with the recorded backdrop |
| `opacity` | ✅ | ✅ group opacity | ◐ the current Lambda PDF exporter preserves the tested simple isolated alpha through an image/soft mask (**S2.6.6v3**). Former native-writer transparency-Form, ink-tracking and lifetime qualifications no longer apply; retained overlap, overflow and broader PDF effect cases require requalification. |
| CSS `clip-path` | ◐ supported shapes | ◐ supported shapes | ◐ supported shapes |
| 2D transforms | ✅ | ✅ | ✅ |
| 3D transforms, `perspective` | ✅ | ◐ projected matrices with a constant positive homogeneous divisor retain their scale; coordinate-dependent perspective is dropped | ◐ same; the constant-divisor case has PDF pixel coverage |
| `<img>` (raster) | ✅ | ◐ shared fitted placement; retains file/data URLs rather than embedding every external image. Decoded images without URLs can embed PNG data | ✅ embedded pixels with shared fitted placement; full crop fidelity retains clipping limits |
| `<img>` (SVG) | ✅ | ✅ resolved paint with embedded resources and shared object-fit/object-position placement | ✅ shared SVG paint; native opaque paths or transparent raster fallback at the requested density |
| CSS `background-image` | ◐ one selected image layer | ◐ common image tile plan, natural/selected-density sizing and owned clips; file URLs may remain external | ◐ embedded selected pixels through the common image tile plan and owned clips |
| Inline `<svg>` | ✅ | ✅ resolved viewport, CSS, sampled animation and resources; paths/gradients stay vector, unsupported paint embeds transparent PNGs; text outlines retain accessible titles and semantic metadata | ✅ resolved SVG paint, with native opaque paths and transparent density-aware fallback for other operations |
| Hyperlinks | n/a | ❌ | ◐ external and internal link annotations from HTML anchors; no outlines |
| Pages | one canvas | one canvas | ◐ flat export is one page: active `@page` paper/margins at 72 pt/in, otherwise content-sized. Print media applies. `--paged` exports physical sheets separately (§17.1). |
| Page background | root/body canvas paint, with white fallback | same canvas resolution | same canvas resolution |
| Size when no `-vw`/`-vh` is given | PNG: laid out at 1200 px wide, canvas fits the content plus 50 px. **JPEG: a fixed 1200 × 800 crop** | laid out at 1200 px, canvas fits the content plus 50 px | laid out at 800 px, page fits the content plus 50 px |
| `-s` / `--scale`; `--pixel-ratio` | ✅ output density and explicit device scale multiply raster dimensions | ✅ output density scales physical dimensions; explicit device scale reaches asset selection while logical geometry stays in CSS pixels | ✅ output density scales the page; explicit device scale reaches asset selection while logical geometry stays in CSS pixels |
| Colour management | PNG: RGBA without colour-space chunks; JPEG: quality 85, no ICC profile | — | DeviceRGB, no ICC profile |

`lambda render drawing.svg -o saved.svg` saves the current standalone SVG DOM
under **D10.1.6**, preserving authored dimensions, text, styles, references and
animation declarations. Interactive saves include DOM edits. Page fitting and
`--scale` in the table apply to rendered-page output.

For a stable animated snapshot, advance the existing virtual timer and capture
the selected SVG root after that frame settles (**D10.1.7**). For example, the
event/virtual-timer input can capture an inline root at 1,000 ms:

```json
[
  {"type":"advance_time","ms":1000,"steps":10},
  {"type":"render","target":{"selector":"#drawing"},"file":"temp/frame.svg"}
]
```

The snapshot projects sampled CSS/SMIL values and disables animation/script
drivers in the output, so reopening it retains that frame. Capture leaves the
live DOM and virtual time unchanged; advancing the timer afterward continues
the animation. Supported local/file-backed use instances retain independent
sampled states and rewritten resource references; local SVG image imports embed
frozen SVG markup. Nested resource closure, images inside use templates and
complete use-host inheritance remain unqualified. Ordinary
`XMLSerializer.serializeToString(svg)` preserves current DOM markup without
freezing animation. Wall-clock animation capture is outside the requirement.
The [enhancement follow-up](../vibe/impl/Radiant_Impl_SVG_Support.md#14-outstanding-work-follow-up)
records the tested snapshot contexts.

Live render events can also export the settled current document to PDF through
the existing Lambda PDF exporter (**S2.6.6v3**), preserving edits and frame state.
HTML-page SVG capture carries the requested density in its outer dimensions
while retaining CSS-unit viewBox coordinates.

For multipage reports within the supported formatting profile, use `--paged` PDF export. PDF glyph outlines retain the selected font's appearance without requiring that font on the reader's machine, but do not provide searchable text. Raster fallbacks and layout/shaping gaps still affect fidelity.

**SVG verification, macOS 2026-10-18:**

- `test/svg/test_svg_export.cjs` (`make test-svg-export`) passes all **162
  SVG-fixture format checks** across PNG/SVG/PDF at 1×/2×. Coverage includes
  relocated XML-valid SVG, unique resource IDs, embedded images/fonts, clips,
  overflow, paint servers, effects, embedded HTML and PDF pixels. The combined
  runner passes 178/180 checks; `css_containment_boxes` PDF at both densities
  retains the same failures observed with the intake binary.
- Initial and live edited rect/circle/ellipse CSS geometry matches independently
  authored literal-attribute references byte-for-byte in all three formats,
  at both densities with caches off/eager: 24 actual/reference format pairs.
- Six focused DOM/frame/filter/geometry fixtures pass 24 density/cache runs and
  224 assertions in each of AST and MIR. Reopened imported-frame snapshots pass
  20 Chromium pixel checks plus unique-ID, resolved-reference and inactive-driver
  checks. Fixed-frame repeat files are byte-identical.
- Five full CLI fixtures pass the supported ASan profile, including imported
  frame export/reopen and live edited PDF capture. Seventeen memory-context and
  seven factory unit tests also pass with ASan after the dependency-order teardown
  fix (**D5.2.1**). Leak detection is disabled for the CLI checks; tracked leaks
  remain, so this is scoped lifetime evidence.

SVG text and local/embedded font paint fixtures retain vector outlines in SVG
and PDF; DOM source saves retain their text nodes. Linux/Windows export runtime
smoke remains pending, and required aggregate qualification is still failed.
The [follow-up receipt](../vibe/impl/Radiant_Impl_SVG_Support.md#14-outstanding-work-follow-up)
records the separate batch results and remaining owners. Recording snapshots
follow **D5.5.1**'s “pin, gen-check, copy-as-value” seam.

Ordinary CLI paint exports sample document time zero, including active negative
intervals; intervals already ended before zero do not contribute. No CLI
sample-time option is exposed. Selected virtual-frame capture uses the event
route above, while ordinary SVG source save preserves animation declarations.

### 17.1 Paged Preview and Export

```bash
lambda render report.html --paged -o report.pdf
lambda render report.fo --paged --page-grid 2x2 --page-padding 8 -o preview.png
lambda render report.rpd --paged --thumbnail-page 3 -s 2 -o page-3.png
lambda render source.pdf --paged --import-pages 1,3-5 -o selected.pdf
lambda view report.html --paged --book
```

Lambda scripts can use the same physical-page controls through
`radiant.export_document`:

```lambda
import radiant
pn main() {
    let html = input("report.html", 'text')^;
    radiant.export_document(html, "selected.pdf",
        {format:"pdf", pagination:true, pages:"none", export_pages:"2,4-6"})
}
```

`pages` filters PNG/JPEG/SVG preview pages; it never filters PDF output.
`export_pages` independently selects PDF sheets. Both accept `all`, `none`, or
one-based physical indexes and inclusive ranges; duplicates merge in source
order. `thumbnail_page:2` exports the original second sheet to PNG/JPEG/SVG,
independently of `pages`, with `scale` controlling output density. All three keys
require `pagination:true`; invalid types, ranges, page indexes and output-format
combinations return a string error. The adapter calls the native parser and
exporter under **D9.1.1v4 / D9.1.3v2** and retains selection bytes through layout
callbacks under **D5.5.1 / D5.1.4**.

| Output or option | Current behavior |
|---|---|
| Physical PDF sheets | One PDF page per committed physical sheet, in source order. CSS reference pixels map at 72/96 to PDF points. Paper size comes from page rules/native masters or fixed source boxes; absent a flow sheet size, the fallback is A4. Raster export density does not resize physical PDF sheets. |
| PNG/JPEG/SVG previews | Render the arranged preview root: page grids, row/column fill, vertical/horizontal groups, page scale, padding and gaps. `--book`/`--book-page` and `--right-binding` arrange original facing pages. Exact glyph runs can remain outlines in SVG; image/effect embedding follows the paint consumer. |
| Page selections | `--pages` (also `--page-range`) filters preview placements. `--export-pages` independently selects physical PDF output; hiding a preview page does not omit it from PDF. `--thumbnail-page N` exports one original physical sheet independently of preview placement. |
| PDF source import | `--import-pages all` or ranges such as `1,3-5` select before import; the default is all, subject to a page budget. `--import-page-limit N` bounds admission and rejects excess pages without silent truncation. Source labels, boxes and rotations have native/export controls; full PDF fidelity is not claimed. |
| Density and zoom | `--page-scale` changes preview placement size. Raster output/device density applies once; SVG output scaling changes the viewport while retaining its logical viewBox. These do not change physical PDF sheet dimensions. |
| Native preview window | `view --paged` shares page/grid/book options, with wheel/arrows/PageUp/PageDown/Home/End navigation. Resize/DPR changes repaint visible placements without changing paper size; source mutations recompose. Page clicks, forms and editing are not forwarded to the source document. |

Preview/export options require `--paged`. FO and `.rpd` loaders feed the common page model; XSLT and a complete TeX frontend are outside this implementation. The [paged profile](#81-paged-media-and-formatting-inputs) and [integration record](../vibe/impl/Radiant_Impl_Paged_Integration.md) describe remaining formatting, import-fidelity and qualification gaps. The two remaining paged export controls now pass; the historical 202-case export audit does not qualify the current full output gate. Inline SVG replaced-box publication remains incomplete, including the paged omission recorded by the PDF-text fixture. Complete reference/platform and release qualification remain open.

## 18. Known Limitations

The gaps most likely to change how a real page looks, with the section that has the detail. The [Radiant project issue ledger](../vibe/Radiant_Issue_Ledger.md) records engine issues, including the moved native backlog; the [historical Lambda-hosted ledger](../vibe/radiant/Radiant_Issue_Ledger.md) retains mixed and resolved records.

**Text**

- No text shaping: no ligatures, and Arabic, Indic and other complex scripts render incorrectly ([§11](#11-text-and-fonts)).
- Bidirectional reordering depends on the optional FriBidi library; without it, right-to-left paragraphs keep their runs in left-to-right order ([§11](#11-text-and-fonts)).
- Vertical writing modes lay out correctly but paint their text horizontally ([§11](#11-text-and-fonts)).
- Ellipsis covers tested horizontal LTR/RTL text; clamps remain qualified only for LTR. Mixed bidi, atomic/vertical/scroll and broader value contexts remain open ([§11](#11-text-and-fonts)).

**CSS**

- Size `@container` queries and container units have tested browsing and independent print/secondary consumers; broader containment and full shadow/pseudo contexts remain open. `@property` now applies tested registration/default/inheritance/computed-value behavior with remaining computation/API/animation gaps. `@scope` applies tested root/limit/proximity behavior with remaining context/interface gaps; nesting applies style rules and tested nested size-container groups, with broader live invalidation and condition contexts still open. Cascade layers remain partial, and many media features are unsupported. Fixed PDF export applies print media and active `@page` geometry; automatic page breaking uses the explicit paged path ([§4](#4-at-rules)).
- Column matching outside HTML tables and some selector-backed live invalidation still have gaps ([§3](#3-css-selectors)).
- `lch()`, other predefined `color()` spaces and `light-dark()` remain unsupported. Absolute Lab/Oklab/Oklch and bounded two-color sRGB/Lab/Oklab mixing have focused consumer coverage; their wider color grammar remains partial. Registered `color(srgb …)` and HWB computation/paint have focused coverage. Typed rounding, modulus, trigonometric and other numeric math reach tested length/transform consumers; complete property/CSSOM coverage remains open. Font/line/viewport units including `cap`, `ic`, `lh`, `rlh` and `dv*` have consumers; container-relative units reach tested browsing and independent print/secondary consumers, with broader coverage still open ([§6](#6-values-units-and-functions)).
- The `animation` shorthand applies its eight CSS Animations 1 components and lists; typed s/ms math and numeric piecewise `linear()` now reach the existing motion consumers; broader animation composition remains open. The `border-image` shorthand paints tested linear-gradient and selected raster URL slices through raster/SVG/PDF producers, with broader source and sampling limits. URL/gradient list markers select density and refresh on edits; bounded gradient, repeating and transparent marker export passes at 1×/2×, while broader gradient grammar and Chromium marker placement/default sizing remain partial; the specified zero-period average differs from the recorded Chromium result. The `background` shorthand paints one selected URL image, while its multilayer forms remain partial ([§7](#7-css-property-coverage)).
- `all: inherit` and `all: revert` are verified for common box and text properties, while other consumers still need complete visual resolution; custom-property substitution needs full token-stream and shorthand validation ([§5](#5-cascade-inheritance-and-custom-properties)).
- Grid track lengths and typed mixed length/percentage math reach sizing and PNG/SVG/PDF output; inheritance, automatic repeat and live mutation have focused checks. Focused CSSOM track/placement/definition and decoded-area grammar, checked grid extent policy and causal mutation have tests; pseudo CSSOM, broader value/axis/intrinsic cases and independent paged grid remain open ([§8](#8-layout-modes)).

**SVG and images**

- Inline SVG shares the page cascade; external SVG images retain isolated styles ([§15](#15-svg)).
- Individual SVG transforms cover static 2D shapes/groups/local-use descendants. SVG 3D/perspective and individual-property animation, paint-server/`none` and dash-list interpolation, geometry animation and CSS effects inside isolated SVG images/use-instance trees remain outside the enhancement ([§15](#15-svg)).
- SVG filter convolution, animated component-transfer parameters, broader SVG2 vector effects and motion/discard animation remain outside the implemented inventory. Text retains the general font shaping limits ([§15](#15-svg)).
- Fixed-frame SVG snapshots cover the tested local/file-backed instances and local SVG image import; nested resource closure, images inside use templates and complete host inheritance remain unqualified (**D10.1.7**). Network sprites are deferred; wall-clock animation capture is outside the requirement. Linux/Windows SVG export runtime smoke remains pending ([§17](#17-output-targets)).

**Output**

- PDF text uses font outlines, preserving available Unicode glyphs but losing text search/selection. Flat export is one page with link annotations and incomplete CSS backgrounds; `--paged` produces physical sheets for its supported formatting profile ([§17](#17-output-targets)).
- Flat HTML SVG/PDF export still has border, gradient and clipping differences. Visibility paint/hit and hidden PDF link annotations have bounded cross-output controls; table collapse remains open. Resolved horizontal text, decorations and shadows share selected-font geometry. Unavailable-outline text and emphasis still have separate viewer-font/export limits. URL-backed raster images can remain linked. SVG subscenes and exact native glyph runs have separate outline/resource behavior ([§17](#17-output-targets)).
- Flat JPEG output without `-vw`/`-vh` is a fixed 1200 × 800 crop; paged JPEG uses the arranged preview geometry ([§17](#17-output-targets)).
- Static layout and render sample time-based CSS animations at time 0 and named view timelines at the selected scroll position; general animation composition, calculated times and display-none cancellation remain incomplete ([§13](#13-transitions-and-animations)).

- Explicit pagination uses browsing layout with page-break hooks; monolithic contexts can move whole or be sliced. Remaining publication paint, FO/native refinement, provider integration, full PDF import fidelity and platform/release qualification remain open ([§8.1](#81-paged-media-and-formatting-inputs)).

**Engine limits and approximations**

- Fixed caps: 64 grid tracks per axis and 256 items per grid; flex containers nested 16 deep; 64 keyframe selectors and 32 declarations per keyframe; a bounded `<iframe>` nesting depth. Content beyond a cap is dropped silently ([§8](#8-layout-modes), [§13](#13-transitions-and-animations)).
- Multi-column fragmentation and broader grid named-line contexts remain partial, and intrinsic heights used while measuring flex and grid items are estimates.
- Zero-level descendant lifting and negative inline stacking remain incomplete ([§12](#12-visual-effects)).
- In `lambda view`, media queries are evaluated once at load and are not re-run when the window is resized, and `position: fixed` boxes are listed as scrolling with the page ([§4](#4-at-rules), [§14](#14-interaction)).
- Video and audio play on macOS only ([§2](#2-html)).

## 19. Related Documentation

- [Lambda_Doc_Pipeline.md](Lambda_Doc_Pipeline.md): the Mark data model and the convert, validate, render, view and edit workflows.
- [Lambda_CLI.md](Lambda_CLI.md): options for `layout`, `render`, `view` and `edit`.
- [JS_DOM_Support.md](JS_DOM_Support.md): LambdaJS and the DOM, CSSOM, canvas and event APIs that page scripts use.
- [Markup_Formats_Support.md](Markup_Formats_Support.md): the input formats that reach Radiant after conversion.
- [Math_Support.md](Math_Support.md): LaTeX math typesetting.
- [Lambda_Packages.md](Lambda_Packages.md): the `dom`, `edit` and `editor` packages and the packages whose output Radiant draws.
- [vibe/radiant/](../vibe/radiant/): the Radiant design records.
- [Lambda_Design_DOM_API.md](../vibe/Lambda_Design_DOM_API.md): the DOM and web-platform design.
- [CSS support implementation plan](../vibe/impl/Radiant_Impl_CSS_Support.md): prioritized remaining CSS work, dependencies and acceptance checks.
- [Retired CSS selector/property record](<../vibe/impl/Radiant_Impl_CSS_Selector_Property_Support (retired).md>): delivered consumers and historical regression/qualification evidence.
- [SVG enhancement record](../vibe/impl/Radiant_Impl_SVG_Support.md): interactive-first transforms, CSS paint effects, component transfer, shape geometry, DOM/frame saves and current qualification limits.
- [Earlier SVG implementation](../vibe/impl/Lambda_Impl_SVG_Support.md): text, paint-server, filter and SMIL inventory, browser comparisons and historical export qualification.
- [Paged-media design](../vibe/radiant/Radiant_Layout_Paged_Media.md) and [implementation](../vibe/impl/Radiant_Impl_Paged_Media.md): the explicit HTML/FO/native/fixed-page profile and outstanding acceptance work.

**Clip/focus/provider qualification (2026-10-12, CI-18).** The protected
`consumer30q_*` checkpoint passes fresh required gates (6,765 Lambda/input;
5,368 full /353 partial /one skipped Radiant), 1,106 matching sanitizer cases
and 506 live assertions per runtime. Full exports pass 243/245 groups; nineteen
gradient-range comparisons and two ordered 2x PDF boundaries remain failures.
Sanitizer coverage instruments the owned CSS/DOM/lifecycle/paint subset and
native regression translation units; remaining host objects use debug_native,
and leak detection is disabled. The boundary improves to 213 deferred /76
unapproved imports with no additions and an unchanged 165 allowance, so its
strict gate still fails (**D9.1.3 /D9.5.6**). Bounded clip and focus results above
follow **D5.5.1 /D5.1.4**; they do not establish the remaining family limits.

**Flat PDF links and host providers (2026-10-12, CI-18).** Protected
`consumer31q_*` adds ten PDF URI-presence controls at 1x/2x. Native and matching
sanitizer exports omit hidden own links and preserve explicit visible-descendant
links. Chromium browsing activates those descendant links while its printed
PDF omits them; broader print/link interoperability remains unqualified.
Fresh required results remain 6,765 Lambda/input and 5,368 full /353 partial /
one skipped Radiant, with 1,106 matching sanitizer cases and 506 live assertions
per runtime. Full exports improve to 244/246 groups and retain the same nineteen
range comparisons and two ordered PDF boundaries. After rebuilding two proven
stale boundary objects, the unchanged audit removes two more imports to 211
deferred /74 unapproved, with no additions and no allowance change
(**D9.1.3 /D9.5.6**). The first duplicate-symbol failure is preserved separately.
Owned payloads and interaction identity remain **D5.5.1 /D5.1.4**.


**Event provider qualification (2026-10-12, D9.1.3 /D9.5.6):** Protected
`events32q_*` moves eighteen event host calls behind a lower-owned immutable
provider while preserving native implementation, public module names, traced
payloads and dispatch identity (**D5.5.1 /D5.5.2**). Five provider tests cover
all mandatory fields, operation/argument routing, eight creation-flag combinations
and 200,000 concurrent event calls. Fresh required gates pass 6,765 Lambda/input
and 5,368 full /353 partial /one skipped Radiant; 1,107 matching sanitizer cases,
525 live assertions per runtime and the Canvas golden pass. Full exports remain
244/246, preserving nineteen gradient-range comparisons and two ordered PDF
boundaries. Ninety normal and 136 sanitizer source inputs match their protected
binaries. The four strict DSOs build; the raw boundary removes 18 imports from
211/74 to 193 deferred /56 unapproved with no additions and an unchanged 165
allowance. Thirty-seven imports are removed since 230/93; remaining strict
closure follows **D9.4.3–D9.4.4**. The clipped-text draft stays unapplied and
unqualified at the vector edges. No formal ruling changes.


**Event workflow qualification (2026-10-12, D9.1.3 /D9.5.6):** Protected
`workflow33q_*` removes four remaining synthetic/author-template imports through
the existing event provider, preserving implementations and dispatch identity
(**D5.5.1 /D5.5.2**). Required gates, 1,107 matching sanitizer cases, 525 live
assertions per runtime and Canvas golden pass; exports 244/246 retain the same
nineteen range comparisons and two ordered PDF edges. Ninety-one normal and 136
sanitizer inputs match protected binaries. The raw boundary improves 193/56 to
189 deferred /52 unapproved with no additions or allowance change; 41 imports
are removed since 230/93. Strict closure remains open (**D9.4.3–D9.4.4**).


**Editing/factory/context ownership qualification (2026-10-12):** Protected
`ownership34q_*` qualifies two editing host callbacks, the lower shared fragment
factory and runtime-owned evaluator transfer (**D9.1.3 / D9.5.6 / D10.2.1 / D6.4.1**).
Required gates pass 6,766 Lambda/input and 5,368 full /353 partial /one skipped
Radiant cases; seven matching sanitizer runners pass 1,144 cases and eighteen
live fixtures pass 534 assertions per runtime. Canvas golden passes; exports
244/246 preserve nineteen range comparisons and two ordered PDF edges. Ninety-nine
normal and 140 sanitizer inputs match protected binaries. The raw boundary is
185 deferred /48 unapproved, four fewer with no additions or allowance change;
45 imports are removed since 230/93. Strict closure remains open
(**D9.4.3–D9.4.4**). No formal ruling or CSS-family promotion changes.


**Bounded gradient text qualification (2026-10-12, CI-18 / D5.5.1):**
`text_clip35rq_final_*` and the rebuilt `text_clip35v_*` export runner qualify
per-pixel linear glyph gradients, owner positioning, foreground preservation
and selected-font vector contours for opaque constant intervals. Forty-two
exact PNG/SVG/PDF comparisons pass on both runtimes at 1×/2×; forty causal live
checks cover size, direction, indent, clip, foreground and content. Fresh gates
pass 6,766 core and 5,369 full /353 partial /one skipped Radiant cases; 1,146
matching ASan cases and 574 live assertions per runtime pass. Fresh exports
246/248 retain nineteen range comparisons and two ordered PDF edges. Earlier
sandbox and stale-runner evidence is preserved and superseded explicitly.
103 normal/141 ASan inputs match protected runtimes; the boundary remains185/48.
Text tiling, multiple/color/URL/radial/conic layers, ancestor/fragment/shaping/
color-font coverage and continuous/transparent vector edges remain open.


**Text tile/layer qualification (2026-10-12, CI-18 / D5.5.1):** Protected
`text_tiles36q_*` qualifies authored size/position/repetition/no-repeat, clipped
color and linear layers, coverage before composition, native clip-aware replay
and immutable publication lifetime. All 84 PNG/SVG/PDF comparisons pass on both
runtimes at 1×/2×; twenty-four additional live tile/color/ancestor-clip checks
pass. Required gates pass 6,766 core and 5,371 full /353 partial /one skipped
Radiant cases, with 1,148 matching sanitizer cases and 598 live assertions per
runtime. Exports 247/249 preserve nineteen range comparisons and two ordered
PDF edges; the boundary remains185/48. URL/radial/conic, ancestor ownership,
fragment/shaping/color-font, transformed layer AA, shadow/decoration/emphasis
and independent/paged contexts remain open. No full-family promotion.


**Historical text shadow/filter-density qualification (2026-10-12, CI-18 / D5.5.1):**
Protected `text_effects37q_*` and reviewed `text_effects37r_*` qualify horizontal
selected-font shadow order, isolated per-layer blur, clipped background and
foreground preservation, device-length conversion and hinted bitmap capture
bounds. All twenty native and twenty SVG shadow references pass at 1×/2×;
default-font references and CJK region checks verify real pixels. Captured images
survive font/source/PaintIR retirement. Required gates pass 6,766 core and
5,377 full /353 partial /one skipped Radiant cases; 1,149 matching sanitizer
cases and 634 live assertions per runtime pass. The reviewed export sweep is
249/253: nineteen range comparisons, two ordered PDF edges and four 2× blur
edges remain. The SVG gate passes 126 format checks /2,466 assertions. An
additional Cairo probe matches all four blur pairs, while the original Splash
failures remain preserved. 116 normal and 144 sanitizer inputs match protected
runtimes; the reviewed test-only update explicitly reuses unchanged runtime
gates. The boundary remains 185/48. Decoration/emphasis, shaping/color fonts,
fragment/ancestor, transformed and independent/paged consumers remain open;
no full-family or P0–P2 closure is claimed.


The protected shared-emphasis checkpoint `emphasis46mq_*` adds a twenty-first
bounded partial family without claiming tier completion. Its current aggregate
passes 6,797 core cases; the Radiant baseline has 5,428 full results, 353 partial
results and one skip. Matching scoped ASan passes 1,171 cases over 146 inputs,
Canvas golden and 853 live assertions in each runtime. The complete exporter
passes 267/272 groups, retaining all 39 failed assertions in five groups; one is
the new 1× sips emphasis comparison. The official SVG matrix passes 126 formats
and 2,466 assertions. The module audit retains 177 deferred imports and forty
unapproved imports against the unchanged 165 allowance; all four strict DSOs
build. Source snapshots, binaries, raw failures and copied exports are protected
under `temp/css_support_p1/background_layers/emphasis46mq_protected_artifacts.json`
(**D9.1.3 / D9.4.3–D9.4.4 / D9.5.6 / D5.5.1 / D5.1.4**).


The latest protected aggregate is `native_control47q_*` (2026-10-13): 6,797 core
cases; Radiant 5,428 full /353 partial /one skipped; 1,171 scoped ASan cases;
895 live assertions in each runtime; full export 267/272 groups with 39 raw
assertions; SVG 126 formats /2,466 assertions. Nine form/scroll/document-tick
imports move to lower-owned host calls, leaving 168 deferred /31 unapproved
imports with the unchanged 165 allowance and all four strict DSOs building
(**D9.1.3 / D9.4.3–D9.4.4 / D9.5.6 / D5.5.1 / D5.1.4**). Inventory scope
remains 410 names and twenty-one bounded partial families. Offscreen text ink
and additional SVG host operations remain unpromoted isolated continuations.


The resumed P0–P1 checkpoint (2026-10-14, source base `4e3ba541c`) repairs
intrinsic auto fallbacks/getters, HTML direction-hint inheritance and overflow
component rollback/open-axis clips. Its final Radiant aggregate records 5,825
full /156 partial /five failed /one skipped results; the frozen exporter passes
274/280 groups with the same 40 raw assertions (39 CSS paint assertions and one
PDF-import aggregate assertion). Matching scoped ASan over twelve changed
CSS/layout/paint/hit/default owners passes 119 computation cases, 114 text-query
cases and 415 live assertions per AST/MIR runtime. Other host/vendor objects
remain ordinary debug; leak detection is disabled. The current inventory joins
411 existing names and twenty-one bounded partial families. Boundary debt stays
168 deferred /31 unapproved against allowance 165; all four strict DSOs build
(**D9.1.3 / D9.4.3–D9.4.4 / D9.5.6 / D5.5.1 / D5.1.4**). The raw UA-default
regression trial and transformed antialias probes remain in the implementation
record. P0–P1 remain active; broad control, independent/paged and transformed
edge coverage is not completed by these bounded fixtures.

The 2026-10-15 host-ownership increment passes the unchanged module audit with
137 deferred /zero unapproved imports, allowance 165, and all four strict DSOs
linking. The lower-owned provider routes the 31 newly unapproved native imports
without changing CSS support classifications (**D9.1.3 / D9.5.6 /
D9.4.3–D9.4.4**). Provider/range tests pass 78 cases normally and under scoped
ASan; 194 DOM/SVG fixtures pass 2,034 live assertions per AST/MIR runtime in
both configurations. Six production owners and two test units are instrumented;
other host/vendor objects remain ordinary debug and leak detection is disabled.
The 137 deferred imports and unfinished P0–P1 acceptance criteria remain open.

Native UI, Jube startup and standalone embedders now share an idempotent DOM
provider initializer. Its qualified rerun restores all six native integration
regressions and records 5,829 full /156 partial /five failed /one skipped
Radiant results. Scoped ASan passes 658 secondary-view, 160 vector/SVG and 78
provider cases, plus 2,034 live assertions per AST/MIR runtime, over seven
production owners and four test units; leak detection remains disabled. The
grid increment separately qualifies pseudo font-relative computed lengths,
including dirty font/variable reads and inheritance, with twelve browser/live
checks and bounded repeated-read memory coverage. Pseudo used track snapshots,
broader contexts and the five known aggregate failures remain open
(**D9.1.3 / D9.5.6 / D5.5.1 / D5.1.4**).

The subsequent receiving-pseudo color and failed-image alternative baseline
increments qualify dirty/default/inherited colors and sized fallback-image
baselines. A shared retained-list copy correction prevents each small fragment
from adopting a full-frame reserve; all four previously failing editor PNG
captures now pass with the critical budget unchanged. The required Radiant gate
passes 5,839 full /156 partial /one skipped cases over 5,996 inputs, with zero
failures. Native retained/vector tests pass 30/30 and 161/161; scoped ASan over
fifteen changed owners and three test units passes the vector suite and four
editor fixtures on each AST/MIR runtime. Other host/vendor objects are ordinary
debug and leak detection is disabled. The unchanged boundary audit passes with
137 deferred /zero unapproved imports against allowance 165 and four strict
DSOs (**D9.1.3 / D9.5.6 / D5.5.1 / D5.1.4**).

These results do not close the twenty-one bounded partial CSS families. The
preceding complete exporter still has six failing groups (forty raw assertions,
including the PDF-import aggregate); the unchanged core aggregate retains its
single GC-stress idle timeout, with the separate complete stress run passing
313/313. P0–P1 qualification keeps those distinct from the green Radiant gate.

The latest bounded increments add computed pseudo grid shorthands, clip-margin
box/length reads, shared clip/outer-shadow corner outsets and pseudo calculated
clamp/hyphenation counts. The required Radiant gate passes 5,847 full /156
partial /one skipped over 6,004 inputs, with zero failures. Scoped ASan over
nineteen changed owners and three test units passes 124 computation and 162
vector cases; 59 live fixtures pass 2,841 assertions per AST/MIR runtime.
Inventory remains 411 names, now with twenty-two bounded partial families
(**CI-18 / D5.5.1 / D5.1.4**).

Quartz PDF reference captures now explicitly convert to sRGB before raw-byte
comparison. The unchanged open-circle emphasis assertion passes; the complete
frozen exporter reaches 277/282 groups, with thirty-nine raw assertions across
four CSS paint groups and the PDF-import aggregate. Reader/profile availability
and hashes are recorded with that configuration. These results do not qualify
broader profile-aware image input or close P0–P1. The refreshed Lambda/input
aggregate passes 6,964/6,964, including all 313 forced-GC cases. Reporting actual
reference/schedule boundaries prevents a long multi-process case from appearing
idle; the 180-second idle limit, stress schedules and exit/output assertions
remain unchanged (**D6.3.3 / D6.4.1**).

Computed opacity now retains declaring/pseudo font state during dirty reads;
layout, CSSOM and SVG scalar reads share percentage/range computation. The
current Radiant gate passes 5,849 full /156 partial /zero failed /one skipped
over 6,006 inputs. Scoped ASan passes 125 computation and 162 vector cases,
plus 2,865 live assertions in each AST/MIR runtime across sixty fixtures.
The inventory remains 411 names and twenty-two partial families; percentage
quotient/product cancellation and broader paint/export limits remain open
(**D5.5.1 / D5.1.4; CI-18**).

The subsequent integer stack-level repair qualifies calculated `z-index`,
owner-font/pseudo/dirty computed values, explicit inherited levels and
positive positioned paint/pointer ordering. Radiant passes 5,851 full /156
partial /zero failed /one skipped over 6,008 inputs. Scoped ASan passes 126
computation and 162 vector cases, plus 2,880 live assertions per AST/MIR
runtime across sixty-one fixtures. Six stack-order cases match independent
literal PNG/SVG/PDF references at both densities. Inventory now records
twenty-three partial families. Its matching complete exporter passes 278/283,
retaining thirty-nine raw assertions in the same five failing groups. Full stacking-context identity/depth ordering,
flex/grid applicability and selected/paged contexts remain open
(**D5.5.1 / D5.1.4; CI-18**).

Calculated `order` now reaches both flex and grid item storage and placement,
including live font/variable/class changes and inherited computed levels.
The required Radiant gate passes 5,853 full /156 partial /zero failed /one
skipped over 6,010 inputs. Scoped ASan over twenty-one production owners and
three test units passes 127 computation and 162 vector cases, plus 2,900 live
assertions per AST/MIR runtime across sixty-two fixtures. Twenty-four item-order
pairs match literal PNG/SVG/PDF references at both densities. Inventory remains
411 names, now with twenty-four partial families; complete ordering, axes,
animation and selected/paged contexts remain open. The latest complete exporter
is the preceding stack-level runtime's 278/283 configuration with thirty-nine
raw assertions (**D5.5.1 / D5.1.4; CI-18**).

Calculated grow/shrink longhands now reach positive/negative free-space
layout, inherited factors in the tested contexts and distinct computed-value
defaults. Radiant passes 5,855 full /156 partial /zero failed /one skipped over
6,012 inputs. Scoped ASan over twenty-two production owners and three test
units passes 128 computation and 162 vector cases, plus 2,935 live assertions
per AST/MIR runtime across sixty-three fixtures. Thirty-two distribution pairs
match literal PNG/SVG/PDF references at both densities. The matching full
exporter passes 280/285 with the same thirty-nine raw assertions. Inventory
covers 411 names and twenty-five partial families. The matching flex-factor
runtime passes 6,964 Lambda/input cases, including 313 forced-GC cases.
Grid-parent factor inheritance, shorthand competition and broader contexts
remain open (**D5.5.1 / D5.1.4; CI-18**).


The next bounded factor increment preserves computed values when a grid-item
parent has no flex-item record. Shared declaration computation supplies CSSOM
and native inheritance without replacing the parent-item tag. The expanded
browser/live control passes 16/16; both factor exporter fixtures compare 64
pairs and 192 exact PNG/SVG/PDF outputs across grow/shrink and both densities.
The required Radiant gate passes 5,857 full /156 partial /zero failed /one
skipped over 6,014 inputs after repairing a concurrent Jube interface-catalog
publication race exposed by that gate. Combined scoped ASan instruments
23 production owners and four test units: 129 computation, 162 vector and
2,951 live assertions per AST/MIR runtime pass. The catalog regression passes
25 ordinary and 25 ASan repetitions; the original scene passes 25 ASan replays.
A separate existing ordinal-parity check retains 170 raw assertions on both
predecessor and repaired binaries. The storage checkpoint’s complete exporter passes 281/286 groups with the same
39 raw assertions. The matching catalog-fix runtime passes all 6,964 core/input
cases, including 313 forced-GC cases. Shorthand competition and broader flex contexts remain
unqualified (**D5.5.1 / D5.1.4; D9.5.4 / D9.4.3; CI-18**).


Typed `flex` shorthand members now share validation/projection with their
longhands, including tested important/source-order competition, relative and
mathematical bases, inheritance and live font edits. The 55-check browser/live
fixture passes; repeated omitted-default projections retain no pool growth.
Radiant passes 5,859 full /156 partial /zero failed /one skipped over 6,016
inputs. Scoped ASan passes 130 computation, 162 vector and 3,006 live assertions
per AST/MIR runtime across 65 fixtures. Inventory remains 411 names, with 26
bounded partial families. The complete matching exporter records 281/287 groups,
including one killed WebGL child; its unchanged isolated replay passes. The
core attempt has GC-idle and LaTeX timeout failures; both focused replays pass,
and the original adapter retry passes all 6,964 core/input cases, including 313
forced-GC cases, with the unchanged 180-second idle limit. The earlier raw
failures remain recorded. Inherited used bases without parent flex storage,
full shorthand reflection, mixed/intrinsic bases and broader contexts remain
open (**D5.5.1 / D5.1.4; CI-18**).


Inherited `flex-basis` now preserves declaration-owner lengths and percentages
when a grid-item parent has no flex-item record. The final live/browser fixture
passes 46 checks, including geometry and paint immediately after a font-only
edit. Radiant passes 5,861 full /156 partial /zero failed /one skipped over
6,018 inputs; the matching core/input gate passes 6,964/6,964, including 313
forced-GC cases. Scoped ASan passes 131 computation, 162 vector and 3,052 live
assertions per AST/MIR runtime across 66 fixtures. Fifteen exporter cases in
direct/grid-parent contexts and both densities provide 60 literal-reference
pairs and 180 exact PNG/SVG/PDF comparisons. Full shorthand reflection, mixed
and intrinsic bases, broader axes, motion and paged contexts remain open
(**D5.5.1 / D5.1.4; CI-18**).


`image-rendering` computed reads now share cascade/default/substitution handling;
URL markers use their originating item's applied sampling policy. Affine
pixelated projection uses device-axis magnification and the ordinary blitter's
closest-positive-integer rule. Across images, backgrounds and markers, 68
literal PNG pairs at both densities pass; Chromium matches all 64 pairs using
its accepted standard keywords. The causal fixture passes 17 checks. Radiant
passes 5,865 full /156 partial /zero failed /one skipped over 6,022 inputs; the
matching core/input gate passes 6,964/6,964, including 313 forced-GC cases. Scoped
ASan passes 132 computation, 164 vector and 3,069 live assertions per AST/MIR
runtime across 67 fixtures. The complete exporter passes 285/290 groups with
the same 39 raw paint/PDF assertions. Inventory covers 411 names /27 bounded
partial families; its parser now recognizes all 185 accessor row invocations,
including wrapped and direct/derived forms. Projective footprints, noninteger
browser filtering, image-marker baseline layout and other image consumers
remain open (**D5.5.1 / D5.1.4; CI-18; RSC1 / RSC7**).


The 2026-10-15 inside-marker checkpoint (`b0aefdadcec95…`, **FT-18 / CI-18**)
shares replaced-image baselines and per-face leading with inline layout. The
shared pseudo identity registry also routes marker computed declarations through
the DOM wrapper (**D5.6.1; D9.4.3 / D9.4.4**). Native live checks pass 95/95;
96 reference pairs pass 288 exact PNG/SVG/PDF comparisons at two densities.
Chromium agrees in all 96 image/line bounds, while 48 text-spacing comparisons
and eight live same-URL image-set density checks retain distinct differences.
Scoped ASan passes 135 computation, 164 vector and 3,164 live assertions per
AST/MIR runtime over 28 owners and four test units; other host/vendor objects
remain ordinary debug and leaks are disabled. Required Radiant passes 5,869
full /156 partial /zero failed /one skipped, core/input passes 6,964/6,964,
and the full exporter passes 286/291 groups with the same 39 raw paint/PDF
assertions retained. Outside/default-gradient, nested-font struts and broader
marker contexts remain partial; this does not close P0–P1. Protected evidence:
`temp/css_support_p0_p1_resume/marker_baseline_export_frozen/`,
`marker_baseline_asan_export_frozen/` and `marker_baseline_core_qualified/`.

The following 2026-10-15 checkpoint (`d5006a31c061…`, **FT-19 / CI-18 / MC1**)
preserves nested-font struts, adjoining empty-margin chains and resolved margin
snapshots, and forced-break endpoints in normal-leading nested columns.
Required Radiant records 5,874 full /155 partial /one failed /one skipped;
fresh Chromium confirms that the remaining Markdown reference is stale.
Core/input records 6,963/6,964: all 313 forced-GC and 2,112 input cases pass,
while six dashboard golden baselines retain the old half-pixel split. Chromium
agrees with all six corrected baselines, now protected through retained reflow.
Neither expectation is changed. Scoped ASan passes 135 computation, 118 text,
164 vector and 3,380 live assertions per AST/MIR runtime; the added baseline
control raises the refreshed text runner to 119 on the identical runtime.
The 31 production owners and four regression units are instrumented; other
host/vendor objects remain ordinary debug and leak detection is disabled.
Seven scoped exporter groups pass; full ordinary export passes 288/293 with
the same 39 raw paint/PDF assertions retained. Inventory covers 411 names and
30 bounded partial families; boundary remains 137 deferred /zero unapproved
against allowance 165. Explicit-leading column breaks, snapshot readiness and
broader family contexts remain open. Protected evidence is under
`temp/css_support_p0_p1_resume/nested_br_export_frozen/`,
`nested_br_core_failed/`, `asan_nested_br2/` and `nested_br2_export_frozen/`.

The final 2026-10-15 snapshot checkpoint (`f77ce37219bd…`, **SN1**) lets explicit
`reftest-wait` frame chains use the existing bounded drain while preserving
ordinary ticker sampling (**D6.3.3 / D6.4.1 / D7.4.3**). The layout command
rejects captures still pending at that bound, emits no partial geometry and
preserves batch cleanup and continuation. Scoped ASan passes 135 computation,
122 text and 164 vector tests; two CLI recovery controls pass on each AST/MIR
runtime. Thirty-three production owners and four regression units are
instrumented; other host/vendor objects and the CLI parent remain ordinary
debug, with leak detection disabled. Boundary remains 137 deferred /zero
unapproved against allowance 165; lint and inventory freshness pass. Full
Radiant, export and core gates have not been rerun on this final runtime. The
immediate readiness predecessor records 5,878 full /155 partial /one failed
/one skipped over 6,035 Radiant inputs, and 288/293 ordinary export groups with
the same 39 raw assertions. The latest core result remains 6,963/6,964 as above.
Delayed/virtual timers, larger chains and other capture frontends remain open.
Work stops at the user's request; P0–P1 remain incomplete. Protected evidence:
`temp/css_support_p0_p1_resume/snapshot_reject_export_frozen/`,
`snapshot_reject_asan_export_frozen/` and `snapshot_reject_checkpoint_summary.json`.
