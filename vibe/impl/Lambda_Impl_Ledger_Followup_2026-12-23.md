# Lambda ledger repairs under existing rulings

The December 23 pass started at `025a7356b` on `master`. The qualification
uses the macOS split debug host and a separate ASan link check. Logs and
reduced cases are under `temp/lambda-ruling-free-fixes/`.

| Record | Implementation and verification |
|---|---|
| LR02-36 · S16.9.8, D9.3.5 | Both parsers require the alias on a quoted import root. Production S16 passes 493 cases and the pinned Tree-sitter harness passes 480. The harnesses isolate their generated cases so simultaneous runs exercise the right source. |
| LR01-25 · D9.1.5 | The split host now applies the generator's ASan profile options. The generator tests pass and `otool` confirms the ASan runtime dependency in `lambda-debug-asan.exe`. |
| LR07-69 · D7.2.1, D7.3.1 | Boxed builtin references use the registry's native call metadata. `builtin_function_values` checks boxed, raw Boolean and raw numeric results across tiers, including forced GC with poisoning. The existing builtin fixture now checks invocation as well as identity. The print adapter handles the registered variadic call. |
| LR03-33 · S2.1.1v4, S2.1.2, S5.5.2, S5.6.2 | Container patterns compare declared fields and slots, including recursive pairs. Kind reflection normalizes for equality and hashing while retaining the shape for inspection. The expansion fixture checks a structural alias through membership and the kind through reflection. The focused golden passes on all three tiers with forced GC and poisoning. |
| LR07-72 · D6.3.2, D6.3.3 | Lexical scopes and translation-unit-local symbols distinguish unrelated calls. The effect audit drops from 13,710 findings to 39. Unit tests cover symbol resolution and commented metadata. The remaining reachability checks and three persistent-root rollback reports keep the aggregate audit red. |
| LR13-3, LR13-9 · D8.1.1, D9.1.1v4, S11.4.6v4 | Root selection walks the current parsed declarations. Explicit roots, the conventional `Document` root and declaration-order defaults share the loader. The HTML schema declares its default root. The regular Lambda baseline now includes the three validator suites. The focused gate passes 103 checks and skips six. The legacy suite has 87 disabled cases. |
| Midtown · S1.6, SI3v2, D6.2.3 | Compact capture emitted a fresh register for a helper that returns its input. The original register now survives through the last use, so the scalar-home allocator cannot give its slot to a later result while it is live. The unchanged Midtown golden passes on all tiers and runs in the tier-parity gate. |
| LR02-38 · D5.2.5, S7.4.4 | AST dumps now initialize and release the shared compiler diagnostic list. The rejected view and imported module both exit 1 and report zero live allocations in DEBUG memtrack. |
| HTTP diagnostics · D11.1.2 | Target resolution, fetching, downloads, cache and CLI diagnostics share the Input URL label, which omits user info, query and fragment. The original URL remains available to the request implementation and the response. The URL unit and a local fetch failure with a dummy query pass. |
| Independent libuv providers · D7.5.1, D7.5.2 | Each independent scheduler owns its native provider. Thread workers use the same ownership and route their wake handles by scheduler. JavaScript and document hosts explicitly borrow their host loop. The chart/PDF shared-code stress and isolated-slab replay finish through teardown. The Input provider gate passes six tests and the CSS host gate passes 187. |
| LR01-24 · D6.3.6, D6.4.3, S12.4.4v4 | The existing terminal timeout path survived a 60-second forced-GC replay and a one-second SQLite interruption. Both workers returned 124 and their neighbors ran in fresh workers. The timeout remains visible in the batch results. |

The TeX reader's original imported record-field probe compiles on interpreter
and JIT (S11.1.6v3, S11.4.8v2). The empty binary filter returns `null` on
both tiers (S2.2.2v2, S10.1.6v2). These ledger updates record requalification.

## Remaining qualification and decisions

- The scoped native concurrency stress and document shutdown cases pass.
  The complete native suite passes 97 of 99. Two script-cache cases fail on
  binder admission and document reference lookup. Their underlying script
  diagnostics also appear on the prior `lambda-static.exe`.
- The Lambda baseline with local media and loopback access passed 5,381
  cases with six skips, including 368 MIR forced-GC cases. Its report is
  `baseline-unsandboxed.log`. The exact-root gate's runtime goldens pass
  through the static effect audit, which still reports 39 findings.
- The shared JS and document host reactor still needs the remaining provider
  integration under D7.5.1. The optional full forced-GC sync workload remains
  a separate budget from LR01-24's verified terminal exit.
- Papertrails needs the Homer source and a symbolized replay (D6.3).
  LR07-73 needs Windows provider verification (S2.4.5v6, S2.4.8).
- The MySQL RDB session setting depends on the server. The documented
  read-only database credentials are the access boundary (D11.1.2).
  Stronger runtime enforcement needs a connection or SQL contract ruling.
