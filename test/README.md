# Lambda Test Map

Where every test lives, which gate covers which change, and how to run or add one test.
Written for coding agents; build and Make details live in [`doc/dev/Make_Guide.md`](../doc/dev/Make_Guide.md).

Last verified against tree: 2026-10-11; Radiant baseline runner: 2026-10-13

## Test ownership

Input parsers, formatters and shared-library unit tests live in `../lambda-input/test`; native layout, rendering, media and host-interface tests live in `../radiant/test` (D9.1.1v4, D9.1.3v2). Lambda keeps runtime, scripting, DOM adapters and integration tests here. Existing Lambda aggregate entries resolve the owner-local sources through `LAMBDA_INPUT_ROOT` and `RADIANT_ROOT` and continue to write their executables under this checkout's `test/` directory.

The graph parser and formatter integration suites live here because their source readers execute shipped Lambda packages (D9.3.4). Run `make test-graph-graphviz test-graph-mermaid test-graph-structurizr` for the hosted suites and CLI checks. The `graph_parser_sources` Lambda golden compares source Mark, parser errors and dispatch for all five migrated formats.

Run `make -C lambda-input test-input-baseline` and `make -C radiant test-radiant-baseline` for the native owner suites. The input target reads its YAML corpus from `lambda-test/yaml` and uses the shared Markdown corpus; Radiant uses that checkout's layout and media corpora (D9.1.1v4). Public-network input tests are a separate `test-network-online` target. Lambda's `test-lambda-baseline` and `test-radiant-baseline` select Lambda-owned sources and integration scripts; they do not run owner-repository unit tests. The full Lambda gate also invokes the input owner's baseline.

## Ground rules

- Run everything from the repo root. Harnesses use repo-relative paths (`./lambda.exe`, `test/...`).
- `make build-test` builds every `test/*.exe` listed in `build_lambda_config.json` → `test.test_suites`.
  To add a gtest binary, add an entry there (`binary`, `source`, `libraries`, optional `category`/`parallel`) and rebuild; never edit the generated premake `.lua` files.
- `make test-library`, `test-input`, `test-validator`, `test-lambda` and `test-std` depend only on `build`. Run `make build-test` first.
- `test`, `test-all`, `test-all-baseline` and `test-lambda-baseline` switch `lambda.exe` to the debug build (`make debug`).
- `make test-lambda-mvp` runs the Lambda baseline GTests with MVP for ordinary scripts and explicit JIT arms. Explicit T0/AUTO arms retain their tiers; AUTO promotions use the selected compiler (**D8.3.1–D8.3.4**). MVP is the sole MIR compiler; `LAMBDA_MIR_COMPILER=production` is rejected. Native helper-only tests do not count as MVP lowering coverage. `LAMBDA_TEST_MIR_COMPILER=mvp` applies the same selection to individual GTest commands. The gate currently exposes the open MVP feature failures.
- Compiler-specific directories declare their compiler in `COMPILER_TEST_DIRECTORIES` in `test_lambda_gtest.cpp`. The `test/lambda/mvp` regressions always use explicit JIT/MVP and record `lambda_compiler=mvp`; they remain in the normal baseline population. Other goldens retain AUTO and the existing tier-parity checks (**D8.3.1**). Full MIR comparisons require an archived executable.
- Per-run results go to `test_output/<runner_name>_results.json`, logs to `test_output/<runner_name>.log`, and the combined report to `test_output/test_summary.json`. Runner aliases have separate artifacts even when they share a binary.
- Script checks are registered in `build_lambda_config.json` → `test.script_tests` with `suite`, `category`, `script`, and optional `args`/`parallel`. They receive `--report <path>` and write `{summary: {passed, failed, total}, results: [...]}`. Use `runner_only`, `runner_name`, and `runner_args` in native entries to reuse a binary without generating another build project.
- Never update a golden to make a failure go away (AGENTS.md rule 1). Never weaken `test_js_test262_gtest` (rule 18).
- Every `.ls` in a golden-driven directory is a test and needs its golden (rule 8); a script without one fails the run. Name helpers, imported modules and manual playground scripts `_*` or `mod_*` instead.
- A test blocked by an open bug or a missing ruling is **parked**: renamed `_<name>.ls` with a `// PARKED <date> — <ledger ID or S#>` header, and its spec-correct golden kept as `_<name>.expected.pending`. Un-park it in the change that fixes the issue. Parked tests are listed in `vibe/Lambda_Issue_Ledger.md` ("Std test triage — 2026-10-07").
- Worktree, flaky-baseline and debug-vs-release gotchas: [`doc/dev/Developer_Guide.md` §7](../doc/dev/Developer_Guide.md#7-worktrees-and-agent-gotchas).

DOCX export is covered by `test/lambda/docx/docx_export{,_errors}.ls`,
`test/lambda/proc/docx_export.ls` and the Word procedural export test. All have
paired goldens. After these run, `test/input/docx/export/check_export.py` checks
the resulting archives with an independent DOCX reader; setup and scope are in
[the fixture README](input/docx/export/README.md). The Word runner includes the
`docx_export` native replay for formatted reopen, warnings and save checkpoints.

## 1. Which gate do I run?

**Bold** gates must pass 100% (AGENTS.md). `make test-all-baseline` is the widest baseline gate. Run it before a merge that touches more than one area.

| Change area | Must-pass gate | Quick targeted check |
|---|---|---|
| Lambda core: `lambda/runtime/`, `lambda/core/`, parser, MIR JIT | **`make test-lambda-baseline`** | `./test/test_lambda_gtest.exe --gtest_filter='AutoDiscovered/*<name>*'`; `./test/test_mir_emission_gtest.exe --gtest_filter='Fixtures/*<name>*'`; `./test/test_lambda_runtime_gtest.exe --gtest_filter='NegativeScriptTest.*'` |
| Lambda packages: `lmd/package/**/*.ls` | **`make test-lambda-baseline`**; LaTeX and the math SVG corpus: **`make test-lambda-full`** | `./test/test_lambda_gtest.exe --gtest_filter='AutoDiscovered/*scene3d_*'` (also `physics_`, `chart_`, `latex_`, `math_`, `mermaid_`, `graphviz_`, `structurizr_`, `slide_`, `editor_`, `edit_`); `python3 test/latex/test_http_handoff.py` (loopback); `make test-math-corpus` |
| Live shell pipelines (S10.1.4v2, S14.3.4–S14.3.6v2) | **`make test-shell-piping`** on hosts with the POSIX utilities and Git | `python3 test/shell/pipe/test_shell_piping.py` runs the CLI with interpreter, JIT and automatic tier selection. Set `LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1` to exercise precise roots. [Shell pipeline benchmark](shell/pipe/README.md) |
| EPUB reader: `lmd/package/doc/ebook*` | **`make test-lambda-baseline`** + **`make test-radiant-baseline`** | `./test/test_lambda_gtest.exe --gtest_filter='*ebook*'`; `./test/test_ui_automation_gtest.exe --suite baseline --test 'ebook_*,doc_viewer_epub_preview,iframe_navigation_delegate,browser_focus_caret,browser_inline_focus'`; `python3 test/epub_reader_check.py --report temp/epub-state.json` |
| Diff review: `lmd/package/doc/diff*`, byte grammar and process capture | **`make test-lambda-baseline`** + **`make test-radiant-baseline`** | `./test/test_lambda_gtest.exe --gtest_filter='*grammar_*:*diff_*'`; `./test/test_ui_automation_gtest.exe --test 'diff_*'`; `./test/test_lambda_concurrency_gtest.exe` |
| Native geographic maps: `radiant/geomap*`, `lmd/package/map*` | **`make test-lambda-baseline`** + **`make test-radiant-baseline`** | `make test-map` (native frames and picking, plus `lambda.exe` event replays for pointer, control and keyboard input), `make test-map-export`, `make test-map-reference` (first `npm ci --prefix test/map`); fixtures and pinned expression corpus in `test/map/`, functional goldens in `test/lambda/map/` |
| Input parsers / formatters: `lambda/input/`, `lambda/format/`, `lambda/io/` | `make -C ../lambda-input test-input-baseline` | `../lambda-input/build/test/test_input_model_gtest`; `../lambda-input/build/test/test_input_roundtrip_gtest --gtest_filter='JsonTests.*'`; `../lambda-input/build/test/markup/test_markdown_gtest --baseline` |
| Script source writers: `lmd/package/doc/misc*` | `make test-input` + `make test-lambda-baseline` | `python3 test/script_format_roundtrip.py --report temp/script-format-roundtrip.json` (`--format` / `--route` select cases); `./test/test_lambda_gtest.exe --gtest_filter='*doc_misc_roundtrip*'`. EML/VCF/ICS pass; prose readback currently fails. Details: [`Script_Formats_Support.md`](../doc/Script_Formats_Support.md#verification) |
| CSS engine: `lambda/input/css/` | **`make test-radiant-baseline`** + `make test-input` (`test_css_*` binaries) | `./test/test_css_parser_gtest.exe`; `make layout test=<file>` |
| Radiant layout / render / events: `radiant/` | **`make test-radiant-baseline`** (the `radiant` suite's baseline native and script checks) | `make layout test=baseline_301_simple_margin`; `make layout suite=<dir>`; `./test/test_ui_automation_gtest.exe --suite baseline --test <id>`; `make test-render test=<name>` |
| Online page capture / HTTP document sessions: `test/online/` | Focused Node tests; live URL captures run separately | `node --test test/online/render_image_decode.test.cjs test/online/render_late_resources.test.cjs test/online/capture_snapshots.test.cjs test/online/compare_snapshots.test.cjs test/online/render_session.test.cjs test/online/render_html_scripts.test.cjs test/online/render_script_preparation.test.cjs test/online/render_dynamic_scripts.test.cjs test/online/render_click_reentrancy.test.cjs test/online/render_event_target_prototype.test.cjs test/online/render_dom_expando_collisions.test.cjs test/online/render_browser_globals.test.cjs test/online/render_node_iterator.test.cjs test/online/render_url_live.test.cjs test/online/render_readable_stream.test.cjs test/online/render_error_stack.test.cjs test/online/render_document_title.test.cjs test/online/render_dialog_display.test.cjs test/online/render_stylesheet.test.cjs test/online/render_clip.test.cjs test/online/render_observers.test.cjs test/online/render_observer_zero_area.test.cjs test/online/render_dataset_metadata.test.cjs test/online/render_grid.test.cjs test/online/render_rem.test.cjs test/online/render_grid_absolute.test.cjs test/online/render_grid_nested.test.cjs test/online/render_flex_percentage.test.cjs test/online/render_nested_pseudo.test.cjs test/online/render_flex_inline_break.test.cjs test/online/render_flex_used_width.test.cjs test/online/render_grid_row_width.test.cjs test/online/render_intrinsic_width_value.test.cjs test/online/render_positioned_order.test.cjs test/online/render_video_percentage.test.cjs test/online/render_video_first_frame.test.cjs test/online/render_canvas_transform.test.cjs test/online/render_console_groups.test.cjs test/online/render_svg_percentage_intrinsics.test.cjs test/online/render_svg_comment.test.cjs test/online/render_compact_conditions.test.cjs test/online/render_grid_flow_variable.test.cjs test/online/render_abs_percentage_height.test.cjs test/online/render_css_resource_discovery.test.cjs test/online/render_dom_clone_comments.test.cjs test/online/render_node_content_accessors.test.cjs test/online/render_nested_ratio_height.test.cjs test/online/render_flex_contents_ratio.test.cjs test/online/render_flex_contents_position.test.cjs test/online/render_opacity_positioned.test.cjs test/online/render_backdrop_visibility.test.cjs test/online/render_root_body_overflow.test.cjs test/online/render_individual_translate_math.test.cjs test/online/render_flex_grid_z_index.test.cjs test/online/render_nested_positioned.test.cjs test/online/render_rounded_clip_text.test.cjs test/online/render_flex_omitted_basis.test.cjs test/online/render_inline_rounded_background.test.cjs test/online/render_inline_button_context.test.cjs test/online/render_capture_settle.test.cjs test/online/render_intrinsic_image_basis.test.cjs test/online/render_lab_colors.test.cjs test/online/render_contextual_colors.test.cjs test/online/render_inline_separators.test.cjs test/online/render_balance_heading.test.cjs test/online/render_flex_ratio_constraints.test.cjs test/online/render_text_background_ancestor.test.cjs test/online/render_intrinsic_motion_baseline.test.cjs test/online/render_svg_image_motion.test.cjs test/online/render_gif_playback.test.cjs test/online/render_gradient_double_stop.test.cjs test/online/render_text_shadow_inheritance.test.cjs test/online/render_font_face_auto_weight.test.cjs test/online/render_generated_style_measurement.test.cjs` (loopback sockets and native rendering required; `LAMBDA_RENDER_EXE` selects a qualified renderer). See [online inventory and comparison](online/README.md). |
| RTL and vertical writing-mode layout fixtures | **`make test-layout-baseline`** + **`make test-radiant-baseline`** (recorded full and partial scores) | `make layout suite=wpt-css-writing-modes` for raw conformance; `make capture-layout suite=wpt-css-writing-modes` to refresh Chromium references |
| CSS Ruby layout fixtures | Standalone WPT suite; not yet in the aggregate layout baseline | `make layout suite=wpt-css-ruby`; `make capture-layout suite=wpt-css-ruby` to generate Chromium references |
| Live DevTools: `lambda/devtools/`, `lambda/runtime/devtools_scratch.cpp`, `lambda/module/radiant/devtools_adapter.*`, `radiant/devtools_adapter.hpp`, `radiant/devtools_host.cpp`, `utils/devtool/` | **`make test-lambda-baseline`** + **`make test-radiant-baseline`** for native changes | `node --test test/devtools/protocol.test.mjs` (also in the Radiant baseline); frontend/UI commands in [`devtools/README.md`](devtools/README.md) |
| LambdaJS: `lambda/js/` | **`make test-lambda-baseline`** + `make test262-baseline` | `./test/test_js_gtest.exe --gtest_filter='JavaScriptTests/*<name>*'`; `make test-js262-prelim`; `make test-js-parity` (file/Test262 baselines in AST/MIR plus nine runtime/DOM contracts in AST/MIR/AUTO); `SUITE=targeted` selects those nine contracts and `MODE=ast\|mir\|auto` selects one leg. The Lambda baseline selects only AUTO for its eight three-mode contracts; the ninth belongs to Radiant. See **D8.4.2/D8.4.4**. |
| DOM: `lambda/dom/` | **`make test-radiant-baseline`** (DOM UI fixtures, WPT input-events) + **`make test-lambda-baseline`** (JS DOM fixtures) | `make dom-ui test=<id>`; `./test/test_lambda_domnode_gtest.exe`; `./test/test_dom_range_gtest.exe`; `./test/test_wpt_dom_nodes_gtest.exe` (extended) |
| Validator: `lambda/validator/` | `make test-validator` (validator suite, part of test-all-baseline) | `./test/test_validator_gtest.exe --gtest_filter='ValidatorTest.*'`; `./test/test_validator_input_gtest.exe` |
| `lib/` utilities | `make test-library` (library suite, part of test-all-baseline) | `./test/test_str_gtest.exe`, `./test/test_arena_gtest.exe`, … (source `test/lib/test_<name>_gtest.cpp`) |
| HTTP server: `lambda/serve/` | `make test-lambda-baseline` (needs loopback socket permission) | `./test/test_serve_gtest.exe --gtest_filter='HotwireServerTest.*:Tiers/HotwireHttpTest.*'` runs Turbo/Stimulus HTTP fixtures in AST, MIR and AUTO against Lambda's native server; the consolidated runner also covers routing, middleware, requests/responses, cookies, MIME, static helpers, schema validation and the backend registry. Sources/build: [js/hotwire/README.md](js/hotwire/README.md) |
| Mail and OAuth: `lambda/runtime/io_mail.cpp`, `io_secret.cpp`, `io_loopback.cpp`, `sys_crypto.cpp`, `lmd/package/oauth.ls`, `lib/mail_imap.*`, `lib/mail_mime.*`, `lib/secret_store.*`, the `eml` reader, `lmd/package/mail/`, `test/demo/mail/` | `make test-mail` (scripted loopback IMAP/POP3/SMTP servers, the Keychain round trip and the demo window's replay; needs socket permission, and on macOS writes test-only Keychain items it removes again) + `./test/test_mail_imap_gtest.exe` + `./test/test_mail_mime_gtest.exe` + the `test/lambda/mail` and `test/demo/mail/tests` goldens (in `test-lambda-baseline`) | `python3 test/mail/test_mail.py DemoWindowTests`; servers in [mail/fake_mail.py](mail/fake_mail.py), design in `vibe/Lambda_Demo_Mail.md` |
| MCP client/server: `lambda/io/mcp*`, `lambda/serve/mcp_server*`, `lambda/runtime/mcp_module.cpp` | `make test-mcp` (real stdio and loopback HTTP; needs socket permission) + `make test-lambda-baseline` for runtime changes | `python3 test/mcp/test_mcp.py ClientTests`; transport contract and current scope: [mcp/README.md](mcp/README.md) |
| Jube / Node modules: `lambda/jube/`, `lambda/module/node_*` | **`make test-lambda-baseline`** (builds node-core/node-fs) + `make node-regression-gate` | `make node-baseline`; `make test-jube-module-integrity`; `make check-host-exports` |
| Release-only checks (perf, JIT timing) | n/a | `make release` first (rule 10). Never run it in a worktree. |

Native decoded-video paint order is covered by Radiant's
`test/test_video_gtest.cpp` (`DecodedFramePreservesFollowingForegroundPaint`),
with real decoder output, later foreground paint, object fitting and immutable
frame ownership. `test_rdt_vector_gtest.exe` retains the video-epoch invalidation
check. These require the native media backend; see RI-063 and **D5.5.1**.


The `geomap_*_events.json` fixtures replace the in-process map input cases:
selection and callbacks, controls and keyboard, drag suppression, pointer and
wheel input, and double-density coordinates. `dom_regexp_unicode_email.json`
checks the document-realm matcher through the same host. Fragment-navigation
timer and microtask replays, sticky-scroll readback, flex paragraph direction,
and column-layout geometry also run through the host. These fixtures run in the
Radiant UI baseline; `make test-map` also runs the map replays (D9.1.1v4).

Procart surface changes use `./test/test_lambda_gtest.exe --gtest_filter='ProcartSurfaceTests.*'`
for package fixtures and the saved study on interp/AUTO/JIT. Native replay is
`test/demo/procart/tests/surfaces_events.json`; it checks texture bindings,
pixels, seed replay, retained orbit and mobile layout. See [P9 qualification](../vibe/impl/Lambda_Impl_Procart_Surfaces.md).

Procart animal-model changes use `./test/test_lambda_gtest.exe --gtest_filter='ProcartAnimalTests.*'`
for stand-alone morphology, surface distinctions, recipe replay and the preserved
butterfly-atlas hash across interpreter/AUTO/JIT. The existing native butterfly
replay protects the promoted atlas adapter. Eden's `./eden smoke --suite models`
qualifies its editor, motion, recipe persistence and responsive native layout.

Procart avatar-model changes use the paired `test/lambda/procart/avatar_forms.ls`
golden (also on interpreter/AUTO/JIT) for mesh admission, normals/winding, exact
height, resource reuse, strict recipes, pinned version-one replay and the
version-three (chibi) proportions and face layers. Eden's
`tests/avatars.ls/.txt` covers catalog retirement, edits, upgrades and cast saves;
`./eden smoke --suite avatars` checks rendered motion, placement, languages and
mobile layout. See [PG17](../vibe/Lambda_Design_Procart.md#14-p12--articulated-character-recipes-pg17).

Procart environment changes use `./test/test_lambda_gtest.exe --gtest_filter='ProcartEnvironmentTests.*'`
for solar geometry, admission, responsive herbs, rooted wind and saved Meadow
condition replay on interpreter/AUTO/JIT. `test/demo/procart/tests/environment_events.json`
checks native day/night poses, weather, animated wind, controls, camera retention
and mobile layout. See [P10 qualification](../vibe/impl/Lambda_Impl_Procart_Environment.md).

App-safety policy, file-publication and signed-worker qualification are
documented in [safety/README.md](safety/README.md). Policy, grant-store, file
broker, host admission and bounded IPC tests are in the library suite; `test_security_runtime_gtest` exercises
brokered output, Lambda source/import/cache loading, initializer data reads,
directories, TeX/Structurizr resources, path metadata/traversal/snapshots and
task read/cancellation on the interpreter and MIR JIT in
the Lambda suite. Prebuild session/lifetime checks are in
`test_input_script_cache_gtest`; the maintained loading callsites are listed in
[the loading I/O inventory](safety/Loading_IO_Inventory.md).
The macOS probe is a separate platform gate, not a substitute
for end-to-end sandbox qualification (**D11.1.1–D11.1.2, D11.2.1–D11.2.4**).
`test/safety/test_macos_worker.py` additionally runs an actual signed T0 Lambda
worker, host broker and native syscall control across the private channel.
`test/safety/test_macos_supervisor.py` exercises the actual macOS host launcher:
suspended child/signature admission, native handle/environment/terminal/process
probes, resource limits and once-only trusted terminal consent. It uses a
separately compiled fixture host, preserves real grant settings, and retains
full M2 qualification as pending. `test_macos_process_sandbox.py` qualifies
the experimental native policy; the user approved this private-Darwin experiment
on 2026-11-03, with default rollout gated on qualification.
`test/safety/test_macos_bootstrap.py` verifies the signed worker refuses extra
descriptors, unsafe stdio and a native startup thread before broker IO; pre-held
file capabilities survive installing the sandbox and require this separate gate.
The direct-linked worker's native-constructor gate is separately unqualified;
`test_macos_early_bootstrap.py` exercises the opt-in minimal-bootstrap/runtime
split with explicit composition controls and hardened refusal cases. Successful
publisher loading/deployment remains unqualified; identity setup is skipped.
Admission tests also cover broker-owned data/cache/temp mounts, principal and
live-session separation, shared quotas, generation revocation, trusted cache
eviction, observable cleanup failure and temp recovery after a killed host.
It also covers bounded host inspection, live-session reset refusal, stale and
cross-principal reset records, alias/corrupt-state refusal and trusted resumption
after a killed host's partial persistent-data reset. The actual host console is
qualified by `test/safety/test_storage_controls.py`; no management opcode reaches
the worker. Uninstall retains data by default (**D11.2.5**); installer integration
and full power-loss qualification remain pending.
Saved private-quota tests cover restart/revalidation, all mounts, retained
over-quota data and shrinking replacement, stale/live edits, concurrent managers,
generation exhaustion and record/profile isolation. The storage console checks
saved/default policy and a killed live host; the signed supervisor verifies
quota refusal then default restoration for the same real script/image
(**D11.1.2, D11.2.3**).
Signed supervisor cases check worker faults/watchdog cleanup and alias refusal
(**D11.1.1–D11.1.2, D11.2.1–D11.2.3**).
`test_security_update_gtest` and `test/safety/test_update_controls.py` qualify
protected package-update state and the trusted host console. Delivery/deployment/
activation remain pending; no updater or management call is exposed to workers.
`test_security_update_pull_gtest` and `test/safety/test_update_pull.py` qualify
the host's bounded HTTPS pull component, exact-origin redirects, numeric peers,
request privacy, TLS verification and cancellation. Its successful bytes remain
unverified. `test_update_pull.py --verifier` composes the real embedded Lambda
Script verifier, protected cache and owned TLS host coordinator; it covers retry,
tampering, budgets and policy cancellation during verification. Hardened publisher
launch, conformance, staging/extraction and activation remain pending
(**D11.1.2, D11.2.3–D11.2.4**). Test roots/resolution/loopback overrides exist only
in the fixture binary; the recorder uses pinned executables and an owned TLS
server under `temp/`.
`SecurityDeliveryTest.*` in `test_security_admission_gtest` checks captured
authority through response publication, buffered-response revocation/expiry,
committed write status and bounded leases when the peer stops reading.

The focused online timing harness,
`node --test test/online/render_resource_timing.test.cjs`, checks finite-request
delivery within the selected capture interval, including fetch, XHR, chained
requests and frozen after-window/zero-window completion. It uses local HTTP
resources and native PNG output; `LAMBDA_RENDER_EXE` selects the qualified
renderer (**D6.4.1 / D6.4.4 / D10.1.7**).

`node --test test/online/render_xhr_json.test.cjs` checks JSON response values,
UTF-8 BOM/replacement decoding, malformed and empty bodies, MIME independence,
HTTP errors, cached identity through GC, text-access guards and request reuse.
It uses loopback HTTP resources and native PNG output (**D8.4.4 / D6.3.3 /
D9.5.6v2**).

`node --test test/online/render_cookie_expiry.test.cjs` checks HTTP document
cookie probes, epoch-zero and pre-epoch deletion, session/future retention
and Max-Age precedence. Input's `HttpInputTest.CookieExpiry*` and
`ExpiredMissingCookiesDoNotCreateSessionEntries` cover the shared jar directly
(**D9.1.1v4 / D9.1.3v2**).

`node --test test/online/render_svg_flex_ratio.test.cjs` checks natural SVG
ratio transfer from definite heights, including borders, explicit ratios,
zero sizes, limits, stretching and dynamic changes. Native
`DynamicLayoutTest.SvgNaturalRatioTransfersDefiniteHeightInFlowAndFlex` guards
the runtime-free flow and flex paths (**D9.1.3v2**).

`node --test test/online/render_shadow_positioned.test.cjs` checks viewport
fallback and painted offsets across open, closed and nested shadow roots,
with transformed-host, light-DOM and top-layer controls. It shares browser
fixture expectations in `shadow_positioned_fixtures.cjs` (Radiant RI-227).

`node --test test/online/render_root_positioned.test.cjs` checks positioned
root descendants after synchronous and timer-driven growth, shrinkage, removal
and percentage sizing. Fixed, unpositioned and definite-root controls retain
their containing-block behavior (**D9.1.3v2 / D9.5.6v2**).

`node --test test/online/render_fragment_text.test.cjs` checks that script
`innerHTML` preserves literal end tags, embedded markup and references, with
an executing `textContent` control. Native `HtmlParserTest.TextElementFragmentsUseContextTokenization`
covers ten text-element contexts in the input owner (**D9.1.1v4 / D9.1.3v2**).

`node --test test/online/render_range_fragments.test.cjs` checks contextual
Range parsing, document ownership, coercion and inserted-script lifecycle.
`proc/dom_range_contextual_fragment.ls` exercises the shared body without a
JavaScript realm (**D8.4.4 / D6.3.3 / D9.5.6v2**).

`node --test test/online/render_html_insertion.test.cjs` checks adjacent HTML
insertion, stylesheet activation, ownership, coercion and observer/custom-element
publication. `proc/dom_fragment_insertion.ls` guards fragment insertion without
a JavaScript realm (**D8.4.4 / D6.3.3 / D9.5.6v2**).

`node --test test/online/render_relational_mutations.test.cjs` checks scoped
relational invalidation, inserted/removed witnesses, positional and empty
text changes, internal/leading sibling paths, and resolved CSS sizing boxes
(**D9.5.6v2 / D9.1.1v4 / D9.1.3v2**, RI-201/RI-202).

`IncrementalCssTest.HeightQueriesRetainUnchangedSubtreesAcrossIncrementalPasses`
checks scalar height reuse after unrelated edits, source/inherited-font
invalidation and provisional-query isolation (**D5.5.1**, RI-203).

`render_css_resource_discovery.test.cjs` also checks that selected eager images
overlap blocking stylesheet loading, reuse their requests and retain load-event
delivery; lazy, inert and unselected sources stay outside that early pass
(**D5.5.1 / D9.1.1v4 / D9.1.3v2**, RI-204).

`render_load_boundary.test.cjs` checks eager/lazy images, detached and chained
requests, errors, CSS backgrounds/variables/pseudos, shorthand precedence and
optional siblings against the document load boundary (**D5.5.1 / D9.5.6v2 /
D10.1.7**, RI-209/LI-102). Its shared fixtures also support Chromium checks.

`render_video_first_frame.test.cjs` checks available video frames and poster
selection for paused, autoplay, scripted-play and failed-source cases on macOS.
The shared fixtures preserve the original landscape/poster pixel assertions
(**D5.5.1 / D9.5.6v2 / D10.1.7**, RI-134/RI-210/RI-211).

`render_environment_value.test.cjs` checks safe-area environment values in
lengths, math, inherited variables and shorthands, plus unknown-name fallback
and invalidation. The shared fixtures also qualify against Chromium; the
`CssVariableSubstitutionTest` unit suite checks lazy/empty fallbacks and decoded,
case-sensitive names (**D5.5.1 / D9.1.3v2**, RI-212).

`render_gap_alias.test.cjs` checks nested intrinsic widths with standard and
legacy gap spellings, variables, shorthand, source order and important
priority. Its shared fixtures also qualify against Chromium; input parser
tests verify canonical declaration identity (**D5.5.1 / D9.1.1v4 /
D9.1.3v2**, LI-103).

`capture_snapshots.test.cjs` checks release-renderer main-document HTTP rejection,
redirected rejection and successful parents with rejected optional images/iframes,
alongside browser capture and retry bookkeeping (**D10.1.7**, RI-205).

`render_flex_ratio_constraints.test.cjs` checks intrinsic ratio minima for
single-line flex text and fit-content column contributions, with block/wrapping,
explicit-minimum, scrolling, fixed-child and flex-allocation controls
(**D5.5.1 / D9.1.1v4 / D9.1.3v2**, RI-206/RI-207).

## 2. Suites (`build_lambda_config.json` → `test.test_suites`)

The Lambda Runtime suite uses up to two case workers with 150-case batches,
scheduling previously slow cases first. Each reserves four nested script slots
through `case_worker_slots` and `LAMBDA_TEST_MAX_CONCURRENT`; the scheduler reduces
the case-worker count to fit the total allocation. The heavy-load four-slot cap
therefore runs one case worker with four nested slots. Every discovered golden
and explicit interpreter/AUTO/JIT check still runs (**D8.3.2**). Direct native runs use an internal batch pool and execute
the explicit GTest cases sequentially. Use
`node test/test_run.js --target=lambda --category=baseline --include-test=test_lambda_gtest`
for the scheduled suite; `LAMBDA_TEST_MAX_CONCURRENT=1` selects serial execution.
Each case batch can fill three existing 50-script CLI batches, using its reserved
slots during golden execution as well as the explicit tier checks.

Pure tier fixtures start the demo first and interleave its tiers. Larger fixture
sets use small batches, ordered by source size, to amortize process startup while each
script still receives a fresh heap (**D8.5.1**). The MIR GC stress runner reserves
four slots for its independent pure-script profiles; all reference, forced and
randomized schedules remain selected (**D6.3.1–D6.3.3**).

`NativeFontTests.CachedMathFactsKeepIndependentValuesAcrossTiers` and the paired
`proc/math_metrics_cache.ls` golden check cached MATH glyph facts, nested mutation,
font size and resource replacement. Run the fixture with `LAMBDA_GC_FORCE_EVERY=1`
and `LAMBDA_GC_POISON_FREED=1` to check its precise retained roots (**D6.3.1**).

`node test/test_run.js` runs these. Flags: `--target=<suite>`, `--exclude-target=<suite>`, `--category=baseline|extended`,
`--exclude-test=<name>[,<name>]`, `--raw`, `--sequential`, `--list` (JSON inventory), `--list-build-targets` (unique native projects). Env: `LAMBDA_TEST_BIN_DIR`, `LAMBDA_TEST_OUTPUT_DIR`, `LAMBDA_TEST_IDLE_TIMEOUT` (s), `LAMBDA_TEST_MAX_CONCURRENT`, `LAMBDA_TEST_HEAVY_LOAD=1`, `LAMBDA_UI_TEST_JOBS`.
Every Radiant baseline runner receives `LAMBDA_LOG_LEVEL=NOTICE`, inherited by its native and script subprocesses, including case workers. The View fixtures also use NOTICE for their explicit logging settings. Warnings, errors and notice-level profiles remain enabled without parser/layout debug traces.

The View suite runs separately from other suite pools, so UI automation cannot consume its CPU budget. Before discovery, the runner snapshots the View test executable and selected `RADIANT_TEST_EXECUTABLE` under `temp/`; every case uses that pair even if a concurrent build replaces the originals. `<suite>_executables.json` records their source paths and SHA-256 hashes. Ownership fixtures retain every-allocation GC and poisoning with small image buffers; full image-processing replays retain their representative workloads. Performance qualification uses release executables and the complete case inventory.

The shared runner allows up to seven isolated Radiant View case workers. Each reserves three CPU slots for the viewer and its compiler and graphics work, so a nine-slot suite allocation runs three cases at a time. The build config sets `case_workers`, `case_worker_slots`, `case_workers_env` and `case_worker_args`. It discovers cases using the configured GTest filter, starts previously slow cases first when the prior report is available, then merges every case into the usual JSON report. Split variants inherit an estimate from their retired bundled case until their own measured timings are available. Each worker caps nested viewer launches at one, so the slow document checks can overlap other cases within the same process ceiling. Case workers also default to synchronous raster/vector rendering (`RADIANT_RENDER_THREADS=1`, `RADIANT_VECTOR_THREADS=0`), preventing each viewer from creating its own eight-thread tile pool. Explicit renderer settings remain available for targeted parallel-render checks. The twelve HTTP language variants are separate cases so a multi-launch case cannot hold one worker for a minute. Photo replays (automatic tier and JIT), canvas/worker GC checks and button layout run through the `test_radiant_view_photo_gtest` alias in `make test-extended`; the baseline View filter excludes `RadiantViewTest.Photo*`. The `photos` UI fixtures also run in the extended UI alias, outside the Radiant baseline. The complete language matrix runs normally; `HttpDocumentLanguageSurvivesForcedGc_{redirect_single,root}` separately stress protocol-language and explicit-root handoffs with every-allocation, poisoning GC (D6.3.3). `PhotoCanvasCopiesRgbaAndReleasesItAcrossGc` checks retained pixels, clean shutdown and all three repaint-only frame profiles in one replay (D5.5.2). The math-intensive View case checks loading and shutdown of the full LaTeX document. The View UI fixture replays scrolling through the visited sections from the same source and checks shutdown allocations and quiet output (D10.2.2). The catalog case checks CLI dispatch, startup layout and replay options. The Scene3D demo replays exercise GPU rendering. `--sequential` keeps suites sequential while allowing these case workers. `LAMBDA_RADIANT_VIEW_TEST_JOBS=1` provides serial case execution; `LAMBDA_TEST_MAX_CONCURRENT` caps the worker count. Direct binary invocations use the same View setting for subprocess groups.

Independent Radiant suites run concurrently within one worker budget, defaulting to one fewer than the logical CPU count. `LAMBDA_TEST_MAX_CONCURRENT` lowers this ceiling, and heavy-load mode still defaults to at most four. Scheduling starts previously slow suites first using their measured wall time, which includes subprocess work before GTest assertions. `worker_slots` reserves capacity for native or script subprocess pools; `worker_slots_env` selects an override and `worker_args` passes the granted count to native runners with a jobs option. GTest case pools default to one slot per worker; `case_worker_slots` reserves nested child capacity and reduces the number of case workers to fit the suite allocation. The combined UI baseline reserves six slots so the three-worker layout baseline can overlap it on a nine-slot host. The small View UI alias reserves one slot, DOM UI two, and page-load/fuzzy runners two each. One math fixture dominates the View UI alias, so a second reserved worker mostly waits. Child pools inherit their allocation through `LAMBDA_TEST_MAX_CONCURRENT`. Layout and page snapshots have separate scratch directories under `temp/` and overlap other suites. The `wpt-input-events` layout category runs its full assertion harness in isolated layout processes, preserves its passing-file baseline and uses the layout worker allocation. Render and native map checks remain exclusive. Scene3D integration cases share the View case workers and `LAMBDA_RADIANT_VIEW_TEST_JOBS` setting; the separate native unit target uses four case workers with batches of up to 32 cases, amortizing process and native graphics startup while retaining each fixture's setup and teardown. `LAMBDA_SCENE3D_TEST_JOBS` and `LAMBDA_SCENE3D_TEST_BATCH_SIZE` override these defaults; set the batch size to `1` to restore per-case process isolation. The full baseline reserves three layout workers for visual categories in 100-file batches and for the input-events category, plus two snapshot workers; `LAYOUT_BASELINE_CONCURRENCY` overrides the layout allocation within the shared ceiling. The standalone layout baseline shares the same category pool with a four-worker default. The full baseline leaves capacity for page-load and DOM workers to overlap that pool. Category wall times include waiting for the shared layout pool. Reports retain both elapsed `duration_ms` and accumulated `work_duration_ms` at suite level.

Run the input-events category alone with `make layout suite=wpt-input-events layout_concurrency=3`; select an individual case with `./test/test_wpt_input_events_gtest.exe --gtest_filter='<pattern>'`. The category runs the full assertion harness through `lambda layout`; its passing-file baseline is `test/wpt/wpt_input_events_baseline.txt`. The child-exit integrity control is `python3 test/wpt/test_input_layout_runner.py`.

Case logs and individual GTest reports are under `test_output/test_radiant_view_gtest_cases/`. Working directories are under `temp/`; queued viewer logs, event results and phase timings are under `test_output/radiant_view/<run>/<launch>/` (output paths honor `LAMBDA_TEST_OUTPUT_DIR`). The runner replaces the View suite's `radiant_view/` artifacts before starting its next run, as declared by `artifact_dirs` in the build config, so debug logs do not accumulate across baseline runs. Copy diagnostics elsewhere before rerunning if you need their history. The combined JSON report includes `launch_timings`; document checks report subprocess duration instead of their assertion-only time. Discovery errors, missing cases, crashes, timeouts and log write errors remain failures in the merged report.

A test that stops producing output is killed after the idle timeout; a log write error also terminates its process group. The runner pauses both output pipes while the log sink drains, keeping buffered log data bounded. With `--category=baseline` the runner passes `--baseline` to `test_js_gtest`, `test_wpt_html_parser_gtest` and `test_markdown_gtest`.

UI automation uses a memory-weighted queue. Manifest suites and individual fixtures can set `worker_mb`; baseline/DTNA/timeline reserve 1024 MiB, and the indexed-math editor fixture reserves 1536 MiB. Other suites retain the 2048 MiB default for large editor/JS bundles. These budgets follow a full release profile: the indexed-math case peaked at 1179 MiB, all other cases below 900 MiB. Reservations collectively use at most half of physical RAM, with at least one case admitted on smaller hosts. `LAMBDA_UI_TEST_JOBS` and `LAMBDA_TEST_MAX_CONCURRENT` cap workers; `LAMBDA_UI_TEST_WORKER_MB` overrides reservations. Subprocess durations and per-view phase timings are retained in the shared report. A separate `<gtest-json-path>.timings.json` file supplies scheduling hints for later runs; every fixture still executes and produces a fresh result. `RADIANT_TEST_EXECUTABLE` selects an alternate host executable for isolated release comparisons.

Keep every-allocation GC and freed-memory poisoning on focused lifetime regressions
(D6.3.3). Full speed, presenter and archive replays run with normal GC;
`slide_gc_lifetimes.json` covers collecting input dispatch, independent player state
and cached previews, while `finder/archives_gc.json` covers captured nested ZIP
members across navigation callbacks. The handler-allocation fixture retains four
publication/retention turns with a small allocation batch: every allocation already
collects. Mouse, iframe retirement, drag and thumbnail ownership probes retain their
forced-GC settings. `slide_northstar.json` visits only the first four demo slides,
including group geometry/pixels, a click reveal, push/fade transitions, intermediate
and completed donut pixels, Previous/Restart and bounded autoplay. The demo remains
18 slides; the replay asserts that only four audience layers were mounted.

Headless assertion retries give pending native document and media work wall time to complete, including AVFoundation loading and playback transitions.

**XHTML (D10.1.4):** `test/html/xhtml_feature_gallery.xhtml` is a viewable
gallery with 27 live DOM/style checks and local CSS/JS/SVG assets.
`RadiantViewTest.LoadsXhtmlFeatureGallery` replays nine assertions, including
clicks, a text-field edit and a checkbox toggle. Run
`./test/test_radiant_view_gtest.exe --gtest_filter='RadiantViewTest.*Xhtml*'`
for gallery, HTML parity, HTTP MIME/redirect and Lambda-returned document
coverage. `HtmlParserTest.Xhtml*` checks parser edge cases;
`test/lambda/input_xhtml.ls` and its golden cover `input`/`parse`/HTML output
across execution tiers. Static rendering currently reports one startup
computed-border discrepancy in the gallery; interactive view checks pass.

For performance measurements, select a release host with `make build-release-compile`, then run `make test-radiant-baseline RADIANT_TEST_CONFIG=release_native`. The normal native runner build remains `debug_native`. `make run-radiant-baseline ARGS=--sequential` provides a serialized comparison without rebuilding.

| `--target` | Category | Binaries | Notable members |
|---|---|---|---|
| `library` | baseline, +1 script | 52 | `test/lib/test_*` (str, arena, gc_heap, mempool, url, font…), `test_rdb_gtest`, `test_avl_tree_perf`; runner contracts: `node test/test_test_run.js` |
| `radiant` | baseline and extended, +3 baseline scripts | 55 | baseline: native scene/map, clipboard, native source paths, native form values and document state (`test_radiant_input_value_gtest`), SVG hit geometry and length axes, clock, scroll, resource, editing-DOM-host, StateStore-host, DevTools-host, layout-host, PDF-export-host, speech-event-host, Scene3D physics and navigation event hosts, export-runtime-host and event-simulation-script-host providers, document integration (`test_radiant_document_gtest`: text/layout, controls, frames, audio, fullscreen), display lists, vector backend, paged media (`test_paged_media_gtest`), CSS cascade memory, animation/media, UI (`baseline,dtna,timeline`, `view`, `dom`), page/view/fuzzy and WPT CSS Syntax. Scripts: layout baselines (including WPT input-events), page snapshot, render visual. Extended: remaining WPT/editing runners |
| `input` | baseline, +1 script | 64 | mark builder/reader/editor, HTML, markdown, YAML, `test/css/*`, native document and Blob URL ownership (`test_input_dom_native_gtest`, `test_input_blob_url_gtest`), graph parsers, `test_input_model_gtest` (OBJ/MTL/glTF/A3D; fixtures in `test/input/model/`), `test_validator_input_gtest`. Script: `test/run_script_format_roundtrip.js` (six `lambda.doc.misc` writers; prose reader gaps currently fail) |
| `validator` | baseline | 3 | `test_validator_gtest`, `test_ast_validator_gtest`, `test_validator_path_reporting` |
| `lambda` | baseline and extended, +2 scripts | 44 | script-backed math roundtrips, runtime edit and forced-GC editing history and observer delivery (`test_editing_gc_gtest`), source-position bridge, DOM and script integration (`test_lambda_domnode_gtest`, `test_dom_range_gtest`, `test_css_dom_integration`, `test_css_dom_crud`), `test_serve_gtest`, `test_zip_gtest` (ZIP32/ZIP64, Word/JAR packages, 7z/tar/RAR/RAR5, quotas and ZIP writing), `test_lambda_gtest`, `_std`, `_errors`, `_proc`, `_repl`, `_concurrency`, MIR emission/ratchet/gc-stress, `test_js_gtest`, `test_ts_gtest`, `test_js_test262_gtest --prelim` (runs as `test_js_test262_prelim_gtest`). Scripts: `test/lambda/math/run_corpus.mjs` (baseline), `test/run_js_parity.mjs` (extended) |
| `extended` | extended | 9 | `test_interp_gtest`, `test_lambda_extended_gtest`, HTTP/network/online-view tests; Radiant core unit tests (`test_radiant_core_gtest`); runner aliases retain Doom, Photo View cases and the UI suites the `radiant` baseline does not run (`bold,editor,edit,hit-test,photos`) |
| `jube` | 3 baseline, 2 extended | 5 | `test_rb_gtest`, `test_bash_official_gtest`, `test_bash_run_gtest` (no build compiles these front ends, see `doc/dev/Lambda_Jube_Runtime.md`), `test_js_test262_gtest` (full), `test_node_gtest` |

## 3. Aggregate make targets

Window fullscreen controller/key tests and the windowless Lambda API probe run
in `test_radiant_document_gtest.exe`:

```sh
./test/test_radiant_document_gtest.exe --gtest_filter='WindowFullscreen*.*:RadiantFrameDelivery.Fullscreen*'
```

Physical-window replays require a desktop session and deliberately live outside
the headless UI fixture manifest:

```sh
./lambda.exe view test/native/fullscreen/window.ls --event-file test/native/fullscreen/window.json
./lambda.exe view test/native/fullscreen/window.ls --fullscreen --event-file test/native/fullscreen/startup.json
```

They cover DOM requests, idempotence, F11, Escape, startup, and native change
notifications. Multi-monitor/DPI, display removal, and platform focus behavior
still require native checks. Design: [Radiant Fullscreen](../vibe/radiant/Radiant_Design_Fullscreen.md).

| Target | Runs |
|---|---|
| `make test` | every suite except `jube`, and minus `test_radiant_online_view_gtest`. This is not `test-all`, despite what `make help` says |
| `make test-all` / `test-all-baseline` / `test-extended` | all suites / `--category=baseline` / `--category=extended`. `test-extended` also runs `dom-ui-run`. |
| `make test-lambda-baseline` | Lambda-owned `lambda` suite baseline (excludes `test_node_prelim_gtest`, `test_lambda_concurrency_gtest`, and `test/lambda/latex` script cases) |
| `make test-lambda-full` | the above, nine focused JavaScript GTest suites, LaTeX script cases, the input owner's baseline, WebSocket interoperability, concurrency, extended runtime, the four relocated unit suites, and the viewer memory replay |
| `make -C ../lambda-input test-input-baseline` | input-owned native library, parser, formatter, model, CSS, archive and offline network suites, including HTML, Markdown and YAML corpora |
| `make -C ../radiant test-radiant-baseline` | Radiant-owned native layout, rendering, media and host-interface unit suites |
| `make test-radiant-baseline` | Lambda-owned Radiant integration checks, layout suites, page snapshot, UI/DOM fixtures and render visual checks run through `test/test_run.js` within a shared worker budget; layout partials, skips and baseline verdicts are retained |
| `make run-radiant-baseline` | the same Radiant checks with no rebuild |
| `make test-layout-baseline` | layout baseline suites only |

The runner excludes `test/lambda/latex` script cases whenever it selects the
`baseline` category. Run them through `make test-lambda-full`, or directly with
`./test/test_lambda_gtest.exe --gtest_filter='AutoDiscovered/*/latex_*'`.
Uncategorized full-suite runs continue to include them.

Both layout baseline targets select their default categories from
`test.layout_baseline_suites` in `build_lambda_config.json`;
`LAYOUT_BASELINE_SUITES` can override the list for a focused run. The writing-modes
baseline records all 1,980 fixtures (1,600 full matches and 380 partials at
admission); partial scores remain visible and any recorded-score regression
fails the gate. The shared corpus's non-dynamic fixtures stay under
`data/baseline`, which Lambda's layout inventory excludes. Lambda runs the
script-driven, stateful and embedded-content cases from `data/baseline-js`,
including its nested `wpt/` fixtures. This keeps script execution with Lambda
under the project ownership split (**D9.1.1v4, D9.1.3v2**). Raw conformance is
still reported by `make layout`.

Focused targets agents commonly need (`make help` lists ~113; the Makefile has ~240):

- **Local Bible IME data:** `python3 test/ime/test_prepare_ime_scel.py` checks authored SCEL decoding, malformed input rejection, duplicate/loss accounting and imported-pack validation. `python3 utils/prepare_ime_scel.py fetch`, then `prepare` and `validate`, builds the local Bible pack from two pinned Sogou dictionaries. `prepare --with-base` merges it with the standard dictionary; add `--profile zh-Hant` for the Traditional union. The demo selects these unions by default, while UI fixtures retain explicit directory overrides. Downloaded and generated data remain gitignored; see [Chinese IME documentation](../doc/Lambda_IME_Chinese.md#optional-local-bible-dictionary).
- **IME dictionary dialog:** the demo’s **Dictionary…** button browses the active combined pack by Chinese word substring or indexed pinyin prefix, pages entries, and adds/deletes word/readings with atomic local persistence. `test/lambda/ime/dictionary_demo.ls` and `dictionary_demo_persistence.ls` run in the existing procedural IME golden group and cover paired full/abbreviation edits, pagination, validation, original weights, learned deletion, empty tables and persistence failures. `test/ui/ime_chinese_dictionary.json` is discovered by the Radiant UI baseline; it checks the real modal, literal search input, paging, edits after learning, validation, immediate conversion, re-addition, Escape/focus, overlay hiding and policy restoration without requiring ignored dictionary data. `ime_chinese_dictionary_search.json` checks word/pinyin switching, word deletion, clearing rejected searches, resetting pagination, and valid/empty-query recovery. See [demo customization](../doc/Lambda_IME_Chinese.md).
- **Chinese IME:** `python3 test/ime/test_prepare_ime_chinese.py` runs the offline version-1 data-contract checks. `python3 utils/prepare_ime_chinese.py fetch` acquires pinned sources; `prepare --compare` builds the locally ignored pack; `validate` performs full preparation checks. `python3 utils/generate_ime_han.py` checks the generated user-word matcher against the same pinned Unicode source and license (`--write` regenerates it). The procedural goldens in `test/lambda/ime/` are registered in `test_lambda_gtest`: `LAMBDA_EXEC_BACKEND=interp ./test/test_lambda_gtest.exe --gtest_filter='AutoDiscovered/*/ime_*:AutoDiscovered/*/proc_spelling_front_coded:AutoDiscovered/*/quoted_key_escapes'` (repeat with `jit`). They cover candidate segmentation/ranking/budgets and the M2 reducer: exact action traces, partial selection/undo, paging/highlight, Shift modes, punctuation, live fuzzy settings, commit-only learning, malformed overlays and an atomic persistence round trip. Persistence uses process-specific `temp/` directories and cleans up; settings remain separate. `quoted_key_escapes` checks S8.2.2v6 name decoding, including the punctuation backslash. `python3 test/ime/run_engine.py --executable <release-host> --tier jit --report temp/ime_chinese/m2/qualification-jit.json` runs the frozen 64-query full-pack baseline; repeat with `--tier interp`. The M3 UI fixtures `test/ui/ime_chinese_*.json` run in the Radiant baseline and cover all three editable surfaces, physical key cancellation, undo/cancel, OS takeover, popup clicks, settings and detached-target cleanup. Run one with `./lambda.exe view test/ui/ime_chinese.html --event-file test/ui/ime_chinese_popup.json --headless`; the installed-pack demo is `./lambda.exe view test/demo/ime/chinese.ls`. Native event-GC and copied-transport lifetime regressions live in `test_js_script_gtest` and `test_state_store_gtest`. M4 adds `traditional.ls`, a synthetic `fixture_hant` pack, the Traditional UI fixture, and 38 offline contracts including OpenCC conversion/provenance rejection. Prepare or validate it with `--profile zh-Hant`. `run_engine.py --profile zh-Hant` uses `heldout_zh_hant.json` and the frozen `baseline_zh_hant.json`; the first baseline is explicitly recorded into a new file with `--record-baseline` (existing files are rejected). The authored 32-case conversion fixture checks 38 target forms. `ranking_completeness.ls` checks complete exact/fuzzy readings against much higher-frequency abbreviations, separators, truncation and the default frequency floor. `ranking_limits.ls` also checks evidence priority and deduplication across routes. `session_page_size.ls` checks the seven-option default and explicit size nine. `ime_chinese_horizontal.json` checks one-line placement, 2x scaling, narrow wrapping, paging and clicking option seven. `session_caret.ls` and `ime_chinese_caret.json` cover pinyin Left/Right movement, insertion and deletion at the cursor, separator handling, converted-prefix offsets, candidate navigation and one-step undo on all three editing surfaces. `assert_preedit` accepts an optional code-point `caret`. `session_menu.ls` and `ime_chinese_menu.json` cover asymmetric syllable/letter steps, expansion, four-way responsive grid navigation, Up-from-first-row collapse with retained selection/caret, wheel scrolling and selecting beyond the old nine-item limit. `fixture_menu` contains 64 authored synthetic options. `ime_chinese_buttons.json` checks every demo control before and after focus, selected-button/status feedback, actual spelling/profile conversion, window/document enable precedence and inheriting an off window default. `ime_chinese_fuzzy.json` checks all 11 pair controls, retained on/off selections, live s/sh and z/zh word candidates from the authored `fixture_fuzzy` pack, preedit/focus and page-size preservation, panel dismissal, native-overlay suspension/restoration (including an expanded menu with a nonzero highlight), and scrolling at 2x on a narrow viewport. See [implementation evidence](../vibe/impl/Lambda_Impl_IME_Chinese.md).
- **Archive package:** `test/lambda/archive/` runs the archiver end to end over `file:` URLs into per-process folders under `temp/archive_test/`: pages, renderings (a child `lambda run` worker, PDF and thumbnails), search, the media and gallery engines over the fixture site `test/lambda/archive/site/` (regenerate its media with `python3 test/lambda/archive/site/make_media.py`), and the job service with cancellation. The demo's native replay is run by hand (`test/demo/archive/README.md`).
- **Readability conformance:** `./lambda.exe run test/lambda/readability/_corpus.ls` runs `lambda.doc.readability` over Mozilla's Readability.js test pages (default `ref/readability/source/test/test-pages`, git-ignored; `READABILITY_PAGES=<dir>`, `READABILITY_PAGE=<name>`) with the semantics of Mozilla's harness, and reports content, metadata and `readerable` per page. It must stay at 130/130; the golden `test/lambda/readability/pages.ls` covers synthetic pages whose expectations Readability.js produced. See [Lambda_Pkg_Readability.md §7](../vibe/Lambda_Pkg_Readability.md#7-verification).
- **Procedural generation:** the `test/lambda/procart` goldens run in `test-lambda-baseline`, and `ProcartTests.KeyedNoiseIsExactAcrossTiers` reruns `rng`, `noise`, `sample`, `geom`, `grid`, `lsystem`, `text`, `wfc`, `terrain`, field/adapters, native/reference parity and extension cases on interp, auto and jit. It also covers singleton matrix/reduce, returned N-D image reads, raw `u64` bitwise/shift carriers, dynamic negative-shift errors and erased Item/null comparisons. The noise fixture compares row-batched fields with point samples, including signed zero and empty/singleton axes; full ordered Poisson samples pin conservative coverage certificates and partial boundary cells. The showcase's model golden is `test/demo/procart/tests/procart_world.ls`, and `test/demo/procart/tests/world_events.json` replays its buttons (see that folder's README). Drawing grammar admission, adjustments, all nine primitives, rules and budgets have paired goldens under `test/lambda/procart/drawing_*.ls`; `ProcartDrawingTests.ExpansionAndAdmissionAcrossTiers` checks those and the mixed gallery model on interp/AUTO/JIT. `grammar_events.json` covers all four samples, native pixels, seed replay, depth controls, retained orbit and mobile. Plant architecture, shared-skeleton LODs, contextual development and the spatial turtle have paired `plant_*.ls` goldens; `ProcartPlantTests.ArchitectureAndDevelopmentAcrossTiers` checks those plus the saved Tree studio models on all three tiers. `trees_events.json` covers its four samples, growth/force/detail controls, leaf visibility, exact seed replay, retained orbit and mobile. Meadow composition and curved grass have paired goldens in the same directory; `meadow_events.json` checks the composed native scene, retained orbit, layers, seed replay and mobile layout. The Painterly page (a port of weimegan/painterly) has a pure golden for brushes, analysis and stroke plans (`test/demo/procart/tests/procart_painterly.ls`), a procedural golden for stamping and PNG encoding (`test/demo/procart/tests/proc/procart_painterly_paint.ls`), and `painterly_events.json` for its controls, seed replay and mobile layout. The Watercolor page (a port of the Washes engine as `lambda.procart.watercolor`) has a pure package golden (`test/lambda/procart/watercolor.ls`), a procedural golden for the simulation (`test/demo/procart/tests/proc/procart_watercolor_sim.ls`: replay, drying, edge darkening, granulation, tilt, rendering), a page-model golden (`test/demo/procart/tests/procart_watercolor.ls`) and `watercolor_events.json` for the self-painting studies, exact canvas seed replay, painting, controls and mobile layout. `python3 -I test/lambda/procart/oracle.py` checks the goldens' exact-tier values against an independent Python port of the RNG, noise kernels, samplers, grid generators, stochastic rewriting, Markov names, WFC and terrain; run it after any kernel change. `python3 test/lambda/procart/bench.py --exe <release exe>` times the `_bench_*.ls` scripts against their budgets (PG7.1 evidence counts only from a release build). Design: `vibe/Lambda_Pkg_Proc_Art.md`.
- **Paint package:** the `test/lambda/paint` goldens (`paint_core`, `paint_mypaint`, `paint_surface` for paper, tips, grain and angle jitter), the procedural `test/lambda/paint/proc` goldens (`paint_session`, `paint_stroke` for the in-place `var` procedures of PT7) and `test/lambda/proc/paint_painting.ls` (painting files) run in `test-lambda-baseline` through `test_lambda_gtest` (`--gtest_filter='*paint_*'`). `test/lambda/proc/native_var_proc.ls` covers `radiant.paint_stroke` and the native `var` protocol (D7.6.3, D7.6.4). `paint_core.ls` covers layers, sparse tiles, dab spacing, split strokes against whole ones (build-up and wash), non-compounding wash opacity, erasing, the sRGB round trip, the background and error contracts. Check it on interp, AUTO and JIT, with and without `LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1`. The native kernels have their own Radiant suite, `test/test_paint_gtest.cpp` in the sibling `radiant` checkout (`make -C ../radiant build/test/test_paint_gtest && ../radiant/build/test/test_paint_gtest`), which runs in `make test-radiant-baseline`. `paint_mypaint.ls` covers libmypaint-model brushes: default settings, distance and time spacing, keyed randomness, split strokes, smudge carried across batches and `.myb` import. `test/ui/paint/canvas_rect.json` (UI suite `paint`, script `test/demo/paint/tests/_canvas_rect.ls`) checks `dom.set_canvas_pixels_rect`: pixels land in place, invalid rectangles are rejected, a rotated canvas repaints in full and pointer-driven writes repaint only their region, compared with full renders under `RADIANT_DAMAGE_VERIFY=1`. `test/ui/paint/pen_input.json` (script `test/demo/paint/tests/_pen_input.ls`) drives a simulated pen and eraser through `event_sim`'s `pointerType`, axis and `samples` fields and checks the W3C pen fields and `dom.pointer_samples`. Radiant's `test/test_radiant_pointer_samples_gtest.cpp` checks the input batch's sample coalescing. `paint_pigment.ls` covers the pigment medium (KM colour of a film, blue over wet yellow mixing green, commuting deposit, drying, glazes over dried paint, lighting) and `paint_bristle.ls` the bristle brushes (state layout, depletion along a stroke, split strokes, keyed placement, pickup, pigment trails); `proc/paint_pigment_session.ls` paints an oil session (mixing in place, a lit frame, drying, undo, bristles fed in batches, pigment painting files). `proc/paint_wet_reference.ls` supplies fixed-sheet reference values for Radiant's wet-step test; `proc/paint_wet_step.ls`, `proc/paint_wet_layout.ls` and `proc/paint_wet_deposit*.ls` cover native/reference parity, variable pigment counts, both numeric lanes, in-place snapshots and dry transfer; `proc/paint_wet_stroke.ls` and `proc/paint_wet_bristle.ls` cover wet dabs and bristle trails, split batches and copy-on-write snapshots; `proc/paint_wet_present.ls` and `proc/paint_wet_session.ls` cover wet presentation, direct drying, live steps, dirty frames and history. `test/ui/paint/watercolor.json` replays watercolor in the demo. Radiant's `test_paint_gtest` covers the engine's pigment, bristle and wet-step kernels, and its disabled `ThroughputMeetsTheBudgets` case (`--gtest_also_run_disabled_tests` on a `PROFILE=release` build) measures dab throughput. `proc/paint_session.ls` covers the interactive session (strokes fed in place in batches, snapshots taken before a feed, dirty-rectangle frames, stroke undo and redo, the history budget, paper colour and texture, wash batches, brush adjustment); `proc/paint_stroke.ls` checks the whole-stroke `paint.stroke(var layer, …)` against `stroke_step`. The `lambda demo paint` app has its own replay, `test/ui/paint/demo.json` (see `test/demo/paint/README.md`), and `RadiantViewTest.DemoCommandLaunchesCatalogAndPreservesViewerOptions` launches it. `lambda.image`'s brush uses the same engine, so brush changes also run `test/lambda/image_stroke_step.ls`, `image_paint.ls`, `proc/image_tile_storage.ls`, the `test/lambda/editor/photos_*` goldens and the Photos replays `test/ui/photos/{brush_preview,brush_fit_scale,painting,retouch_actions}.json`. Design: `vibe/Lambda_Pkg_Paint.md`; progress: `vibe/impl/Lambda_Impl_Paint.md`.
- **Math source formatting:** `node --test test/lambda/math/source_format.test.mjs` checks LaTeX/AsciiMath compatibility goldens, package/runtime routes on all execution tiers, forced GC, CLI conversion and procedural output. Set `LAMBDA_MATH_FORMAT_EXE=./lambda-cli.exe` to check the runtime-only host. MathML conversion/layout integration has its separate `test/lambda/math/mathml.test.mjs` runner; `node --test test/lambda/math/asciimath.test.mjs` checks Markdown AsciiMath rendering.

- **PDF export across input formats:** `python3 test/pdf_export_corpus.py --manifest test/pdf_export_formats.json` checks representative viewer routes. Use repeated `--root` arguments for corpus sweeps, `--extensions` to select suffixes, and `--resume` to retry failed or unfinished cases. The runner snapshots its executable/package tree, checks PDF offsets/stream lengths/page trees, and rasterizes every page with Poppler. Reports and failure diagnostics go under `temp/pdf_export_corpus/`; successful PDFs are discarded unless `--keep-pdfs` is set. `test/pdf_export_expectations.json` pins documented malformed-input errors and the seven-page RPD oracle. Structural/raster success does not assert browser pixel parity; `test_pdf_render_visual_gtest` provides focused visual checks.

- **PDF output roundtrip:** `GTEST_FILTER='PdfOutputRoundtrip.*' node test/test_run.js --include-test=test_pdf_render_visual_gtest` loads source PDFs recursively under `test/`, including linked `test/pdf` and LaTeX references, and regenerates every page through paged intake and the Lambda writer (S2.6.6v3). This bypasses the unpaged byte-copy route. Python 3 and Poppler (`pdfinfo`, `pdftoppm`) are required. Checks cover page count, every page's boxes/rotation, cross-reference offsets, stream lengths/decompression, and independent rasterization at 128 pixels. An explicitly malformed PDF fixture has a sibling `.pdf.reject` file containing the expected diagnostic. The independent reader must reject it, and the exporter must leave a fresh destination absent and preserve an existing destination. Generated `output`/`results` directories are excluded; artifacts use each worker's `temp/pdf_roundtrip/`. Valid unsupported documents fail instead of being skipped. This includes the 183-page `b-format.pdf` and 408-page `essay.pdf`, so a full roundtrip sweep costs more than the four-page import visual sample. The five original failures now have parser/font/image fixes: linearized trailers, legacy embedding flags, packed/16-bit colour samples and predictors, Indexed/DeviceN/Lab colours, JPEG2000, CCITT and generic-region JBIG2. Symbol-dictionary/text/refinement JBIG2 and general PostScript calculator procedures remain unsupported; new unsupported fixtures still fail the sweep.

- **PDF visual/export gate:** build the host first, then use `make test-pdf-render`. The PDF executable belongs to `input / baseline`; it is separate from the Radiant baseline. The shared runner uses eight case workers, capped by the shared CPU budget, each with its own scratch directory under `temp/`; saved case results include `workspace`. `LAMBDA_PDF_TEST_JOBS=1` serializes execution. Cases are balanced into GTest batches of at most 16, reusing modules across cases; `LAMBDA_PDF_TEST_BATCH_SIZE=1` restores a separate process per case. Every assigned case must appear exactly once in the report; crashes and incomplete reports fail the affected batch. On POSIX, each batch lazily starts a persistent `render-batch --export` process: ordinary PNG/SVG/PDF comparisons, including explicit viewport dimensions, and imported-page renders reuse the UI host between render jobs, and PDF exports retain their package cache. Script pages still own a runtime per document. Document state is retired after each job. Paged-option and CLI rejection checks keep their ordinary command route. `LAMBDA_PDF_BATCH=0` selects ordinary commands for a control run; Windows retains that route. FO/native fixtures, gradient kinds and discovered PDF-import fixtures are separately scheduled while preserving their full inner matrices. Each import fixture rasterizes its reference pages in one Poppler invocation. Case subprocesses default their compiler-worker limit to the inherited CPU budget; an explicit `LAMBDA_MODULE_AST_THREADS` setting is preserved. `GTEST_FILTER='PdfImportVisual.*' node test/test_run.js --include-test=test_pdf_render_visual_gtest` runs the import corpus with scheduling. Baseline readers and partial updates use a file lock so workers retain other fixtures; `--update-baseline` keeps the original whole-corpus regression check and single replacement. `GTEST_FILTER='RenderOutputParity.Pdf*' node test/test_run.js --include-test=test_pdf_render_visual_gtest` selects cases while keeping worker scheduling; `make test-pdf-render ARGS='--gtest_filter=RenderOutputParity.Pdf*'` retains direct GTest execution. Export pixel checks require `pdftocairo` and `rsvg-convert`. When their compatible Poppler GLib/Cairo and librsvg libraries are available, independent readers run in process; otherwise the CLI route remains. Generated self-contained PDF exports reuse independent rasterizations only after full source-byte and density equality, within 32 entries / 32 MiB; `LAMBDA_PDF_RASTER_CACHE=0` disables this reuse. SVG resources are read afresh. Diagnostic PNGs use fast lossless compression. Separate controls compare library and CLI pixels exactly and exercise file replacement, density, missing and invalid sources. PDF import corpus references use `pdfinfo`/`pdftoppm`, and searchable text checks require `pdftotext`. Performance measurements require `make build-release-compile` followed by `make test-pdf-render PDF_TEST_CONFIG=release_native`. `RADIANT_TEST_EXECUTABLE` selects a frozen host for worker runs.

- **GPU analytic particles (D9.4.5):** `Scene3dTest.ParticlesGpuAnalytic*` covers plane/sphere sweeps, response, world frames, history exhaustion/reuse, edits and context recovery. `ParticlesBridgeAnalyticCopiesDeviceCollisionStateAcrossReplay` and the registered `ParticlesGpuAnalyticCollisionRendersCopiesAndRecoversItsDeviceState` View fixture exercise copied samples through Lambda/JS; repeat the bridge with AST/MIR × interpreter/JIT/auto and forced/poisoned GC. See [the native profile](../doc/Lambda_Packages.md#native-gpu-analytic-particle-collisions).
- **Retained import/task realm ownership (D8.3.5 / S13.3.1v2):** `ScriptImportOverlayTest.*` in `test_gc_heap_gtest` checks live direct/transitive import identity and fail-closed retained lookup. `InputScriptCacheTest.PrebuiltImportsPromoteThroughExecutionOverlay` covers called subscript-key inference. The existing `dom_iframe_task_render` UI fixture parks a document task from JS before close; it must exit cleanly as cancellation joins the task before realm reset. Keep the slide cleanup reproducer under supported ASan when changing this order.
- **Scene3D runtime (D9.4.5):** native `Scene3dTest.Runtime*` cases verify shared animation/physics timing, bounded retained debt, live budget edits, exact visual sampling, pause/step/time scale, fractional clock handoff and teardown. `RuntimeCommandsCoordinateNativeServices` in the View case inventory loads `test/scene3d/runtime.html` and its event file to exercise `lambda.scene.runtime` through real Lambda/JS calls, capabilities, seek/reset and repeated captures. Run the same CLI fixture with `LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1` for the precise-root handoff check (D6.3.3). See [runtime controls](../doc/Lambda_Packages.md#live-runtime-controls).
- **Capsule physics (Scene3D M2):** `test_physics_gtest` covers analytic mass/inertia, vertical/horizontal floor contacts, round-shape sensors, segment-interior box contacts, rotated exact point/ray queries and rejected edits. `Scene3dTest.CapsuleDescriptorEditsRetainNativeMotionAndRuntime` checks live authored edits through the renderer. `test/lambda/physics/capsule.ls` and its golden cover both shared authoring forms, batch settling, surface queries versus AABBs and invalid dimensions; run it with `LAMBDA_EXEC_BACKEND=interp` and `jit`, optionally with forced/poisoned GC. These cases do not qualify convex meshes, casts or CCD; see [physics profiles](../doc/Lambda_Physics.md).
- **Shape queries and first CCD profile (Scene3D M2):** `test_physics_gtest` checks exact overlaps, sorted/capacity-limited all-hit queries, translation casts and single-sphere CCD. Independent rotated slab/reflection and triangle face/edge/vertex oracles cover geometry; remaining time, force application, relative motion, gravity, event publication and faulted reads cover stepping. `test/lambda/physics/casts.ls` and `ccd.ls` have paired goldens for all three execution tiers with forced/poisoned GC. Live cases `ShapeQueriesReturnSortedHitsAndKeepTheSceneClock` and `CcdSphereStopsAtThinWallAndLiveEditsKeepTheClock` cover the real bridge and retained body edits. Broader nonsphere/rotating CCD remains outside the delivered profile; see [CCD coverage](../doc/Lambda_Physics.md#continuous-collision-detection).
- **Joint constraints (Scene3D M3):** `PhysicsJointTest.*` and `PhysicsJointIsland.*` cover frame locks, an independent implicit-spring recurrence, parallel-axis motor inertia, limits, connected collision policy, break wrenches, retained edits and chain sleep/wake. The paired `test/lambda/physics/joints.ls` covers all authored joint kinds and forward metadata references. `JointMotorsEditsAndBreakEventsRetainTheSceneClock` checks the real bridge/event queue with forced/poisoned GC; `Scene3dTest.JointEditsRetainMotionAndRejectInvalidFramesWithoutReplacingTheWorld` checks native retained-world edits. See [joint profiles](../doc/Lambda_Physics.md#joints); pushing/future-motion and joint/CCD coupling remain pending, with current capsule/ragdoll profiles listed below.
- **Convex physics (Scene3D M2):** `PhysicsTest.Convex*` covers hull topology, tetrahedral full inertia, primitive/hull rest, rotated contact/sensor response, source ownership, invalid edits and closest-point witnesses against analytic oracles; seeded point clouds check rotation/scale/order invariance. `test/lambda/physics/convex.ls` has a paired golden for nested/flat authoring, batch rest, queries and errors, and runs on both interpreter and JIT with forced/poisoned GC. `Scene3dTest.ConvexEditsOwnGeometryRetainSleepingStateAndRejectInvalidClouds` covers semantic geometry comparison and retained native state. The registered `ConvexSceneEditsPreserveStateAndQueryWitnesses` View fixture checks the real Lambda/JS bridge, edits, witnesses, captures and capabilities. These cases cover inline convex solids; general casts and CCD remain pending.
- **Mesh environments (Scene3D M2):** `PhysicsMeshTest.*` covers convex rest, flat seams, concave gaps, sidedness, rotated/moving platforms, heightfield tessellation, owned buffers, topology/work quotas and rejection. A seeded flat Moller–Trumbore oracle checks BVH rays and pruning; a dense grid checks bounded resting manifolds. `test/lambda/physics/mesh.ls` and its paired golden cover nested/flat/text authoring and metadata on both tiers. `Scene3dTest.SurfaceEditsKeepSleepingBodiesAndRejectInvalidGeometryAtomically` checks native retained state; the registered `MeshAndHeightEditsRetainMotionAndRefreshQueries` View fixture checks actual bridge edits and capability flags under forced/poisoned GC. Sharp crease-fan smoothing, dynamic concave meshes, general casts and CCD remain outside this profile.

- **Scene3D pictures (SH8):** `test/lambda/scene3d/picture.ls` + `.txt` covers the package rules. `make -C radiant test-scene3d-picture LAMBDA_ROOT=..` replays `radiant/test/fixtures/scene3d/picture.ls`: a sampling material reads a picture's centre, edge and 1×1 mip level, its content stays out of the view, it recovers from context loss, it works without mipmaps, and five invalid scenes are refused.
- **Scene3D geometry attributes (SH9):** `test/lambda/scene3d/geometry-attributes.ls` + `.txt` covers the package rules. `make -C radiant test-scene3d-geometry-attributes LAMBDA_ROOT=..` replays `radiant/test/fixtures/scene3d/geometry-attributes.ls`: two instances read three per-vertex streams and two instance-data streams, so a misplaced lane or location changes their colours; it recovers from context loss and refuses four invalid scenes. `ModelInputTest.SceneAsset*ApplicationAttributes*` in `lambda-input/build/test/test_input_model_gtest` covers glTF `_NAME` import, the glTF/GLB round trip and partitioned large meshes.
- **Scene3D shader light inputs (SH10/SH11):** `test/lambda/scene3d/shader-light-inputs.ls` + `.txt` covers the package rules for `shadow-input:'cascaded'` and `environment-input`. `make -C radiant test-scene3d-shader-cascades LAMBDA_ROOT=..` replays `shader-cascades.ls`: shadows and lit ground in both cascades, context-loss recovery, the inactive profile under a single-map light, and a refused array. `make -C radiant test-scene3d-shader-environment LAMBDA_ROOT=..` replays `shader-environment.ls`: sharp and diffuse reads of a direction-coloured environment, capture isolation, context-loss recovery, no environment, and a refused host name.
- **Scene3D postprocessing:** `test/lambda/scene3d/postprocessing.ls` + `.txt` covers the pure schema and diagnostics. Native units cover HDR bloom/identity, FXAA edge filtering, color domains, target resize/reuse and failed-program rollback. `Scene3dTest.PostprocessingUniformTracksAndTemplateEditsRetainNativeResources` replays the typed uniform, one-shot clip, template update, context recovery and unchanged-frame fixture under `test/scene3d/`.

- **Scene3D root translation:** `AnimationCore.RootTranslation*` checks in-place poses, repeat/reverse/ping-pong intervals, finite completion, copied cumulative totals, masks, pause/schedules, seek epochs, cubic sampling and arithmetic/work rejection. Live `Scene3dTest.ExtractedRoot*`, `RootTranslationSnapshots*` and `Scene3dAgentTest.RootTranslationSnapshots*` cover retained edits, precise-root snapshots, silent controller seeks and the Lambda/JS bridge. The [bounded extraction profile](../doc/Lambda_Packages.md#native-root-translation-extraction) supplies the separate physical capsule profile; rotation support remains pending.
- **Scene3D animation markers:** native `AnimationCore.Markers*`, `ReverseAndPingPongMarkers*`, `ScheduledPausedAndFinishingActions*`, `BlendedMarkerThreshold*`, `CrossfadeMarkerSelection*`, `TimelineRecords*`, `MarkerAdmission*`, `CompatibleMarkerEdits*` and `CopiedMarkerRecords*` cover crossing oracles, queue admission, partitioned fades and callback release. Live `Scene3dTest.AnimationMarker*` / `AnimationCompletion*` and `QuietAnimationReconstruction*` cover owned declarations, queued JS provenance, compatible edits, silent seeks and dense replay admission. Run live controls in JS AST/MIR with forced/poisoned GC. See [the event contract](../doc/Lambda_Packages.md#native-animation-markers-and-timing-events).
- **Scene3D animation reconciliation:** `AnimationCore.StagedPlaybackTransfer*` checks native clock/order/schedule/mask transfer. `Scene3dTest.CompatibleAnimationDeclaration*`, `AnimationReconciliation*` and `AnimationControllerEdits*` cover staged source/pose failures, peer retention and tick admission. `Scene3dAgentTest.AnimationTimingSnapshots*` checks precise rooted copies; `Scene3dTest.AnimationTimingBridge*` exercises the thin Lambda binding through JS.
- **Scene3D animation layers:** `AnimationCore.ChannelMasks*`, `ReferencePoseLayers*`, `ReferenceQuaternionDeltas*`, `InvalidLayerUpdates*` and `AdditiveReferences*` cover action/mask weighting, copied references, local quaternion order and atomic rejection. `Scene3dTest.AnimationMaskedReferenceLayers*` checks visible pixels/context recovery and source invalidation; `AnimationLayerDescriptions*` checks native description admission. The pinned mixer/interpolation oracles remain the compatibility gate.
- **Scene3D HDR output:** `Scene3dTest.MultisampledHdrTargetsResolveUnclippedRadianceAndRejectFeedback`, `HdrOutputPreservesAlphaBackgroundAndSteadyResources`, and `HdrOutputToneMapsEachCoveredSampleBeforeDisplayResolve` in the native unit target cover HDR sampling, feedback/stale handles, alpha, retained camera frames, context loss and per-sample tone mapping. The existing PBR oracle and transparent/instancing View cases remain the integration gate.

- **Hamster demo:** `test/lambda/scene3d/hamster.ls` + `.txt` checks module topology, ramps, curved waypoints, builder history, autonomous care, growth, and save validation on interp/auto/jit. `hamster_exclusion.ls` + `.txt` adds shared-destination/opposing traffic, six residents, body clearance, yielding, spawn capacity, and legacy-save separation. `hamster_furnishings.ls` + `.txt` checks room contents, activity services, placement limits, history, legacy saves, and occupied module evacuation. `Scene3dTest.Hamster*` replays `test/demo/hamster/tests/` for editing, furnishing tabs and inventory removal, keyboard deletion, detailed bodies, visible pixels, native input, care/adoption, persistence, mobile sizing, and teardown. See [Hamlet](demo/hamster/README.md).
- **Aquarium demo:** `test/lambda/scene3d/aquarium.ls` + `.txt` covers the native builder model on interp/auto/jit. `Scene3dTest.Aquarium*` replays `test/demo/aquarium/tests/` for visible pixels, animation, retained edits, physical dragging, history, JSON save/load, mobile layout, and teardown. See [Aquarium](demo/aquarium/README.md).
- **Scene3D:** `make test-scene3d` filters the Scene3D cases in `test_radiant_view_gtest.exe`, then runs the separate native unit target. View launches `lambda.exe view --headless --event-file ... --event-result ...` for the scene/page integration cases and negative event-sim controls listed in the case inventories. `test_scene3d_unit_gtest.exe` covers native math, shader, allocator, ownership, GC and gaming-runtime behavior. The integration cases and controls run and report within Radiant View; native units remain a separate Radiant baseline target. Integration scenarios live in `test/scene3d/events/`, with an explicit case/event inventory in `test/scene3d/cases.inc`; negative controls live in `test/scene3d/contracts/`. Each CLI run uses the shared View launcher: logs, phase timings and structured assertion results go under `test_output/radiant_view/`, and scratch artifacts use the isolated launch workspace under `temp/` (reported by `scene3d_artifacts`). The harness checks process exit, the complete event inventory and every assertion result. Native graphics access is required; missing graphics fails rendered tests. `RADIANT_TEST_EXECUTABLE` can select another host executable. Imported OBJ/MTL/glTF/A3D models and fixed-time playback are covered by `test_input_model_gtest` and `Scene3dTest.ImportedAssetGalleryRendersTexturedObjAndPlaysGltfAndA3dClips`; STL, PLY, meshopt and the texture-transform/emission/punctual-light extensions, plus glTF/GLB export, by `test_input_model_gtest` and `test/lambda/scene3d/formats.ls`; point, spot and emissive shading by `Scene3dTest.PointSpotAndEmissiveLightsShadeLambertSurfaces`; shader materials, `instance-count`/`instance-data`, uniform tracks, program retention and shader diagnostics by `Scene3dTest.ShaderMaterialPlacesInstancesAnimatesUniformsAndKeepsItsProgram` (`test/scene3d/shader-material.ls`) and the package validator by `test/lambda/scene3d/shader.ls`; GPU simulations (fixed steps, state kept across uniform re-renders, restart on rewind, joint multi-output passes, diagnostics) by `Scene3dTest.GpuSimulationStepsKeepsStateAcrossUniformRerendersAndRestartsOnRewind` (`test/scene3d/simulation.ls`) and `test/lambda/scene3d/simulation.ls`, coupled simulations (samplers naming later simulations, time-ordered steps) by `Scene3dTest.CoupledSimulationsSampleLaterOnesAndStepInTimeOrder` (`test/scene3d/simulation-coupled.ls`), postprocessing targets (one writer, later readers, mips, fixed sizes, refusals) by `Scene3dTest.PostTargetsAreWrittenOnceAndSampledByLaterEffects` (`test/scene3d/post-targets.ls`) and `test/lambda/scene3d/postprocessing.ls`, target options (one-sample scenes and their `sampler2D` depth, chains that replace the scene, pictures without depth) by `Scene3dTest.OneSampleScenesKeepHardEdgesAndReplacingChainsLeaveNoSilhouette` (`test/scene3d/target-options.ls`) and `test/lambda/scene3d/antialias.ls`, SH18 after-view pictures by `test/scene3d/after-view.ls` and `test/lambda/scene3d/after-view.ls`, the multi-target draw by the native `RecordTargetsTakeEveryOutputOfOneDrawAndRejectFeedback`; the Butterflies demo by `Scene3dTest.ButterfliesSwarmFliesAndSlidersRetuneOneWing`; the viewable fixture is `test/scene3d/imported-assets.ls` with resources under `test/demo/scene3d/assets/loading/`. The demo collection index and breadcrumb round trips have desktop and mobile replays in `Scene3dTest.Scene3dCollection*`. Package goldens live in `test/lambda/scene3d/`; page, sizing and texture fixtures live in `test/scene3d/`. Phases II/III add [selected WebGL2/Three.js and shared animation fixtures](webgl/README.md) in `test/webgl/` and the pinned gallery under `test/demo/scene3d/`. Standard (metallic-roughness) materials and tone mapping are checked against Three.js r186 by `CHROME_HEADLESS_SHELL=... sh test/scene3d/oracle/run.sh`, which renders the `test/scene3d/mod_pbr.ls` cases (texture maps, the room environment and shadows among them) natively and in Chromium and requires 99% of channel samples within 8 levels; `StandardMaterialsMatchThreeJsMetalnessRoughnessGrid`, `StandardMaterialMapsMatchThreeJs`, `StandardMaterialsMatchThreeJsRoomEnvironment`, `DirectionalShadowsMatchThreeJsAndSurviveCameraMoves` and `SpotShadowsMatchThreeJs` pin oracle-agreed pixels in CI. The textures and `pbr.gltf` come from `test/scene3d/assets/pbr/_generate.py`. Cached graph/grid navigation is covered by `Scene3dTest.Navigation*` and `Scene3dTest.TypedNavigation*`, including `test/scene3d/navigation.html`, typed `navigation-rerender.ls` with its paired golden, transaction rollback, generations, graphics recovery and every-allocation GC. Pure graph/grid/surface path goldens live under `test/lambda/navigation/`; `surfaces.ls` covers projection, partial endpoints, grounded ramps, filters and work budgets. Native `NavigationMeshTest.*` adds independent maze/domain and scale controls; `Scene3dTest.SurfaceNavigation*` covers cached/live mesh assets. `NavigationBakeTest.*` checks whole-cell radius/headroom/step clearance, tiny holes, stacked levels, a seeded rectangle oracle and compatible world queries. Paired `navigation/baking.ls` and `Scene3dTest.BakedNavigation*` cover the pure/cached cell-bake profile; `Scene3dTest.NavigationGeometry*` checks authored CPU source snapshots without GPU projection. `Scene3dTest.NavigationBakeJobs*` covers paused background publication, cancellation, retained-job/work quotas, stale source/settings/root identities, graphics recovery, equivalent typed redraws and JSON save/reopen, including empty domains and signed-zero settings. `NavigationDirtyTileTest.*` compares added/removed obstacles, tile seams, stacked headroom, boundary walls, source multisets, empty domains, budgets and seeded edits against full bakes. `Scene3dTest.DirtyNavigation*` checks live tile reuse, released-base ownership, stale/settings rejection, tile exhaustion and retained raw-cell quotas, including empty published graphs. Its fixtures are `navigation-jobs.html`, `_navigation_jobs_client.js` and paired `navigation-jobs-rerender.ls`. `navigation/archive.ls` validates compiled-cell imports and metadata; `JsInterpreter.ResidentLambdaAstExports*` checks native imports of initialized T0 modules and retained satellite callbacks (**D8.3.2 / D8.3.5**). `NavigationBakeRegionTest.*` and paired `navigation/polygons.ls` cover convex partitioning, partial-edge portals, grounded steps, ceiling/area boundaries, empty/import/profile identity, scale and source order, budgets, plus seeded independent grid reachability and sampled route containment. `Scene3dTest.PolygonNavigation*` checks background publication, profile generations, graph quotas, saved-cell reopen and graphics recovery. API details are in `doc/Lambda_Navigation.md`.
- **Lambda DOOM:** `./test/test_lambda_gtest.exe --gtest_filter='DoomDemoTests.*'` compares the demo's rules/resources once on the selected default backend (AUTO unless overridden; D8.3.2). `./test/test_radiant_view_gtest.exe --gtest_filter='RadiantViewTest.Doom*'` runs the effects/input/audio probes and six native gameplay/episode/lifecycle replays with forced GC, freed-memory poisoning and tracked close checks. These Radiant View tests run through the `test_radiant_view_doom_gtest` alias in `make test-extended` (`--target=extended` in the Node runner), outside `make test-radiant-baseline`; shared CSS 3D regressions remain in the baseline's Radiant View target. Canonical fixtures and goldens live in [`test/demo/doom/`](demo/doom/README.md).
- **GPU compositor parity (manual):** `test/scene3d/compositor/` holds six live-window pages (scenes between text, under opacity, transformed, clipped, and at capped densities, and WebGL canvases) for `RADIANT_PRESENT_CHECK=1` (live windows composite by default; `RADIANT_GPU_COMPOSITOR=off` for the CPU path). No gtest runs them: compositing needs a visible window. Expected outcomes and the command are in [their README](scene3d/compositor/README.md).
- **Midtown demo (S12.1.5v2/D9.5.6):** paired `test/lambda/scene3d/midtown.ls` / `.txt` checks the procedural city, car dynamics (launch, braking, cornering, a wall hit, a ramp jump), a simulated minute of lane-keeping traffic, pedestrian dodging, the courier cycle, camera rigs and scene validation on interp/auto/jit. Registered `Scene3dTest.Midtown*` replays [the desktop and mobile controls](demo/midtown/README.md), including the garage, paint selection and engine audio, with native render stats and pixel changes.
- **Skymaster gear demo (S12.1.5v2/D9.5.6):** paired `test/lambda/scene3d/skymaster.ls` / `.txt` checks mirrored kinematics, touchdown, tick-aligned seeks, clips and cameras on interp/auto/jit. Registered `Scene3dTest.Skymaster*` replays [desktop and mobile controls](demo/scene3d/skymaster/README.md), native playback, all six views, display modes, retained pixels and breadcrumb navigation.
- **Scene3D particle rotation:** `Scene3dTest.Particles*Rotation*` checks three-axis interpolation, live edits, affine births, retained buffers, offset-geometry bounds, shadow silhouettes, replay/templates and recovery. Registered `Particles*RotationCurvesRenderAndCopyAcrossReplayAndRecovery` page cases use `scene3d/particles-cpu.html`; bridge copies also run across JS AST/MIR and Lambda interpreter/JIT/AUTO. Ownership: **D5.5.2 / D6.3.3**.
- **Scene3D particle noise:** `Scene3dTest.Particles*Noise*` checks fixed numerical oracles, temporal/sequence keys, local/world acceleration, collision response, compatible insertion/removal, bounds/pixels, replay/templates, variable-tick recovery, retained lifetime admission and finite GPU history. `ParticlesGpuNoiseCopiesSeededMotionAcrossRecoveryAndSeek` exercises the live View bridge using `scene3d/particles-cpu.html`. Fixed-step ownership: **D10.1.7 / D5.5.2 / D6.3.3**.
- **Scene3D particle color/opacity:** `Scene3dTest.Particles*Color*` covers shared RGB/opacity curves, copied samples, continuous edits, templates/replay/recovery, CPU/GPU depth ordering, padded and maximum slots, opaque/masked coverage and alpha-tested shadows. The sixteen-key row and rejected-peer particle controls cover the extended pose format. Registered `ParticlesColorOpacitySortsCpuAndGpuAcrossRecoveryAndReplay` uses `scene3d/particles-cpu.html`; ordering has no ordinary particle readback. Ownership: **D10.1.7 / D5.5.2 / D6.3.3**.
- **Scene3D particle texture sheets:** `Scene3dTest.Particles*Sheet*` checks numeric lifetime/FPS frames, seeded subranges, drop/recycle keys, atlas pixels, UV1/material-transform order, filtering inset, masked-shadow invalidation, depth ordering, affine world/template/replay/recovery state, maximum cells/storage and malformed/retained-lifetime admission. The rejected-peer control also retains committed frame/grid. `ParticlesBridgeSheet*` copies frames/grid across JS AST/MIR × Lambda interpreter/JIT/auto with forced/poisoned GC. Registered `ParticlesTextureSheetsVisitCpuAndGpuAtlasFramesAcrossReplayAndRecovery` uses [the shared fixture](scene3d/particles-cpu.html). See [the bounded contract](../doc/Lambda_Packages.md#particle-texture-sheets), **D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**.
- **Scene3D particle velocity curves:** `Scene3dTest.Particles*Velocity*` checks independent gravity/drag values, fixed-step transport, key/edit/removal semantics, simulation axes, visible bounds, retained bounce/slide impulses, noise, padded/maximum rows, templates/replay/recovery, actual variable-tick partitions, finite history and rejected phases. Shared `ParticlesGpu*LongRunRoundoff*` covers accumulated motion bounds for transport, noise and analytic collision. `ParticlesBridgeVelocity*` checks copied combined velocity through JS AST/MIR × Lambda interpreter/JIT/auto with forced/poisoned GC. Registered `ParticlesVelocityCurvesDriveCpuAndGpuMotionAcrossReplayAndRecovery` uses [the shared fixture](scene3d/particles-cpu.html). See [the native contract](../doc/Lambda_Packages.md#particle-velocity-over-life-curves), **D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**.
- **Scene3D spawn commands:** `Scene3dTest.Particles*SpawnCommands*` covers the procedural bridge; `Scene3dAgentTest.Particles*SpawnCommands*` uses the existing initialized native-API evaluator for coordinate, budget, ticket, capacity, paused/automatic wake, contact-depth, pending-owner, template/replay/context and maximum-storage controls. CPU/GPU live view flows each register 20 events. Payloads and pending requests are native copies; shared command receipts describe admission separately from particle completion. The shared command and animation-command neighbors cover the promoted name reader and existing queue semantics (**D5.5.2 / D6.3.3 / D9.5.6**; Scene3D §3.2/M6).
- **Shared decoded audio:** `./test/test_audio_player_gtest.exe` covers owned PCM, native budgets, channel/rate conversion, render partitions, pinned WPT MP3/FLAC fixtures (`./setup-test.sh`) and macOS AAC decoding. `RadiantDecodedAudio.*` in the document runner covers document voices, activation, quotas, overlap with MIDI/speech, first-frame/realm clocks, teardown and device retirement. `test/ui/audio_shared_bus.json` is a baseline UI flow through existing JavaScript/Lambda host calls and virtual offline time. Native codec services may require ordinary macOS service access; no output device opens in these offline cases (**D5.5.2 / D11.3.1**, Scene3D §9).
- **Scene3D spatial audio:** `Scene3dAudioTest.*` in the scene runner captures independent stereo/2D/3D panning, distance/cones, Doppler units, exact animation frames, physics/presentation timing, template/context continuity, clip/source limits and shared storage, stale tickets, transport, output activation and teardown/device retirement. `test/ui/scene3d_audio.json` runs the thin package procedures through the live JS/Lambda bridge with copied opaque counters and virtual offline PCM. See the [native audio contract](../doc/Lambda_Packages.md#native-scene3d-clips-and-spatial-sources) (**S4.9.1 / D5.5.2 / D6.3.3 / D9.5.6 / D11.3.1**).
- **Scene3D bus/DSP graphs:** `NativeAudioGraph.*` in the decoded-audio runner covers parent/send sums, solo/mute, native bounds/cycles/stale plans, independent filter/EQ/compressor/limiter signals, sample-exact delay tails, history edits, render partitions and the actual device-mix kernel. Scene/host cases cover rejected peer edits, route continuity, frame-pending tails, MIDI voice retirement and activation. `test/ui/scene3d_audio_graph.json` exercises live authored controls and copied graph metadata through the package bridge. See the [native graph contract](../doc/Lambda_Packages.md#native-scene3d-bus-routing-and-dsp) (**D5.5.2 / D6.3.3 / D9.5.6 / D11.3.1**).
- **Scene3D sample cues:** `NativeAudioCues.*` covers callback contention, same-sample ordering, bounded history and exact wide frames. `Scene3dAudioTest.*` covers deadline partitions, transport sequences/retries, late policies, atomic peer/voice admission, retained assets, activation, scene pause/scale/step, reset/removal and template/device/graphics recovery. `test/ui/scene3d_audio_cues.json` exercises the imported API and copied BigInt receipts under virtual time. See the [cue contract](../doc/Lambda_Packages.md#native-scene3d-sample-time-cues) (**D5.5.2 / D6.3.3 / D9.5.6 / D11.3.1**, proposal §9.2).
- **Scene3D offline audio jobs:** `Scene3dAudioTest.*` covers output-free network admission, copied authored plans, live/device-clock isolation, exact cue endpoints, virtual-scale pitch, numeric DSP tails, partition equality, float-WAV decode, reader/job/output quotas, cancellation and scene teardown. The shared-host case covers taking over an armed private reader. `test/ui/scene3d_audio_render.json` imports the job API and streams completed output through procedural IO. See the [render-job contract](../doc/Lambda_Packages.md#native-scene3d-offline-audio-render-jobs) (**D5.5.2 / D6.3.3 / D9.5.6 / D11.3.1 / S12.1.1v3**).
- **Prepared provider export:** scene cases cover independent MIDI control/position snapshots, copied bus gain, mixed speech/clip PCM, live-source disposal, partitions, unactivated network jobs, atomic peer/quota rejection and scene teardown. Native MIDI/video cases compare independent synth/decoder readers and loop timestamps; host cases cover unopened media and quota-owner teardown ordering. `test/ui/scene3d_audio_provider_render.json` imports all three providers into one copied job, disposes the live sources, edits the live bus and writes a WAV through ordinary IO. The backend matrix compares its bytes exactly; native video requires macOS. See the [render-job contract](../doc/Lambda_Packages.md#native-scene3d-offline-audio-render-jobs), **D5.5.2 / D6.3.3 / D9.5.6 / D11.3.1 / S4.9.1**.
- **Scene3D MIDI/speech routes:** scene audio cases compare native providers with independent PCM controls across bus mute/gain, live/paused rewiring, queued utterance handoff, stale tickets, route-owner loss and network activation. `NativeAudioGraph.*` also checks retained route references, preflight/commit fencing and quota/nonreuse. `test/ui/scene3d_audio_providers.json` uses fake speech/offline output and waits for each multi-await bridge operation before advancing transport. Direct CLI replay must set the fixture's environment explicitly. See the [provider contract](../doc/Lambda_Packages.md#native-scene3d-midi-and-speech-routes) (**S4.9.1 / D5.5.2 / D6.3.3 / D9.5.6 / D11.3.1**).
- **Shared video PCM:** `NativeAudioStream.*` checks timestamp gaps/overlaps, bounded wraps, starvation, transport, malformed packets and concurrent producer/consumer order. `RdtVideoTest.*` uses the offline submix to drive audio and frame time. `RadiantDecodedAudio.StreamingReservations*` and `MediaGainChanges*` check shared quotas and activation; the macOS runner links AVFoundation, while other platforms retain the unavailable backend. Native CLI fixtures `test/ui/audio_video_shared.json` and `audio_video_large_steps.json` cover A/V clocks, pause/seek/mute/removal and hidden looping across one-second advances. See [the contract](../doc/Lambda_Packages.md#shared-html-video-audio), **D5.5.2 / D11.3.1**.
- **Video named routes:** `RdtVideoTest.Named*`/`PausedNamed*` compare independent PCM, cursor-preserving rewires, stale/foreign routes, reference exhaustion and ready/paused/playing graph loss. `test/ui/scene3d_audio_video.json` checks copied tickets, bus meters, retained DOM detachment, source replacement and cross-document rejection. The fixture shares MIDI/speech transport helpers. `RadiantDecodedAudio.DryVideoInputsFenceBusEditsWhenHostAutoplayIsWithdrawn` covers the native graph-edit activation guard. `JsFormalMir.PrimitiveConstructorsHonorNativeIntegerBigIntFaces` guards native integer constructor egress (**S4.9.1 / D5.5.2 / D6.3.3 / D9.5.6 / D11.3.1**).
- **Scene3D CPU/GPU ribbon trails:** `Scene3dTest.Particles*Trail*` and `Scene3dTest.ParticlesBridge*Trail*` cover bounded ring history, time-window clipping/fade, local/world widths, historical bounds, zero-size heads, collision points, drop/recycle/expiry, retained edits, rejected phases, templates/replay/context, atlas/color/order, padded and unequal rows, maximum storage, quota rejection and copied queries. GPU controls also cover 64-sample CPU comparisons, long analytical history, stateful exhaustion, immutable motion checkpoints and live trail attachment/removal. CPU/GPU live view fixtures each replay 23 events on `particles-cpu.html`. Shared line neighbors retain clipping/UV/endpoint-color behavior. GPU updates/draws/recovery retain no ordinary particle readbacks or computed CPU motion mirror (**D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**).
- **Scene3D billboard particles:** `Scene3dTest.Particles*Billboard*` checks orthographic/perspective facing, camera parents, local/world nonuniform and mirrored scale, Z roll, frustum edges, paused switches/moving-state retention, UV/atlas/opacity/order, camera-dependent masked shadows, second/maximum rows, malformed admission and templates/replay/recovery. `Sprites*` covers the shared camera basis. `ParticlesBridgeBillboard*` checks copied presentation through six forced-GC JS/Lambda modes. Registered `ParticlesBillboardsFaceCamerasAndKeepCopiedStateAcrossReplayAndRecovery` uses [the shared fixture](scene3d/particles-cpu.html). See [the native contract](../doc/Lambda_Packages.md#particle-billboard-presentation), **D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**.
- **Scene3D model fidelity (D9.4.5):** `test/lambda/scene3d/model_fidelity.ls` package checks, `ModelInputTest.SceneAssetKeepsIndependentUvsRgbaCamerasAndStaticRoundTrips`, and native UV/alpha/camera/pixel-round-trip cases use [`assets/fidelity`](scene3d/assets/fidelity/README.md).
- **Scene3D physical materials (D9.4.5):** `test/lambda/scene3d/physical.ls` covers validation/tracks; `ModelInputTest.PhysicalExtensions*` checks glTF/GLB factors/maps and malformed values. Native `Physical*` cases cover zero-factor identity, the full maps/shadows/skin sampler plan and 100 resize cycles; `Scene3dTest.PhysicalFactorsAnimateAndTemplateEditsRetainMaterialPrograms` covers interactive retention and context recovery. The pinned oracle adds `coat`, `sheen`, `coat_hdr`, `sheen_hdr` and `physical_maps` at the unchanged 99% gate.
- **Scene3D transmission (D9.4.5):** package `scene3d/transmission.ls`, native `Scene3dTest.Transmission*`, importer `ModelInputTest.Transmission*` and `Scene3dTest.TransmissionTracksAndTemplateEditsRetainTheSharedOpaqueCapture` cover zero recovery, IOR/thickness/absorption, independent maps, empty/overlapping/edge cases, density, resize/context recovery and retained playback. `transmission_captures` counts the single opaque capture shared by a changed glass frame; `graphics.frames` counts its one readback.
- **Scene3D drawables (D9.3.4/D9.4.5):** package `scene3d/drawables.ls` and `scene3d/picking.ls`; native `Points*`, `Sprites*`, `WideLines*`, `SourceUvs*`, `MirroredPoint*` and `ImportedFaceFree*`; importer `PointAndLinePrimitives*`; and `DrawableStylesAnimateAndRetainTopologyResources` cover source IDs/UVs, sizing, clipping/bevels, alpha, 1×/2×, instancing, 100 resizes, removal/context recovery and retained style tracks. The portable source asset is `assets/fidelity/drawables.gltf`.
- **Scene3D culling/LOD (D5.5.2/D9.3.4):** package `scene3d/lod.ls`, native `Frustum*`, `DeformedAndShader*`, `OffCameraCasters*`, `LodSwitches*` and `NestedLod*`, and the 39-event `LodAndCullingKeepCameraResourcesAndHysteresisAcrossRecovery` replay cover identical culling on/off pixels, draw reduction, wide edges/instances, unknown deformation fallback, authored envelopes, independent off-camera/LOD shadows, nested/inactive animation, 100 camera cycles and document-owned history through template/context replacement and removal. The interactive scene is `test/scene3d/lod.ls`.

- **Scene3D collision resources (S12.1.5v2/D5.5.3):** paired `physics/resources.ls` checks forward/shared references, inline equivalence, render-buffer/physics-only resources and rejection paths on interpreter/JIT. Native `ReferencedHullEditsRetainSharedWorldMotionAndRejectBadResources` and `CollisionResourceInstancesKeepTheExistingWorldStorageQuota` cover retained state, owned geometry and unchanged quotas. The registered `ReferencedGeometryEditsRetainMotionAndRefreshAllConsumers` replay exercises Lambda/JS host calls and edits to all three referenced geometry profiles.
- **Scene3D capsule movement (S12.1.1v3/S12.1.5v2/D5.5.3):** native `PhysicsCharacterTest.*`, paired `physics/character.ls`, and `CharacterTargetsClimbStairsAndCompatibleEditsRetainTheClock` exercise swept walls/corners, stairs/slopes/ceilings, steep stair-lip descent with sufficient/insufficient snap budgets, recovery and shared budgets, platform pose carry, pure queries and atomic live targets. The [movement profile](../doc/Lambda_Physics.md#capsule-character-movement) distinguishes sampled obstacles from pending pushing/future-motion coupling.
- **Physical bones/ragdoll modes (S12.1.5v2/D5.5.3):** paired `physics/bone_binding.ls` and `physics/ragdoll.ls` check mappings, copied frames, controller validation and the physical batch profile. Native `PhysicalBone*`, `Ragdoll*` and `FailedRagdollReplay*` cases check the existing skin palette against an independent authored-pose control, offset composition, measured activation velocity, moving recovery targets, quaternion arcs, upcoming kinematic parent targets, authored replay and failed replay preservation. Live fixtures `PhysicalBoneBindingsUseTheSharedPaletteAndRetainWorldEdits` and `RagdollModesFallAndRecoverThroughTheSharedSceneClock` exercise the Lambda/JS bridge, retained edits, reset, collision masks and cue-free seek. Animated batch simulation remains pending; see the [profile](../doc/Lambda_Physics.md#physical-bones-and-ragdoll-modes).
- **Graph/grid navigation (S12.1.1v3/D6.3.3/D9.1.1–D9.1.3):** `test_navigation_gtest` checks weighted paths against independent Bellman–Ford, source order/ownership, filters, budgets and 2D/3D corner geometry. `test_priority_queue_gtest` retains the former unregistered legacy queue cases and checks fractional ordering, indexed key changes and removals. Paired `navigation/paths.ls` and `ownership.ls` cover constructor/error contracts, all execution tiers and precise-root result lifetimes. The [profile](../doc/Lambda_Navigation.md) records graph/grid/surface queries, clearance-aware cell bakes, source-selected background publication, saved compiled cells, explicit links and bounded neighbor/avoidance kernels; bounded dirty-tile updates now reuse raw cells and compare against full rebuilds; broader agent profiles remain pending.
- **Native CPU/GPU particles (S12.1.5v2/D10.1.7/D5.5.2/D6.3.3):** `Scene3dTest.Particles*` checks deterministic shape statistics, analytical motion/drag, curves/lifetime, overflow/spawn keys, compatible edits, failed steps/replays, retained pixels/resources and template/context recovery. `ParticlesGpu*` additionally checks device poses, zero ordinary-tick readbacks, motion-edit checkpoints, staged failures and mesh shadows/bounds; `FloatTargetTransfers*` checks signed HDR values and owned regions. `RuntimeParticles*` checks post-physics order and fractional animation handoff; `ParticleBuffer*` verifies bounded uploads and retained indexed-draw validation. The registered `ParticlesCpuEmittersKeepSeededMotionAcrossReplayAndRetainedFrames` and `ParticlesGpuEmittersCopyDeviceQueriesAndReplayWithoutCpuPoses` View cases and `ParticlesBridge*` exercise [the fixture](scene3d/particles-cpu.html) through JS AST/MIR × Lambda interpreter/JIT/auto with forced/poisoned GC. See [the bounded profile](../doc/Lambda_Packages.md#native-cpugpu-mesh-particles).
- **CPU particle scene collision (S12.1.5v2/D5.5.2/D6.3.3):** `Scene3dTest.ParticlesCpuScene*` covers sphere responses, meshes/heightfields, filters/sensors, affine frames, initial overlaps, work/impact/event limits, moving-world/private-animation replay and source dependency fencing. `Scene3dAgentTest.Particles*` covers rooted copied packets, prefix acknowledgement and retained template/context history. `ParticlesBridgeCollision*` and the registered `ParticlesCpuSceneCollisionCopiesAndAcknowledgesContactsAcrossReplay` View case exercise the [shared fixture](scene3d/particles-cpu.html) through the real script boundary; run the bridge in JS AST/MIR × Lambda interpreter/JIT/auto with forced/poisoned GC. Shared provider `PhysicsTest.InlineSphere*` and `PhysicsMeshTest.InlineSphere*` verify inline probes without world source colliders. See [the contract](../doc/Lambda_Packages.md#native-cpu-particle-scene-collisions).
- **World-space particles (S12.1.5v2/D10.1.7/D5.5.2/D6.3.3):** `Particles*World*` covers affine birth frames, CPU/GPU seeded shapes and shear, bounds/pixels/shadows, sampled moving bodies/animated parents, private replay, source edits, simulation-space restart, template/context retention, world collision, invalid frames and winding/geometry-overflow rejection. `ParticlesBridgeWorld*` and both registered `Particles*WorldBirthsKeepAffineFramesAcrossMovementAndRecovery` View cases exercise [the shared fixture](scene3d/particles-cpu.html). See [the coordinate contract](../doc/Lambda_Packages.md#world-space-particle-emission).
- **Mesh-surface particles (S12.1.5v2/D5.5.2/D6.3.3):** `Particles*Surface*` checks area-weighted barycentric points, signed winding normals, shared primitive/indexed/nonindexed intake, affine local/world samples, maximum tables, scene/version budgets, source fences and template/context/owner lifetime. `ParticlesBridgeSurface*` and both registered `Particles*SurfaceEditsRetainBirthGeometryAcrossReplayAndRecovery` View cases exercise [the shared fixture](scene3d/particles-cpu.html). Run the bridge in JS AST/MIR × Lambda interpreter/JIT/auto with forced/poisoned GC. See [the contract](../doc/Lambda_Packages.md#mesh-surface-particle-emission).
- **Native track mapping (S12.1.5v2/D5.5.2/D6.3.3):** `AnimationCore.TrackMapping*` checks span/permutation/type/role admission, copied masks/references, clocks/envelopes, marker sequence and root totals across changed binding IDs. `Scene3dAgentTest.TrackMapping*` covers repeated targets, authored override precedence, controller continuity, stale commands and exact numeric indices. `Scene3dTest.TrackMapping*` adds visible-pixel equivalence and multi-clip/vector/discrete bindings through JS AST/MIR × Lambda interpreter/JIT/auto with forced/poisoned GC. See [the native layer contract](../doc/Lambda_Packages.md#masked-and-reference-pose-animation-layers).
- **Explicit cue replay (S12.1.5v2/D10.1.7/D5.5.2/D6.3.3):** `Scene3dAgentTest.CueReplay*` covers authored half-open intervals, reverse/ping-pong/controller handoffs, contribution thresholds, private reconstruction, overflow and preserved live/root/fractional-clock state. `Scene3dTest.CueReplay*` exercises copied host delivery, atomic queue admission and no prefix delivery after later physics failure. Run the bridge cases under JS AST/MIR × Lambda interpreter/JIT/auto with forced/poisoned GC. See [the replay contract](../doc/Lambda_Packages.md#explicit-authored-animation-cue-replay).
- **Copied animation batches (S12.1.5v2/D10.1.7/D5.5.2/D6.3.3):** `AnimationCore.CommandClone*` and `RootSourceEviction*` cover immutable playback forks, captured bases, masks/reference storage, root totals, marker ownership, transition controls and epoch lifetime. `Scene3dTest.CommandBatches*` checks fixed-tick ordering, reentrancy, rejection, quotas and release; `Scene3dAgentTest.AnimationBatches*` adds real scene atomicity, root phases/work, generations, pause and fractional clocks. `Scene3dTest.AnimationBatchesCrossLambdaJs*` uses [the live fixture](scene3d/root-motion.html) to stress copied plans, acknowledgments and replay across JS AST/MIR × Lambda interpreter/JIT/auto with forced/poisoned GC. See [the command profile](../doc/Lambda_Packages.md#tick-targeted-native-animation-commands).
- **Root rotation (S12.1.5v2/D5.5.2/D6.3.3):** `AnimationCore.RootRotation*` and `QuaternionComposition*` cover parent-frame noncommuting composition, repeat/reverse/ping-pong/finite intervals, masks, pause/schedules, seek, retention and invalid admission. `Scene3dTest.RootRotation*` and `Scene3dAgentTest.RootRotation*` cover capsule turns/translation, rotation-only body tracks, transformed/configured up axes, visible single application, blocked travel, replay, rejected pivots/frames/tilts and precise-root quaternion feedback. The bridge extends [root-motion.html](scene3d/root-motion.html); run JS AST/MIR × Lambda interpreter/JIT/auto with forced/poisoned GC. See [the quaternion profile](../doc/Lambda_Packages.md#native-root-rotation-extraction).
- **Physical root translation (S12.1.5v2/D5.5.2/D6.3.3):** `Scene3dTest.RootMotion*` and `Scene3dAgentTest.RootMotion*` cover transformed capsule movement, blocked/sliding feedback, single target batches, pause/edit scheduling, retained source admission, native writer ownership and quiet staged replay. [The bridge fixture](scene3d/root-motion.html) exercises Lambda runtime wrappers and copied JS feedback; qualify JS AST/MIR × Lambda interpreter/JIT/auto with forced/poisoned GC. `PhysicsCharacterTest.DescriptorAdmissionAndSharedParametersPreserveTheLiveWorld` covers shared descriptor/option admission. See [the physical profile](../doc/Lambda_Packages.md#physical-root-translation).
- **Baked-surface capsule agents (S12.1.5v2/D5.5.2/D6.3.3):** `Scene3dAgentTest.*` checks achieved flat/ramp/step following, missing/unbaked support rejection, stacked layers, support-span export/import, head-on/crossing avoidance with reversed attachment order, idle neighbors, simultaneous capsule sweeps, explicit priorities, atomic target batches and retained exhausted-budget diagnostics, pause/batch ordering, world/asset generations, fair search budgets, body identity/rebuilds, constrained collision/recovery and explicit link arrival. `Scene3dTest.NavigationAgentsScriptCommandsQueueOwnedPathAndArrivalEvents` exercises [the live fixture](scene3d/navigation-agents.html), Lambda wrappers and traced event details across release; run AST/MIR and Lambda interpreter/JIT/auto with forced/poisoned GC. Native navigation controls cover support bounds/ceilings, deterministic indexed reciprocal constraints and horizontal steering without weakening 3D link checks. The repeated-grounded-target physics regression covers endpoint recovery before floor snapping. Broader agent profiles remain pending; see [the profile](../doc/Lambda_Navigation.md#baked-surface-capsule-agents).
- **Scene3D outdoor:** `test/lambda/scene3d/outdoor.ls` covers fog, foliage/wind/water factors, tracks, cascade budgets and unsupported static export. Native `Outdoor*` cases cover pixels, matched wind shadows, retained animation/cascade resources and context recovery; `OutdoorGardenFogWindWaterAndCascades` replays the interactive [garden study](demo/scene3d/outdoors.ls). See [the profile](../doc/Lambda_Scene3d_Outdoor.md).
- **Scene3D multisample replay:** `MeadowRestoresInitialMultisampleCoverage` uses the existing Procart Meadow to compare the first paused snapshot exactly after daylight reset and grass hide/restore. It catches the Apple M4 coverage failure without changing tolerances or relying on an Eden checkout.
- **Layout and render:** `layout` / `test-layout` (`test=`, `suite=`, `pattern=`, `update=1`), `layout-snapshot-check suite=page`, `capture-layout test=`, `test-render` (`test=`, `suite=`, `pattern=`, `update=1`), `capture-render`.
- **Paged media and Radiant core:** `./test/test_paged_media_gtest.exe` owns the 500-case paged-media baseline and the native `radiant.pdf_walk` walker test (`RadiantPdfWalkTest.*`). `./test/test_radiant_core_gtest.exe` owns the separate extended Radiant core unit selection, including `FoExpressions.*`, `RadiantImageSizing.*`, `RadiantLabelBodySizing.*`, `LayoutTableTracks.*` and `RadiantFlowTraits.*`. The executables have disjoint case inventories; no filter is needed to select either whole suite.
- **Paged flow integration:** `./test/test_paged_media_gtest.exe --gtest_filter='TypesetTest.*:ResourceAdmissionTest.*:SecondaryViewTest.PagedFlow*'` checks shared-layout parity, struts, tables, print styles, references, notes/floats, fixed furniture and heading-based footnote counter sets. The image/running-content and rich-paint controls retire the host image cache before painting; rich paint also survives DOM relayout and source-edition release. `PaintListTest.*:PaintIrParityTest.*` checks repeated borrowed lowering and exactly-once owner release. `RenderOutputParity.PagedFlowRichBoundaryPaintMatchesContinuousOutputs` and `PagedCaptionsMatchBlockWrappersAcrossTableAndCaptionContinuations` compare rendered PNG/SVG/PDF or independent block-wrapper controls. Caption and `SizeContainer*` fixtures cover shared geometry/cascade and retained publication. The integration record lists retired item budgets, anonymous-style and secondary-container replay assertions; historical item-engine totals do not qualify this implementation. Published resource ownership follows D5.5.1/D5.1.4. Aggregate gates remain `make test-radiant-baseline` and the full PDF visual runner; migration of legacy assertions is tracked in `vibe/impl/Radiant_Impl_Paged_Integration.md`.
- **Native paged providers:** `SecondaryViewTest.NativeAdapter*` checks `PagedNativeFlowBinding` body/static/nested streams, producer line alternatives and signed break preferences, forced/forbidden boundaries, ordered vertical glue, mark/target reference replay, cursor/depth/budget failures and retained native paint. Bindings use `TypesetFlowProvider` in `radiant/typeset.hpp` and the common page-flow strut journal. Native insertion/float contributions and static mark/target events remain diagnosed outside this adapter profile; the legacy page policy, region trials and hold/reinsert engine stay removed. See the integration plan's P6/P7 receipt and `vibe/radiant/Radiant_Layout_Paged_Media.md` §3.4.
- **Script paged exports:** `test/lambda/proc/paged_export.ls` and its golden cover `radiant.export_document` page selection, physical thumbnails, density and rejected requests. `RenderOutputParity.PagedScriptExportSharesCliSelectionsAndPhysicalThumbnails` compares script and CLI pixels, independently extracts selected PDF text and verifies that all 16 rejected requests preserve existing destination pixels. The adapter uses Radiant's public export interface under D9.1.1v4 / D9.1.3v2.
- **FO decoration arithmetic:** `./test/test_paged_media_gtest.exe --gtest_filter='SecondaryViewTest.FoDecorationArithmetic*'` checks typed shorthand components, arithmetic widths/padding, computed colors, property precedence and transactional rejection. `RenderOutputParity.ComputedBorderShorthandWidthsMatchLiteralWidthsAcrossOutputs` covers the shared continuous CSS projection path. `paged_media_decoration_expressions.fo` / `.rpd` joins the 44 exact FO/native preview/PDF pairs. The existing `radiant_vmap_projection` Lambda golden checks generated SVG fragment context.
- **Paged computed typography:** `./test/test_paged_media_gtest.exe --gtest_filter='SecondaryViewTest.ComputedTypography*:SecondaryViewTest.FoTypography*'` checks quoted font-family groups, normal versus zero spacing, declaring-font inheritance, original FO family ancestors, scalar spacing expressions, retained editions and atomic type/domain rejection. `paged_media_typography_bindings.fo` / `.rpd` adds a three-page exact preview/PDF pair to `RenderOutputParity.FoAndNativePageControlsSharePreviewAndPhysicalPdfPages`. Common selected-style ownership follows D5.5.1/D5.1.4. XSL spacing ranges remain pending.
- **Paged graphic constraints:** `./test/test_paged_media_gtest.exe --gtest_filter='SecondaryViewTest.NativeImageAllowedScales*:SecondaryViewTest.FoImageScale*:SecondaryViewTest.NativeComputedImageQueries*:SecondaryViewTest.FoGraphicPropertyQueries*'` checks inherited scale sets, typed expression lists, discrete/any selection, exact and fit sizing, failed-edition rollback and retained paint. `paged_media_graphics_scales.fo` and `paged_media_graphics_bindings.fo`, each paired with `.rpd`, join physical export parity; the binding pair also checks owner-font computation, keyword and whole-list queries. Generation ownership follows D5.5.1/D5.1.4. Apache FOP 2.11 rejects allowed-scale properties; retain that strict reference failure and use the specification-derived SVG/Poppler dimension audit.

- **UI and DOM:** `test-ui-automation` (`ARGS=`), `test-ui-bold` / `test-ui-wired` / `test-ui-clay` / `test-ui-blade` (theme contracts/native fixtures across tiers), `dom-ui test=`, `test-page-load`, `test-reactive-ui`, `test-editable`, `test-wpt-contenteditable`, `test-css-cascade-memory`, `test-pdf-render`, `test-svg-export`, `test-svg-paint`, `test-svg-smil`.
- **Lambda tiers and GC:** `test-lambda-interp`, `interp-sweep`, `test-gc-rooting`, `test-mir-gc-stress`, `check-error-recovery`, `test-grammar-s16`.
- **JS and Node:** `test-js262-prelim`, `test262-baseline` (`VERBOSE=1`), `test262-full`, `test262-update-baseline`, `test-js-parity` (`SUITE=js|test262`, `MODE=mir|ast`), `test-js-opt`, `test-js-parser-diff`, `node-baseline`, `node-regression-gate`, `node-full`, `node-update-baseline`.
- **Packages and data:** `test-math-baseline`, `test-math-corpus`, `test-mathcmp` (Lambda PNG versus pdfLaTeX; `ARGS='--case Functions'`, see [math comparison instructions](lambda/math/README.md)), `test-graph-mermaid`, `test-graph-graphviz`, `test-graph-structurizr`, `test-rdb-drivers-local`.
- **Spelling vocabulary POC:** `./lambda.exe run test/lambda/proc/spelling_vocab_array.ls`
  checks positional JSON rows against `test/input/spelling/vocab_array.json`.
  After `python3 utils/spelling_vocab_poc.py`, run
  `./lambda.exe run test/lambda/spelling/_vocab_file.ls` for all four full-size
  English packs; generated inputs and size reports live under `temp/spelling_vocab_poc/`.
- **PowerPoint import:** `./test/test_lambda_gtest.exe --gtest_filter='*pptx*'`
  covers the public `lambda.doc.pptx` API, synthetic package failures and six
  unchanged independent reference decks. Fixtures and provenance are in
  `test/input/pptx/`. The baseline UI suite owns `pptx_player`, `pptx_paint`,
  `pptx_warnings`, `slide_pptx_import` and `doc_viewer_pptx_pane`; they cover native playback,
  cancellable editor import/edit/save/reopen and retained browser previews.
  Shared OPC changes also require the DOCX goldens. Milestone gates remain
  `make test-lambda-baseline` and `make test-radiant-baseline`.
- **Word and Slides spelling:** `./lambda.exe run test/lambda/proc/spelling_check.ls`
  checks the installed en-US pack, Unicode tokens, exclusions, inline joins and
  source ranges. `./lambda.exe view test/demo/word/word.ls --headless
  --event-file test/demo/word/tests/spelling.json` checks in-document Word underlines;
  the Word runner includes this replay. `./test/test_ui_automation_gtest.exe
  --suite baseline --test 'slide_spelling*'` covers underlines in displayed slides,
  notes, plain text and rich text editing. The unrelated card and menu pixel
  fixtures set `spellcheck=false` on the slide canvas to keep their reference
  snapshots focused on those controls.
- **Front-coded spelling POC:** `python3 utils/spelling_front_poc.py` prepares
  the adopted English text/XZ resource and source oracle from the same pinned data.
  `./lambda.exe run test/lambda/proc/spelling_front_coded.ls` checks the reader;
  `./lambda.exe run test/lambda/spelling/_front_full.ls` checks preparation validation, the decoder
  and all source/negative lookups. With a release executable, run
  `./lambda.exe --no-log run test/lambda/spelling/_front_bench.ls` for the fixed
  100-word paragraph; timings are written to `temp/spelling_vocab_poc/front/benchmark.json`.
  `python3 utils/spelling_lookup_bench.py --executable <release-executable>`
  compares full-validation loading with read-and-index loading in isolated alternating runs.
- **Viewer navigation memory.** `make test-viewer-navigation-memory` runs the full Lambda gate's GTest in one headless release viewer. Each of 24 rounds visits 14 documents, including LaTeX, Markdown math, three diagram formats, HTML, Word, PowerPoint, Excel, PDF, EPUB, RTF, and CSV. The replay checks each preview, scrolls highlighted Markdown vertically and converted PowerPoint source horizontally, switches worksheets and EPUB chapters, and exercises typing, undo, redo, discard, and save. It samples process memory after garbage collection. The median of rounds 22–24 may grow by up to 64 MiB over the median of rounds 4–6 (D5.5.1–D5.5.3). macOS measures footprint, Linux measures RSS, and Windows measures private bytes.
- **Other:** `test-wasm`, `test-coverage`, `lint`, `check-tutorial`, `check-doc-code`, `semantics-verify` (the semantics model as a second oracle over `test/lambda`, see §4).

The shared image codec suite is `./test/test_image_io_gtest.exe` (library
baseline). It covers PNG/JPEG/GIF/WebP/AVIF/BMP/TIFF/ICO, thumbnail planning,
structured errors/warnings, padded channel layouts and alpha conversion,
EXIF/AVIF pixel orientation, native ownership, and allocation-failure cleanup. The
AVIF backend is decoder-only; stored fixtures retain alpha, 10-bit and all 12
rotation/mirror checks, and encoding requests must report `codec_unavailable`.
TIFF coverage includes ordinary 8-bit JPEG strips/tiles and a stored JPEG12
fixture whose metadata remains readable while pixel decoding returns
`unsupported_feature` under the reduced TIFF build.
The `image_io_formats.ls`/`.txt` pair exercises the Lambda `load`/`save` options;
`test_gif_player_gtest.exe` retains the animation/disposal gate.

CSS Text atomic no-break fixtures use explicitly labelled `.standards.<platform>.json`
controls for the seven browser captures that disagree with CSS Text 3 §5.5.
The original Chromium captures remain available. Controls retain strict geometry
and text comparison, record their stylesheet/specification, and reject a changed
HTML source by SHA-256. Regenerate full and compact controls together with
`node utils/capture_layout_reference_controls.js test/css/atomic_no_break_reference_controls.json`;
run `node test/test_layout_reference_controls.js` to check the oracle contract.

Microphone capture (**D11.3.2 / D11.3.1 / S4.9.1**) uses
`NativeAudioCapture.*` in `test_audio_player_gtest` for bounded timestamped PCM,
independent monitor/record queues and concurrent overrun accounting.
`Scene3dCaptureTest.*` in `test_scene3d_unit_gtest` checks named monitor gain,
delay, live/unmonitored rewiring, exact copied PCM, retained/foreign/stale/quota
tickets, owner/output loss, input revocation, activation fencing and atomic
live-export rejection. Its imported `test/scene3d/capture-routes.html` case uses
an injected backend and runs on both JS backends and all Lambda tiers with
forced/poisoned GC. `RadiantAudioCapture.*` in `test_radiant_document_gtest` injects a trusted native
backend for OS/document grant separation, pending denial/stop/teardown,
revocation, input/output loss, quotas, exact wide counters and copied GC values.
`test/ui/audio_capture.json` belongs to the baseline UI suite and imports the
procedural API across JS/Lambda backends; it attempts self-grant fields and must
remain denied. These controls never access a physical microphone. Physical
OS permission/hotplug and release callback deadlines require separate explicit
host/device qualification. See the [capture contract](../doc/Lambda_Packages.md#explicit-microphone-capture).

## 4. Script-driven harnesses

| Harness | Fixture dirs | Discovery | Expected output | Adding a test |
|---|---|---|---|---|
| `test_radiant_view_gtest` (Scene3D cases) / `test_scene3d_unit_gtest` | `test/scene3d/events`, `test/scene3d/contracts`; authored scenes in `test/{scene3d,webgl,demo/scene3d}` | Explicit `cases.inc` / `contracts.inc`; native unit cases use GTest | CLI exit + versioned `--event-result` JSON; exact event count, positive assertions, zero failures (negative controls require failure) | Add an event JSON and its case inventory entry; keep low-level native probes in the unit executable. New Lambda documents need a sibling `.txt` golden, except asset-heavy fixtures whose converted numbers another test already checks (`imported-assets.ls`, `motion-kenney.ls`, `pbr-spheres.ls`, `pbr-maps.ls`, `pbr-room.ls`, `pbr-shadow.ls`, `pbr-spot.ls`, `pbr-lamp.ls`, `pbr-hdr.ls`): their goldens would mostly print mesh arrays. |
| `test_lambda_gtest` | Functional (`lambda.exe <f>`): `test/lambda`, `test/lambda/{chart,map,latex,math,editor,editing,edit,slide,scene3d,procgen,ui_dtna,ui_bold,ui_wired,ui_clay,ui_blade,readability}`, `test/lambda/graph/{mermaid,graphviz,structurizr}`, `test/demo/{doom,photo,cellscope,word,readability,archive}/tests`. Procedural (`lambda.exe run <f>`): `test/lambda/{proc,conc,pdf,eps,archive}`, `test/benchmark/{awfy,r7rs,beng,kostya,larceny}` | Non-recursive. Every `*.ls` is a case; one without its golden **fails** ("No expected output") unless named `_*`, `mod_*` or `schema_*` (helper / module / playground, see `test/test_script_discovery.hpp`). Name is `<parentdir>_<stem>`, with no prefix in `test/lambda` itself. `SLOW_BENCHMARK_TESTS` in `test_lambda_helpers.hpp` are never instantiated. | Sibling `<stem>.txt`. `<stem>.mac.txt` / `.linux.txt` / `.win.txt` wins on that OS. Compared after the `##### Script` marker, with trailing whitespace and `__TIMING__:` lines stripped. | Add `foo.ls` + `foo.txt` in a listed dir (rule 8). A new dir goes into `FUNCTIONAL_`/`PROCEDURAL_TEST_DIRECTORIES` at the top of `test/test_lambda_gtest.cpp`. That file also holds hand-written `TEST`s: tier parity over interp/jit/auto, typed paths on `test/mir/lambda/*.ls` + `.txt`, and error-without-crash checks. |
| `test_lambda_extended_gtest` | `test/lambda/ext`, `test/lambda/proc-ext` (procedural) | Same helper. Names are `ext_<stem>` and `proc_ext_<stem>`. | `.txt` (+ platform override) | Same as above |
| `test_lambda_std_gtest` | `test/std/**` (recursive) | Every `*.ls`; one without its `.expected` fails unless named `_*`/`mod_*`/`schema_*`. `// Mode: procedural` in the first 5 lines means `run`. Name is the relative path with `/` → `_`. | `<stem>.expected` (+ `.mac/.linux/.win.expected`) | Write the `.expected` by hand. `bash test/std/generate_expected.sh` rewrites every passing file, so review the diff. |
| `test_lambda_runtime_gtest` (`test_lambda_errors_gtest.cpp` + `test_binary_schema_gtest.cpp` + `test_pdf_builder_gtest.cpp`; links `lambda-rt` and `radiant`, which the runtime's DOM objects require) | `test/lambda/negative/{syntax,semantic,runtime,io,fuzzy_crashes}`; native binary-schema and PDF builder units; `test/lambda/pdf/output_*.ls`, whose PDFs `test/pdf_output_check.py` compares with `output_*.golden.pdf` (streams inflated; paired 8-bit RGB/soft-mask images allow one level of premultiplied color/alpha rounding; other bytes exact; no external tool). `test/test_pdf_output_check.py` checks that larger pixel changes, dictionary changes and changed nonimage streams fail. | None. Each script has an explicit `TEST_F(NegativeScriptTest, …)`. | C++ assertions: non-zero exit plus a message substring (`ExpectErrorMessage`, `ExpectRuntimeErrorMessage`, `ExpectRejectedOnEveryTier`). No harness reads the `.txt` files in `negative/`. | Add the `.ls` plus a `TEST_F` |
| `test_mir_emission_gtest`, `test_js_mir_emission_gtest` | `test/mir/lambda/*.ls`, `test/mir/js/*.js` | Non-recursive; every script must have a sidecar; Lambda scripts also require a golden | `<stem>.mir-check` JSON (`checks[]` with `in_func` + `expect`/`forbid`, optional `args`, `expect_exit_code`); Lambda `<stem>.txt` (platform overrides supported) | See `vibe/Lambda_Design_MIR_Emission_Test.md`. Lambda emission checks also run each script against its golden using MVP JIT. The same corpus feeds `test_mir_gc_stress_gtest` (stressed vs unstressed output, no goldens) and `test_mir_ratchet_gtest` (budgets in `test/mir/mir_budgets.json`, 0% slack). |
| `test_lambda_mvp_emission_units` | `test/benchmark/test_lambda_mir_mvp.py`; `test/mir/lambda/mvp_*_regions.ls`, `mvp_call_ownership.ls` | Explicit 57-method emission/ownership selection; no timing campaign or C2MIR build | MIR assertions and `.txt` goldens under normal, forced/poisoned and seeded GC; skipped/error cases fail the gate | Registered in `lambda / baseline`. Run `node test/run_mvp_emission_units.js --exe <host> --report temp/mvp-units.json`; repeat `--method <name>` to focus. `LAMBDA_TEST_EXE` also selects a private host. Gate-report contracts: `python3 -m unittest discover -s test/benchmark -p test_mvp_emission_gate.py`. See [the migration checkpoint](../vibe/impl/Lambda_Impl_MVP_Optimization_Tests.md), D8.6.1/D6.3.3. |
| `python3 test/benchmark/test_lambda_mir_mvp.py` | All 77 registered typed benchmarks across eight suites (48 previous + 29 added), `test/lambda/proc/mir_mvp_*.ls`, `test/lambda/mvp/*.ls`, generated admission probes under `temp/` | Explicit cases; sets `LAMBDA_EXEC_BACKEND=jit LAMBDA_MIR_COMPILER=mvp`. Optional `LAMBDA_TEST_EXE` selects an archived executable; `LAMBDA_TEST_BENCHMARK_ROOT` selects its pinned benchmark corpus. | Sibling `.txt` (complete `.formatted.txt` when present), exit/diagnostic assertions, native recursion, guarded kernels, allocating vectors, native string arrays, immutable indirect keys, decimal inlining and predicate MIR checks | Default MIR compiler gate, including forced/poisoned GC (D6.3.4), snapshots and borrows (S9.1.2–S9.1.3v2), inferred domains (S12.2.1v3), deferred outcomes and propagation (S7.6.3v3, S7.7.2v2/S7.7.4v2), and call-site admission (S7.7.3). New outcome probes cover native/error companions, write-back ordering, guarded string appends with snapshots and generic fallback, guarded float loop kernels, confined recursive array snapshots with large-array fallback, argument-order aliases and fixed scratch lifetime across inlined loop calls, and failed-engine reporting. Batch probes cover admitted record prefixes, nullable pointer slots, projected-child snapshots, decimal/BigInt dispatch, scalar match joins and checked float/error thresholds (S11.2.1, D9.5.5). Expansion probes cover imports, module roots, defaults, nested places, callbacks, membership outcomes and grouped/ordered queries (S2.5.2v2, S7.9.3, S9.2.3). The release harness requires an explicit archived `--control` executable for Full MIR comparisons and exposes `covered` and `completion` subsets; `--regression-only --previous-mvp PATH` measures candidate/control MVP without requiring C2MIR. Missing C references remain unqualified rows. The aggregate gate retains legacy fixture/emission failures; see [current status and measurements](../vibe/impl/Lambda_Impl_MIR_MVP.md#current-checkpoint). Most fixtures under `mvp/` remain MVP-only. The default and explicit MVP spellings share these checks; historical Full MIR membership outcomes and module snapshots retain the documented discrepancies (S7.9.3, S9.1.2, S9.3.1). |
| `semantics_verify.py` (`make semantics-verify`) | `test/lambda` (`suite=<dir>` for another) | Every `*.ls` + `.txt` pair not named `_*`/`mod_*`/`schema_*`, minus the manifest's `excluded`. Each is dumped with `--emit-ast-dump`, lowered by `test/lambda/sem/mod_sem_poc_ingest.ls`, evaluated by `mod_sem_poc_kernel.ls` on the T0 interpreter (the oracle never inherits a JIT-only defect), and printed by the script printer; the fixture itself runs on the default tier. | The sibling `.txt`, diffed against the model's output and against `lambda.exe`'s, giving the §13.1 four buckets (verified / suspect golden / regression / both moved); a fixture the model cannot lower or evaluate is *pending* with its reason. `// expect: V` comments are checked per binding. | Nothing per fixture: the manifest `test/lambda/sem/semantics-manifest.json` lists the verified set (the gate: it must stay verified), the pending census and hand-written exclusions. `make semantics-verify ARGS='--update'` grows the verified set from one sweep; `test=<stem>` prints one fixture's diffs. Design: `vibe/Lambda_Semantics_DSL_POC.md` §13. |
| `test_interp_gtest` | Scripts listed in `test/lambda/interp_p0_subset.txt` | List-driven | Sibling `.txt`, with zero T0 fallbacks | `make interp-sweep` regenerates `interp_p0_subset.txt` and `interp_excluded.txt` together. Never hand-edit one. |
| `test_js_gtest` | `test/js`, `test/js/props` | Non-recursive `foo.js` + `foo.txt`. `foo.html` or `// @document <file>` makes it a DOM test. Header directives `// @test-permission` and `// @test-module-path`. | `.txt` | Mixed mode is the default: names in `test/js/mir_list.txt` run on MIR, the rest on AST. Override with `--full-mir`, `--full-ast`, or `JS_GTEST_MODE=ast` / `JS_GTEST_MODE=mir`. `--baseline` drops the `lib_codemirror`/`lib_tabulator`/`lib_tom_select` probes. |
| `test_js_mvp_lmd_gtest` | Inline sources in `test/test_js_mvp_lmd_gtest.cpp` | Formal MIR entry and MVP runtime fixtures | C++ assertions, JS results and MIR inspection | Retains ABI, Lambda storage, GC, realm/embedding and compiler regressions. Consolidate overlapping feature checks into their existing focused case; a mixed AST pass alone does not replace MIR coverage. [Consolidation map](../vibe/impl/JS_MVP_Test_Consolidation.md). |
| `test_ts_gtest` | `test/ts` | `*.ts` + `.txt` | `.txt` | Add the pair |
| `test_js_test262_gtest` | `test/js262` (stripped copies) + `ref/test262/harness` | `test/js262/test262_baseline.txt`, `skip_list.txt`, `t262_slow.txt`, `mir_list.txt` | Test262 metadata | `make test262-update-baseline` (rule 18) |
| `test_node_gtest` | `ref/node/test/parallel` | `test/node/official_{baseline,skip_list,serial_list,slow_list}.txt` | Exit 0 and no `Uncaught` | `make node-update-baseline` |
| `test_wpt_*_gtest` (sources in `test/wpt/`) | `ref/wpt/<area>`; `test_wpt_html_parser_gtest` reads `test/html/wpt/` | Per-runner | Most runners use a `test/wpt/wpt_<area>_baseline.txt` passing list | `WPT_<AREA>_UPDATE_BASELINE=1` (env name defined at the top of each runner) |
| `test_validator_gtest` | `test/lambda/validator` (`schema_*.ls` + `.json/.xml/.yaml/.md/.html/...` data) | None. Explicit `TEST_F(ValidatorTest, …)` per (data, schema) pair. | Assertions on `ValidationResult` | Add files plus a `TEST_F` |
| `test_ui_automation_gtest` | `test/ui/**`, `test/view/*.json`. Suites `baseline`, `dom`, `editor`, `hit-test`, `edit`, `view`, `native-gui` are defined by globs in `test/ui/ui_test_manifest.json`. | Manifest globs. The id is the path under `test/ui/` or `test/view/` with `/ - .` → `_`. | JSON `{name, html, events:[click, assert_text, wait, …]}`. Pixel assertions refresh pending visual changes; `force_render:true` repaints unconditionally and `false` observes existing pixels. | Add the `.json` (+ `.html`). Check that the baseline suite's `exclude` list doesn't drop it. |
| `test_page_load_gtest`, `test_layout_fuzzy_gtest` | `test/layout/data/{page,markdown}`, `test/layout/data/fuzzy` | Every `*.html` (non-recursive) | Loads without crash | Drop in an `.html` file |
| `test/layout/test_radiant_layout.js` (`make layout`) | `test/layout/data/<suite>/` | Per-suite `baseline.txt` lists the files that must pass | Browser reference JSON in `test/layout/reference/` (flat; nested fixtures are keyed `dir__name`) | `make capture-layout test=<name>` |
| `test/render/test_radiant_render.js` (`make test-render`) | `test/render` | Script-defined | Reference PNGs | `make capture-render test=<name>` |
| `test/fo_table_reference.py` | `test/html/paged_media_{tables,display_alignment,alignment,graphics,graphics_namespaces,lists,lists_context,cell_flow,indents,indents_auto,corresponding,conditional,conditional_components,conditional_visible,proportions,proportions_columns,numbered_columns,table_furniture,expressions,parent_values,property_bindings,nearest_values,percentage_indents,percentage_indents_fractional,proportions_mixed,proportions_affine,decoration_bindings,direct_cells,dimensional_arithmetic,space_bindings,rgb_expressions,rgb_percentages,policy_bindings,decoration_expressions,typography_bindings}.fo` | Explicit three-page table, alignment, graphics, list, sibling-block cell, indent, corresponding-decoration and conditional-decoration profiles | Apache FOP physical page geometry and exact colored-region bounds after Poppler rasterization; glyph raster equality is not asserted; the PDF-font-configured FOP area tree is retained | Requires Java, binary FOP, Pillow, Poppler and a FOP font configuration using the same Arial files as Radiant. Run with `--lambda-exe ./lambda.exe --java <java> --fop-home <fop/build-parent> --fop-config <config> --fixture tables` (or `display_alignment` / `graphics` / `graphics_namespaces` / `lists` / `cell_flow` / `indents`); artifacts default to `temp/fo_table_reference/`. `graphics_namespaces` adds qualified external and instream SVG with ancestor namespace declarations, stylesheets and referenced shapes, requiring the same exact graphic masks. The strict `alignment` comparison records FOP 2.11's unsupported `relative-align` differences. `lists_context` retains its provisional-property function binding difference; neither profile asserts a reference pass. `indents_auto` retains the user-agent-dependent region auto-overflow difference; `indents` selects visible overflow explicitly and verifies negative outdents. `corresponding` covers relative/physical precedence and multicolor miters; its strict report retains a one-pixel corner difference between FOP clipped strokes and filled polygons. `conditional` retains sparse compound components and user-agent medium-width differences; `conditional_components` supplies all lengths but retains auto-overflow differences. `conditional_visible` supplies every length and visible overflow and requires matching border/background bounds on all three pages. `proportions_columns` verifies fixed and weighted tracks with each column visible on all three pages; `proportions` retains the strict repeated-color visibility failure where a spanning cell covers a column background identically in both hosts. `numbered_columns` checks decreasing column/cell numbers and implicit endpoints across spanning/continuing rows. `table_furniture` requires first-page-only headers and terminal-page-only footers, including their absence on every other page. `expressions` checks FO arithmetic in sheet/style dimensions, proportional weights and rounded spans against the same visible three-page table geometry. `parent_values` checks whole-property computed parent/inherited queries, root FO initials and nested inherited indents across three pages. `property_bindings` exercises cross-property color and arithmetic font/indent queries through native CSS-variable bindings. `nearest_values` also selects a distant authored font owner and a shorthand padding owner through common ancestor queries. `percentage_indents` checks inherited and mixed percentage indents in nested cell continuations; `percentage_indents_fractional` retains the strict fractional-edge clipping/fill difference, with the same vector geometry. `proportions_affine` checks mixed fixed/proportional expressions with every column visible. The equivalent scaled `proportions_mixed` profile retains a strict failure: FOP 2.11 does not scale its accumulated proportional factor for a scalar product, so its table exceeds the declared width. Both profiles require exact FO/native output parity. `decoration_bindings` checks logical border-color and compound-length queries, computed font style/alignment and paragraph limits through common bindings; its strict FOP report retains the one-pixel clipped-stroke/filled-polygon corner difference. `direct_cells` checks grouped direct cells, row/column spans, repeated furniture and a continued cell against equivalent native transparent rows. `dimensional_arithmetic` checks intermediate unit powers and cancellation in sheet dimensions, columns, computed parent-font queries and continued block indents against literal native output. `space_bindings` checks computed space-range components and nearest compound assignments across continued table content; its strict FOP 2.11 report retains unknown-component-property diagnostics and resulting geometry differences. `rgb_expressions` checks channel arithmetic, rounding and computed numeric ancestor bindings through common CSS colors; exact FO/native parity is required, while its strict FOP report retains rejected numeric-object string conversions and fallback colors. `rgb_percentages` covers function-specific percentage conversion, nested numeric functions and computed bindings; it retains FOP's arithmetic color-string/context failures, with a separate literal-percentage three-page reference recorded in the implementation ledger. `policy_bindings` checks numeric keep and keyword space-policy references against independently authored native values, including observable colored blocks around the chosen page boundary. Its strict FOP report retains dotted-component lookup failures and the resulting different break. `decoration_expressions` adds arithmetic in padding and border shorthands with physical-longhand precedence; its strict FOP report retains arithmetic RGB conversion failures. |

`test/js/array_iterator_generic.js` guards generic deferred/live Array iterators.
`test/ui/dom/collection_iterators.json` checks canonical DOM/CSSOM value
iterators, CSS style enumeration, live mutation and proxy receiver errors; run
it with `--suite dom --test collection_iterators` in AUTO, AST or MIR.

The MIR forced-GC sweep checks executed rooting paths (D6.3.1–D6.3.4), with
one unstressed reference plus three GC schedules per Lambda script and two
per JS script. Reviewed scalar-only/`NO_GC` emission probes listed with reasons
in `test/mir/gc_backend_parity.tsv` instead retain native/MIR-interpreter output
parity, alongside their separate emission checks. New fixtures default to full
stress; a missing policy file or stale entry fails the gate. Removing an entry
returns that fixture to full stress. `make test-mir-gc-stress-full`
(or `LAMBDA_MIR_GC_FULL=1`) restores every GC schedule for those probes.

The DocBook reference gate exports all eight publications in one Lambda process
per output mode, sharing package compilation while rebuilding each publication.
Single-page and chunked output retain complete body comparisons, chunk filename
checks and local resource/link validation. Math SVG snapshots retain font
declarations and geometry, normalizing only the installation path and custom
font payloads. Bundled font URLs must name readable distributed files and
contain no base64 font data (D10.2.4); bytes-only custom fonts retain their
data-URL snapshots.

Lambda emission fixtures execute in batches of 32 through `test-batch`, which
resets the heap, roots, module state and Inputs between scripts (D6.4.3).
GTest filters and shards select the batch contents; every script retains its
own result; batch execution time is charged to its first requesting GTest case.
Missing, duplicate, malformed or truncated results and process
teardown failures fail the batch without retries. JS and additional lifetime
regressions keep separate processes. `LAMBDA_MIR_GC_BATCH_SIZE=1` restores
standalone execution; values up to 128 select a different batch size.
`make test-mir-gc-stress ARGS='--gtest_filter=*gc_parse_merged_text*'` runs a
focused check. A diagnostic line reports the actual process count.

Keep allocation churn and extra package fixtures small: collecting at every
allocation repeatedly scans retained objects. The music sweep uses
`music_gc_roots`; its full A4/reflow matrix remains in `music_layout`'s golden
test. Time the gate with a release host (`make build-release-compile`, then
`make test-mir-gc-stress`).

## 5. External test data

Run `./setup-test.sh` once per clone (`LAMBDA_TEST_DIR=<dir>` overrides the `lambda-test` submodule). It clones `ref/wpt` at a pinned commit and links each top-level corpus directory from `lambda-test/` as `test/<name>`, except YAML, which the input suite reads directly from `lambda-test/yaml`. It also installs the locked `test/render` npm dependencies used by the visual baseline and DevTools screenshot tests.

Run `npm ci --prefix test/render` after linking the corpus to install the locked dependencies for the Radiant visual baseline and DevTools screenshot tests.

| Path | Source | In git? | Used by |
|---|---|---|---|
| `test/js262` | `lambda-test/js262` | ignored link | `test_js_test262_gtest` |
| `test/layout` | `lambda-test/layout` | ignored link | `make layout`, page-load, fuzzy, radiant-view, UI fonts (`test/layout/data/font`) |
| `test/render`, `test/pdf` | `lambda-test/{render,pdf}` | ignored links | `make test-render`, `test_pdf_render_visual_gtest` |
| `test/markdown`, `test/media`, `test/jquery-ui` | `lambda-test/*` | ignored links | source-pos tests, `test_video_gtest`, UI `dom` fixtures |
| `lambda-test/editing` | read directly | not linked (`test/editing` is a tracked dir) | `test_chromium_contenteditable_gtest` |
| `ref/wpt` | WPT clone at the commit pinned in `setup-test.sh` | ignored | WPT runners |
| `ref/test262`, `ref/node` | manual checkout (`setup-test.sh` does not fetch them) | ignored | Test262, Node official tests (`make node-shim`) |
| `lambda-test/yaml` | YAML Test Suite snapshot at the pinned upstream revision | tracked source | `make -C lambda-input test-input-baseline` runs `test_yaml_suite_gtest` directly from this path |

## 6. Updating goldens and baselines

Update one only when the behavior change is intended, and cite the `S#`/`D#` ruling in the commit (AGENTS.md rule 17).

| Artifact | How |
|---|---|
| Lambda `.txt` / std `.expected` | Write it from `./lambda.exe [run] <file>` output (the text after `##### Script`). Add a `.mac.txt` (or `.linux.txt`/`.win.txt`) only for real platform differences. |
| `.mir-check` sidecars | Edit by hand. Assert names and instruction shapes, never raw immediates. |
| `test/mir/mir_budgets.json` | Raise a threshold by hand in the same commit as the reviewed growth. The ratchet never edits it. |
| Interp subset lists | `make interp-sweep` |
| Semantics manifest (verified set + pending census) | `make semantics-verify ARGS='--update'` |
| Layout suite `baseline.txt` | `make layout suite=<dir> update=1` |
| Layout page snapshot | `make layout-snapshot suite=page` (check with `layout-snapshot-check`) |
| Render baseline | `make test-render suite=<suite> update=1` |
| Test262 / Node official | `make test262-update-baseline` / `make node-update-baseline` |
| WPT runners | `WPT_<AREA>_UPDATE_BASELINE=1 ./test/test_wpt_<area>_gtest.exe` |

Debugging: `./log.txt` holds the runtime trace, debug builds dump JIT'd MIR to `temp/mir_dump.txt`, and `node test/test_run.js --raw` shows unformatted output.

## 7. Common single-test commands

### Sync demo

`lambda demo sync` opens the [LAN sync demo](demo/sync/README.md).
`python3 test/demo/sync/test_sync.py` checks real automatic pairing, external
file sync, offline moves, restart without pairing and spent-code rejection.
`RadiantViewTest.SyncDemoFirstRunAndPairingForm` checks first-run UI and validation
under forced/poisoned GC with isolated paths and no Keychain writes.
The `sync_pairing` and `sync_agent_recovery` procedural goldens pin protocol
rejections and unfinished-install startup recovery.

### Sync discovery and connectivity

`python3 test/sync_connectivity/test_goldens.py` reuses exact sync goldens and
serializes shared fixture paths across tiers. `--gc` selects eleven focused
RTC/signaling/binding/cancellation/pairing/restart/watcher/installation cases
with the existing 300-second budget.
The full burst filesystem scenario remains ordinary timed acceptance; its
allocation-forced GC timing limit is recorded as SD-05 in the
[LAN event plan](<../vibe/impl/Lambda_Impl_Sync_LAN_Events (done).md>).
`test_connectivity.py` runs private Bonjour discovery, large binary DataChannel
transfer and interrupted-process recovery. `test_signaling.py` adds actual S3,
fresh finite function invocations, withheld-answer fallback, direct recovery and
process-instance replacement; supply `LAMBDA_CLOUD_TEST_STORAGE_FILE`.
`test_lan_events.py` checks OS-triggered delivery, idle scan suppression,
bidirectional connection reuse/closure, simultaneous changes, external saves,
restart catch-up and three-peer fan-out. Native watcher checks require OS
notification access in addition to local-network access; a restricted sandbox
can deny the macOS event service. Run this gate on the native host.
Select the tier with `LAMBDA_EXEC_BACKEND` and executable with `LAMBDA_SYNC_EXE`.
Platform dependency setup prepares pinned RTC dependencies automatically;
`make build-sync-connectivity` runs the step separately. The shared JSON recipe
uses Premake/Make and the host's mbedTLS 3 provider, with plog statements disabled
in release dependency archives (D9.1.5). `python3 test/test_setup_deps.py` checks
platform setup order and failure propagation. Build and native RTC verification
are recorded in the [dependency build plan](<../vibe/impl/Lambda_Impl_Sync_Dependency_Build (done).md>).

`benchmark_warm.py --seed-files 10 --samples 10` measures independent native
agents on one host using a release executable. It verifies connection reuse,
exact bytes, source capture and completed destination installation, and writes
settled/continuous distributions under `temp/sync-warm-latency/`. Its default
gate requires every installation sample below one second. Use `--seed-files 100`
and `--peers 3` to broaden the workload; these are qualification runs, not a
claim that the current implementation meets that target. The `sync_warm_protocol`
golden checks atomic bundle/delta rollback, idempotency, typed cache validation
and separate disk/managed writer streams. See the
[latency checkpoint](../vibe/impl/Lambda_Impl_Sync_Warm_Latency.md) for measured
failures and the limits of current validation.
The full native sync golden set requires that prepared dependency; a function
runtime that only serves HTTP/object storage can omit it.
See [API and limits](../lmd/package/sync/CONNECTIVITY.md) and the
[implementation record](<../vibe/impl/Lambda_Impl_Sync_Connectivity (done).md>).

### Sync recovery and scale

`python3 test/sync_scale/test_goldens.py` runs every sync golden with exact output,
normal exit, batch markers and the unchanged 60-second deadline. Select `auto`,
`interp` or `jit` with `LAMBDA_EXEC_BACKEND`. `--gc` selects five focused streaming,
audit and retention fixtures with the existing 300-second GC/poison budget.
`test/sync_scale/test_recovery_scale.py` exercises real isolated S3, native peer
transfer above 8 MiB, missing-catalog recovery, interrupted verification, changed
ETags, repeated retained-copy reuse and an offline returning device. Supply the
protected store config through `LAMBDA_CLOUD_TEST_STORAGE_FILE`. It owns/reaps its
client/function processes; the operator owns the separate S3 backend. Qualification
and capacity evidence live in [the implementation plan](<../vibe/impl/Lambda_Impl_Sync_Recovery_Scale (done).md>).

### Sync history and maintenance

`./test/test_lambda_gtest.exe --gtest_filter='*sync_*'` includes the six new
retention policy/repository/history/cloud/offline/GC fixtures and their goldens.
Loopback listener fixtures need local network permission. Select execution with
`LAMBDA_EXEC_BACKEND=auto`, `interp` or `jit`.
`python3 test/sync_retention/test_stress.py` reuses the existing exact-golden
300-second GC/poison runner with the small retention storage case added; ordinary
fixture deadlines are unchanged. The optional large `--full` stress profile
remains unqualified as recorded under LR01-24.

`python3 test/sync_retention/test_retention.py` uses independent native clients,
an isolated real S3 backend and one-request function children. Supply
`LAMBDA_CLOUD_TEST_STORAGE_FILE` as described in
[the deployment guide](../deploy/sync_cloud/README.md). It exercises authorized
old-key deletion, offline return, cache hydration, lost cut responses, a killed
SQL/filesystem prune step and scheduled bounded maintenance. It never uses a
production repository. Helpers named `_*.ls` are process drivers, not discovered
golden fixtures. API/bounds: [maintenance](../lmd/package/sync/MAINTENANCE.md).

```bash
# Lambda script golden (full name: AutoDiscovered/LambdaScriptTest.ExecuteAndCompare/<name>)
./test/test_lambda_gtest.exe --gtest_filter='AutoDiscovered/*proc_array_view_admission'
LAMBDA_EXEC_BACKEND=jit ./test/test_lambda_gtest.exe --gtest_filter='AutoDiscovered/*'   # pin a tier
./lambda.exe run test/lambda/proc/array_view_admission.ls      # reproduce by hand; diff against the .txt

./test/test_lambda_extended_gtest.exe --gtest_filter='AutoDiscovered/*ext_*'
./test/test_lambda_std_gtest.exe --gtest_filter='Std/*core_datatypes_integer_basic'
./test/test_lambda_runtime_gtest.exe --gtest_filter='NegativeScriptTest.*Counted*'
./test/test_mir_emission_gtest.exe --gtest_filter='Fixtures/*action_c_async_boundary'
./test/test_interp_gtest.exe --gtest_filter='P0Subset/*'
./test/test_js_gtest.exe --gtest_filter='JavaScriptTests/*advanced_features'
./test/test_ts_gtest.exe --gtest_filter='TypeScript/*arrays'
./test/test_js_test262_gtest.exe --prelim                      # bounded preflight
./test/test_ui_automation_gtest.exe --suite baseline --test test_click_elements
make layout test=baseline_301_simple_margin                    # one layout file vs browser reference
make layout suite=wpt-css-box                                  # one layout suite
node test/test_run.js --target=lambda --category=baseline --exclude-test=test_js_gtest
```

**PDF output goldens.** `PdfFileOutput.*` requires each `test/lambda/pdf/output_*.ls` PDF to match its `output_*.golden.pdf` object for object, with Flate streams compared after inflating, so zlib builds that compress differently still match. When a change to the PDF writer is intended, regenerate the PDF and accept it. For `output_phase6` the `accept` step also renders the page with poppler (`pdftoppm`, `pdfinfo`) and checks 14 pixel colours, which is the independent visual check:

```bash
./lambda.exe run test/lambda/pdf/output_phase6.ls && python3 test/pdf_output_check.py temp/pdf_lambda_phase6.pdf accept test/lambda/pdf/output_phase6.golden.pdf phase6
```

The other two fixtures use `accept test/lambda/pdf/output_resources.golden.pdf` with no kind, and `accept test/lambda/pdf/output_pages.golden.pdf 3`.

Gotchas:
- In `test_lambda_gtest`, the gtest filter also chooses which scripts the batch runs, so a narrow filter is fast. `test_lambda_std_gtest` always batches all of `test/std`.
- The display-list, state-store, DOM-range and media-player tests link against `test/*_stubs.cpp`. A new `radiant/` symbol that code calls needs a stub there, and only `make build-test` catches a missing one.
- The `LAMBDA_BASELINE_TEST_PROJECTS` and `RADIANT_BASELINE_TEST_PROJECTS` lists derive from the runner selections used by the gates.

WebAssembly build and tests: `make build-wasm`, `make test-wasm`, and [`doc/dev/Lambda_WASM_Build.md`](../doc/dev/Lambda_WASM_Build.md).

### Lambda UI dtna

`make test-ui-dtna ARGS='--jobs 1'` checks the 73-entry feature manifest,
package goldens once on the selected default backend (**D8.3.2**), state-store
regressions, and the manifest-owned `dtna` native UI suite on forced
interpreter/JIT paths. The package goldens use the ordinary discovered batch,
sharing imported modules (**D9.3.3/D8.3.5**); no separate contract runner repeats
them. Document-error teardown still runs on forced interpreter/JIT with the
button module that owns the validation error, keeping its imports local.
The shared Radiant baseline also
includes this suite. The galleries are `test/ui/dtna_gallery.ls` and `test/ui/dtna_data_gallery.ls`; the JSON-formatted
coverage inventory uses `.manifest` because every `.json` under `test/ui/` must
be an executable fixture with exactly one owner.

Pure/API goldens: `test/lambda/ui_dtna/`. Native click/type/keyboard/style checks:
`test/ui/dtna/`. Coverage and remaining scope:
`test/ui/dtna_reference/catalog.manifest`. The gallery capture is a native
inspection artifact, not an AntD visual-equivalence baseline.

The galleries, native component pages and reference foundation author
`<dtna.*>` elements and apply the imported view templates (**S12.1.3**).
Stateful fixtures keep stable logical component bindings across parent redraws;
native HTML remains where it isolates engine behavior or exposes test outputs.
Constructor API/validation goldens and `dtna_error_document.ls` retain explicit
constructor calls to exercise that interface.

The URL clone ownership control (`./test/test_url_gtest.exe --gtest_filter='UrlCloneOwnershipTest.*'`) runs with allocation tracking and checks clone/free balance, retained components after source release and absent-component preservation. It covers the resource-base clones used by FO/native graphic exports under D5.5.1/D5.1.4 and D9.1.2.

### Lambda UI clay

`make test-ui-clay ARGS='--jobs 2'` checks the 59-component theme catalog,
source contracts and native interactions on interpreter, automatic and JIT paths.
Source goldens: `test/lambda/ui_clay/`. Native fixtures: `test/ui/clay/` and
`test/ui/clay_{gallery,components}.json`. The Radiant baseline includes `clay`.
See [the Clay guide](../doc/Lambda_UI_Clay.md) for the surface and current limits.

### Lambda UI blade

`make test-ui-blade ARGS='--jobs 2'` checks the 64-component fantasy theme,
18 vector illustrations, source contracts, and native RPG/control/collection
interactions on interpreter, automatic and JIT paths. Source goldens:
`test/lambda/ui_blade/`. Native fixtures: `test/ui/blade/` and
`test/ui/blade_{gallery,components}.json`. The Radiant baseline includes `blade`.
See [the Blade guide](../doc/Lambda_UI_Blade.md) for widget props and limits.
