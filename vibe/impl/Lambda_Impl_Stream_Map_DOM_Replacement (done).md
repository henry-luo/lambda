# Stream-map JIT and nested-array DOM replacement

**Status:** complete. **Date:** 2026-12-31. **Authority:** S1.6, D4.3.2; S2.6.4, D5.5.1–2.
**Scope:** qualify the TeX dynamic stream-map report and repair DOM replacement.
No formal ruling changes.

## TeX dynamic stream-map qualification

The copied current `lmd/package/doc/latex/tex_engine` module has its
`source_input is map` guard removed in `start_package` only. Eager JIT accepts
`expansion.expand(stream.from_reader(reader.reader("x")), 100)^`. Its output
matches the interpreter byte for byte, both before and after the native rebuild.
The recorded E501 does not reproduce on this checkout. No new compiler fix or
historical common cause is claimed (S1.6, D4.3.2).

`test/mir/lambda/dynamic_stream_map` retains a smaller dynamic projection and
propagated-call fixture, its golden, and an eager-emission sidecar. It verifies
valid stream data, unchanged original data, propagation and admission failures.
It is automatically discovered by the MIR emission and GC stress gates.
The package's validation guard remains unchanged.

## DOM root cause and repair

Three `dom_replace_child_bridge` branches updated backing only if
`dom_backed_node_index` returned a direct parent slot. A child inside a nested
content array has no such slot. The generic fallback only rewired DOM links;
serialization and subsequent reconstruction retained the old node and omitted
the replacement. The moved node also remained in its source backing.

The bridge now shares the existing backing-aware element/text insertion and
child-removal helpers. Those helpers already locate and copy nested paths,
publish document-owned data, and update both trees. The duplicated replacement
branches are removed; observer publication remains one replacement record.
No input-owner or vendor code changes are needed (S2.6.4, D5.5.1–2).

The new host regression constructs two nested array levels around a live child,
then invokes JavaScript `replaceChild` for all four element/text combinations.
It checks return and node identities, sibling links, source detachment, one
observer record, HTML serialization, a rebuilt DOM, old array snapshots and
explicit garbage collection. It fails against the original runtime archives
and passes after the repair.

## Verification

Evidence directory: `temp/stream-dom-fixes/`.

- `make build`: passed.
- MIR `dynamic_stream_map` emission and golden: 2/2 passed.
- MIR `dynamic_stream_map` forced/seeded/poisoned GC: passed.
- New fixture on interpreter/AUTO/JIT, normally and with every-allocation GC
  and poisoning: 6/6 golden comparisons matched.
- Unguarded copied TeX module: rebuilt JIT output matched interpreter.
- Document integration: 429/429 headless cases passed; the native resize case
  passed outside the sandbox (430/430 total).
- WPT replacement: two passing cases and two existing known skips, identical
  to the unchanged `lambda-static.exe` control. WPT range selection retained
  two passing cases and four known skips; no harness or baseline edits.
- Lambda-owned baseline rerun outside the sandbox: **5,231/5,231 passed**,
  including MIR emission **597/597**, MIR GC **369/369**, JavaScript **585/585**
  and Lambda script/runtime **2,512/2,512**. The validator category from the
  initial full aggregate passed **103**, with **6 existing skips**. Combined
  baseline qualification: **5,334 passed, 6 skipped, zero remaining failures**.
  Evidence: `lambda-baseline-native.log`, `lambda-native-results/test_summary.json`
  and the initial `lambda-baseline.log`.

The initial broad document run stopped at native resize because the sandbox
could not access macOS window services. It was terminated and that case was
rerun successfully outside the sandbox. Localhost server and native media
baseline cases also require an unsandboxed retry. These restrictions do not
change the test selection or assertions.
