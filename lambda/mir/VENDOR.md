# Vendored MIR

This is a vendored copy of [MIR](https://github.com/vnmakarov/mir), the JIT
compiler backend Lambda uses for `transpile-mir.cpp` (MIR Direct). Its C
frontend is no longer reachable from the Lambda CLI; it is retained because
Jube hosts it as a guest runtime and the benchmark suite uses `c2m` as a
native reference.

| | |
|---|---|
| Upstream | https://github.com/vnmakarov/mir |
| Commit | `99c65079038f3ba9242ef646f308c266cfd7a8e5` (2024-08-29) |
| Local patches | `patches/mir-rotr.patch`, `patches/mir-alloca-branch-fix.patch`, `patches/mir-release-func-ir.patch`, `patches/mir-spilled-reg-bounds.patch`, `patches/mir-self-phi-copy.patch`, `patches/mir-conventional-ssa-self-loop.patch`, `patches/mir-aarch64-long-branches.patch`, `patches/mir-aarch64-memory-validation.patch`, `patches/mir-phi-address-snapshot.patch`, `patches/mir-aarch64-lazy-wrapper-branch.patch` |

**The patches under `patches/` are already applied to the source here.** They
are kept as the record of our delta versus upstream, so a future re-sync can
replay them onto a newer MIR. They are *not* applied at build time — doing that
would rewrite tracked files on every build.

`make verify-mir-patches` checks the invariant: it clones pristine upstream at
the commit above, applies every `patches/mir-*.patch`, and diffs the result
against this directory. Run it after editing anything here by hand.

## What is vendored

Only what `libmir.a` needs, plus licence and docs — about 2.7 MB:

- all top-level `mir*.c` / `mir*.h` (core, interpreter, and every target backend)
- `real-time.h` (included by `mir-gen.c` and `c2mir/c2mir.c`)
- `c2mir/` source and the `mirc` headers for all five architectures
- `GNUmakefile`, `check-threads.sh`, `.clang-format`, `LICENSE`, upstream docs

Dropped from upstream: `c-benchmarks` (45 MB), `c-tests`, `adt-tests`,
`mir-tests`, `mir-utils`, `mir2c`, `llvm2mir`, `.github`, the SVGs, and
`CMakeLists.txt` (it references directories the trim removes — build with
`GNUmakefile`, which is what the top-level Makefile does).

`check-threads.sh` is load-bearing, not documentation: `GNUmakefile` shells out
to it, and if it is missing the build silently drops `-DC2MIR_PARALLEL` and
`-lpthread`.

## Building

Driven from the top-level Makefile, which builds only the `libmir.a` target
(`mir.o` + `mir-gen.o` + `c2mir.o`); MIR's own executables are not vendored.

```
make build-mir     # build lambda/mir/libmir.a
make clean-mir     # remove build outputs, keep the source
```

`GITCOMMIT` is pinned to the upstream commit on the command line. Left alone,
`GNUmakefile` computes it with `git log -1`, which inside this repository
resolves to *Lambda's* HEAD and would rebuild all of MIR on every commit.

## Re-syncing to a newer upstream

1. Clone upstream at the new commit.
2. Apply each `patches/mir-*.patch`; fix up any that no longer apply.
3. Copy the vendored subset above over this directory.
4. Update the commit in this file and `MIR_UPSTREAM_COMMIT` in the Makefile.
5. `make verify-mir-patches && make build-mir && make test-lambda-baseline`.

## Local patches

### `mir-aarch64-lazy-wrapper-branch.patch` — range-check lazy wrapper jumps

Approved by the user on 2026-12-31 under AGENTS.md rule 16. ARM64 lazy
wrappers jump to one shared register-saving epilogue. Code holders can be
more than 128 MiB apart; truncating the immediate displacement then selects
an unrelated address. Keep the immediate branch within its signed range;
otherwise load the epilogue address into scratch register x9 and branch
indirectly. The existing code-publication retry handles the longer wrapper.

Touches only `_MIR_get_wrapper` in `mir-aarch64.c`. Lambda's native JS MIR
tests cover near and 256 MiB-separated code holders, including actual
execution with integer and floating arguments. Hotwire exercises the original
large-module failure. This supports private-unit first-use native generation
without changing JS tiers or semantics (D8.4.2, D8.4.4).

### `mir-rotr.patch` — adds `MIR_ROTR`, a 64-bit rotate-right

Lambda's inline double-boxing path emits `ROTR bits, 63` (rotate left by one,
expressed as rotate right by 63) to move a double's sign bit into the tag
position without a call — see `emit_box_double` in
`lambda/runtime/transpile-mir.cpp` and its LambdaJS twin in
`lambda/js/js_mir_calls_boxing_types.cpp`. Touches `mir.h` (opcode), `mir.c`
(insn_desc), `mir-interp.c`, `mir-gen-x86_64.c`, and `mir-gen-aarch64.c`.

Rotate-*left* is deliberately absent: aarch64 has no rotate-left instruction,
and every rotate-left by n is a rotate-right by 64−n, so one opcode covers both
directions without a per-target lowering.

### `mir-alloca-branch-fix.patch` — `func_alloca_features` branch handling

Ends the "top alloca" window at any branch, not only at a label.

### `mir-release-func-ir.patch` — adds `MIR_release_func_ir`

Frees a generated function's IR — its insn lists (`insns`, `original_insns`)
and per-func register tables — while keeping the item, its thunk, and the
published machine code callable. MIR retains the IR after `MIR_gen` (the
generator machinizes a *duplicate* and restores the original) only for
re-generation, link-time inlining, the MIR interpreter, and lazy generation;
once a sealed Lambda module context has generated everything, none of those
apply and the IR is pure dead weight (~32 + 48·nops bytes per insn).

Touches `mir.h` (decl) and `mir.c`: the new API next to `remove_func_insns`, a
NULL guard in `func_regs_finish` so `MIR_finish` stays safe after an early
release, and `process_inlines` refusing empty bodies so a released function
degrades to a plain call instead of being "inlined" as nothing. Used by
`jit_release_generated_ir()` in `lambda/runtime/mir.c` after the final
link+gen of a module (skipped for MIR-interp scripts and lazy-pending
functions via the `func->machine_code != NULL` gate; `LAMBDA_MIR_KEEP_IR=1`
disables it).

### `mir-spilled-reg-bounds.patch` — bounds spilled-register operand rewrites

Adapted from [upstream PR #468](https://github.com/vnmakarov/mir/pull/468).
In `try_spilled_reg_mem`, register coalescing can make an instruction's output
and both inputs refer to the same spilled register (`dmul r, r, r` or
`dsub r, r, r`). The two-entry undo array then overflows when assertions are
disabled. On Linux x86-64 this triggers the stack protector in the `tune27`
nullable-float and `larceny_ray2` fixtures; other targets can avoid this
allocation pattern or fail to detect the overwrite.

The patch expands the array to three entries and checks its capacity before
changing an operand. If it fills, prior substitutions are restored and normal
register reload handling continues. The runtime check also protects
instructions with more operands, including variadic instructions.

Touches only `mir-gen.c`. Regression coverage comes from the existing
`tune27_float_literal_nullable` MIR emission and forced-GC fixtures, the
`Tune27FixturesAgreeOnEveryTier` parity test, and `larceny_ray2` in the Lambda
script corpus (D8.6.2–D8.6.3).

### `mir-self-phi-copy.patch` — keep self-only phis until unreachable cleanup

When GVN removes entry edges to an unreachable loop, a phi may be left with
only its own back-edge value. The ordinary two-operand-phi copy rule then
redirects the phi's users to that same phi and frees it, leaving dangling SSA
definitions. On the `navier_stokes` compiler input, a later branch reads the
freed `bb_insn`; ASAN reports a heap-use-after-free in `gvn_modify`.

The patch excludes a self-referential phi from copy substitution. Such a phi
has no distinct replacement definition; the existing unreachable-code cleanup
removes its loop. Other phi copies continue to optimize normally. The focused
standalone MIR replay and the Navier–Stokes release/ASAN runs cover this case.
The diagnostic and original ASAN trace are preserved under
`temp/tune32-phase2/` (D8.6.2–D8.6.3).

### `mir-conventional-ssa-self-loop.patch` — keep a phi's old value for a self-loop's branch

`make_conventional_ssa` puts each phi argument's move at the end of the
predecessor block, before that block's terminating branch. When every use of
the phi result is in the phi's own block, it renames the result to the new
variable instead of copying it after the phi. That shortcut is wrong for a
single-block loop whose terminating branch uses the phi result: the back-edge
move now runs before the branch, so the branch reads the next iteration's
value. At `-O2`/`-O3`, `while (hops-- > 0) f = f->env;` ran one iteration short.
The C front end's MIR is correct at every level; only the generator's
out-of-SSA step was wrong. It was found through the C2MIR jq-core VM's
`frame_hop` (`vibe/impl/Lambda_Impl_Jq_Tests.md`).

The patch keeps the ordinary path (the result stays live, copied from the new
variable after the phi) when the use is the terminating branch of a block that
is its own predecessor. All other phis keep the shortcut.

## Not vendored: the NULL-label workaround

An earlier local MIR tree carried ~50 lines in `mir.c` and `mir-gen.c` that
made MIR tolerate branch instructions with NULL or dangling label operands:
`remove_unused_and_enumerate_labels` stopped freeing removed labels,
`redirect_duplicated_labels` NULL-checked before dereferencing `->data`, and
`MIR_link` / `generate_func_code` deleted any instruction carrying a NULL label
operand.

It is deliberately excluded. Deleting a branch instruction silently rewrites
control flow, and the real defect was upstream of MIR: the JS→MIR transpiler
emitting branches to labels never inserted into the function (see the comment
at `lambda/js/js_mir_function_class_lowering.cpp:3845`). That is fixed at the
emission site, and LambdaJS additionally validates for NULL labels before
linking. Across the full Lambda + Input baseline the workaround's diagnostics
never fired.

### `mir-aarch64-long-branches.patch` — relax overflowing ARM64 branches

Approved 2026-10-15 after the JS MVP jq replay exposed a conditional backward
branch spanning more than 1 MiB. Whole-function code generation masked the
19-bit displacement without checking its range; the resulting `cbnz` jumped
2 MiB beyond the intended label into writable non-executable memory.

Re-emit the function with only overflowing short references widened, repeating
until every displacement fits. Conditional branches invert their condition and
skip a 26-bit unconditional jump. A distant label address uses a rebased literal.
Re-emission recomputes labels and switch-table alignment; short functions retain
the same instruction bytes. Unrepresentable 26-bit branches report an error.
The basic-block generation path is unchanged.

Touches only `mir-gen-aarch64.c`. The ARM64 long-branch/label-address test in
`test/test_mir_emission_gtest.cpp` and the jq replay exercise the repair
(D8.6.2–D8.6.3). Diagnosis: `temp/mvp_perf_repair_20261015/jq-branch/lldb.log`.

### `mir-aarch64-memory-validation.patch` — validate addresses in byte units

Approved 2026-10-16 after the formal JS migration exposed unencodable packed
field addresses in Acorn, Joi, Moment and Pretext. A standalone MIR function
that adds 9 to its pointer and loads i64 reproduces the same matcher failure.

The address-folding predicate used log2(memory size), while the encoder uses
the byte size. It accepted i64 displacements 9, 33 and 42, which the encoder
cannot represent, and used zero as the byte-lane divisor. Use the same byte
scale as instruction matching. Invalid folded addresses retain explicit
pointer arithmetic; ordinary encodable addresses keep the existing encoding.

Touches only `target_memory_ok_p` in `mir-gen-aarch64.c`. The
`MirOptimizer.Aarch64PackedMemoryAddressesStayEncodable` test covers signed,
unsigned, float and double loads/stores at aligned and packed offsets and the
immediate-range boundary. Reproducer:
`temp/js_formal_mir_20261016/arm64_address_probe.c` (D8.6.2–D8.6.3).

### `mir-phi-address-snapshot.patch` — preserve saved loop values in address folding

Approved 2026-11-03, USER. MIR level 2 miscompiled the Lambda accumulator
with `continue`; standalone MIR reproduces it without any Lambda runtime.
Levels 0/1 return 9,990 for `[1, 2, 3, 4]`, while level 2 returned 8,991.

Conventional SSA assigns PHI registers on incoming edges. A move after the PHI
saves the current value; address folding must not bypass that saved value in
another block. The old test noticed only a PHI with a same-block predecessor,
missing multi-block loops. Reject cross-block PHI forwarding in the shared
address-folding guard; local PHIs and other stable expressions still fold.
All optimization passes remain enabled (S1.6, D8.2.6).

Touches `mir-gen.c`. The standalone `phi_saved_loop_value.mir` fixture and
`MirOptimizer.CrossBlockPhiAddressFoldingKeepsSavedValue` test cover both loop
copies, `continue`, a runtime handoff, empty input, and repeated calls at levels
0–3. The existing `proc/tune27_loop_accumulator.ls` checks the Lambda path.
