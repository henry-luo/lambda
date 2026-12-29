# Lambda Documentation Convention

**Version:** 1.7.0 (2026-11-19)

**Status:** normative for how Lambda documentation is organized, written, and
kept honest. Codifies the conventions previously scattered across CLAUDE.md
rule 17, the formal specs' own headers, and working practice.

---

## 1. The document tiers

| Tier | Location | Role | Authority |
|---|---|---|---|
| **Root ADRs** | `doc/Lambda_Formal_Semantics.md`, `doc/Lambda_Formal_Design.md` | Final rulings only — the single sources of truth | **Normative — wins over everything** |
| **Working design docs** | `vibe/*.md` | Secondary ADRs: history, alternatives, reasonings, detailed design | **Normative where no formal ruling covers the point** |
| **Impl plans & progress** | `vibe/impl/*.md` | Full implementation plans, phases, progress, status; issue-fix records | Informative (history) |
| **Issue ledger** | `vibe/Lambda_Issue_Ledger.md`, `vibe/Lib_Input_Issue_Ledger.md`, `vibe/Radiant_Issue_Ledger.md`, `vibe/jube/JS_Issue_Ledger.md` | Owner-specific issue records | Working records, not normative |
| **Reference grammar** | `lambda/tree-sitter-lambda/grammar.js` | Pseudo design doc: the whole surface language at one glance | **Third in the authority chain** — below vibe (it misses some corner cases) |
| **Developer guides** | `doc/dev/*.md` | How to build, test, lint and write code in this repo | Informative — never authority |
| **User-facing docs** | `doc/*.md` (everything else), `doc/tutorial/` | Formal user-facing language and tool documentation, and the tutorial | Descriptive of the rulings |

## 2. Authority and escalation

- **Authority order: Formal specs → vibe design records → the reference
  grammar (`lambda/tree-sitter-lambda/grammar.js`).** Nothing else is in the
  chain. `doc/dev` and `vibe/impl` are informative — they carry history and
  detail, never rulings.
- **The reference grammar is a pseudo design doc.** `grammar.js` shows what
  the surface language is like in one glance and is worth consulting as such;
  it fails to implement some corner cases, which is why it sits below the vibe
  records. This ratifies Design_Syntax ledger 18's order (spec/design doc →
  Tree-sitter grammar → C parser) — deliberately the reverse of execution
  order.
- **Implementation behavior is never evidence for a ruling** and never earns a
  documented exception (Design_Syntax ledger 18). The production C parser is
  implementation, not authority: a divergence between a doc and the
  implementation is an implementation bug to fix, unless a ruling says
  otherwise.
- **Escalation rule (USER, 2026-08-27): always ask the user** when a ruling is
  missing, when there is doubt or ambiguity, when documents conflict with each
  other, or when a document conflicts with the code. Never resolve such a
  conflict silently, and never invent a ruling to fill a gap.
- For CSS, apply [D10.1.10](Lambda_Formal_Design.md#d101-document-formats)
  first. It resolves the choice between an explicit CSS requirement,
  a verified Chromium behavior and an existing Lambda or Radiant design.
  Escalate only a question that the ruling leaves unresolved.

## 3. The formal specs (root ADRs)

The two formal specs are Lambda's root Architecture Decision Records.

**Structure.**

- **Ruling IDs** are section-path IDs: `S4.6.2` is the second ruling of §4.6 of
  the semantics spec; `D2.3.2` likewise in the design spec. The `S` and bare
  `D` series are reserved for these two documents.
- **Revision in place**: a revised ruling keeps its ID with a version suffix
  (`S4.6.2v2`), replacing its predecessor; superseded text is **not carried**
  in the spec (it lives in the vibe record).
- **Renumbering is exceptional**: it happens only in a whole-spec
  restructure, ships as a MAJOR version, resets the version suffixes,
  publishes its old-to-new map, and rewrites every citation in the same
  change. A migration script is a one-shot tool: it is not idempotent, so
  delete it after use. The design spec was renumbered once, at 61.0.0
  (2026-11-04).
  [`Lambda_Impl_Formal_Design_History.md`](../vibe/impl/Lambda_Impl_Formal_Design_History.md)
  §1 holds the map, and `python3 utils/formal_index.py --old <ID>` reads it.
  Text from an older branch or stash must have its citations updated from
  that map before it is merged.
- **Doc-level semver**: MAJOR — an existing ruling changed meaning, or added
  rulings break existing programs; MINOR — rulings added compatibly; PATCH —
  editorial.
- **Implementation marks**: a ruling marked `*` is not, or only partially,
  implemented; Appendix A carries the footnote. Unmarked rulings are believed
  implemented; any conformance gap is a bug, never a semantics change.
- **Appendices**: A — implementation footnotes (status + date + verification
  numbers + live residue + a pointer; **never** implementation war stories);
  B — open design issues (`SO#` / `DO#`; the question + a pointer, **never**
  the deliberation); C — the decision-record index mapping sections to vibe
  records.
- **Ruling index**: `doc/Lambda_Formal_Index.md` lists every ruling,
  invariant and open issue of both specs with the line where it starts. It is
  generated by `utils/formal_index.py` — never edited by hand: regenerate it
  with `make formal-index` in the same change as any spec edit (`make lint`
  fails while it is stale). `python3 utils/formal_index.py <ID>` prints one
  ruling or lists a section's rulings. Not normative: the specs win.

**Style: the distillation discipline.** The specs stay **brief** — rulings
plus compact one-line why-tags and aphorisms. What stays and what moves:

- **Stays**: the ruling; a compact consequence or principle that pins meaning
  (*"Reads ask a question; writes issue a command"*); a minimal example that
  fixes an edge; a link to the detailed vibe section when a ruling needs more
  background.
- **Moves to vibe**: deliberation history, rejected alternatives and why they
  lost, migration narratives, implementation anecdotes, comparative
  discussions of other languages beyond a citation.
- Before removing text from a spec, **verify the vibe record already carries
  the argument** — add it there first if not. Content is never lost, only
  relocated.
- **Principles over details** (USER, 2026-11-04). A ruling states a
  principle and a decision at a level that stays true while the
  implementation moves. Tuning values, internal names that can change,
  measurements, admission lists and per-version narratives go to the vibe
  record; implementation history goes to `vibe/impl/`. If a routine
  implementation change would force a spec edit, the spec is too detailed.
- **The design spec is written in ASD-STE100 Simplified Technical English**
  (USER, 2026-11-04): short sentences (about 20 words, never more than 25
  where avoidable), active voice, present tense, one statement per sentence,
  vertical lists for parallel items, `must`/`can`/`do not` for obligation and
  permission. Code names are technical names. Each ruling is
  `- **D#[*] — <principle as a sentence>.** <decision> [records]`.

**Citation (CLAUDE.md rule 17).** In chat and in every new or updated design
or implementation doc, cite the `S#`/`D#` ruling when one covers the point;
cite a vibe ledger ID only when none does (vibe IDs remain fine as secondary
anchors: "S7.7.2 [TE-18]"). **When a ruling changes, update BOTH sides** — the
formal spec (in-place `v2` revision + semver bump) and the relevant vibe
design doc. Never let the two diverge silently.

## 4. Working design docs (`vibe/`)

These are the secondary ADRs. They keep what the specs deliberately do not:
the history, the options and alternatives considered, the reasonings, the
detailed design and rulings, and the pitfalls/mistakes/errors made along the
way — a wrong turn recorded is a wrong turn not repeated.

- **Numbering**: each area has its own ledger series (`TE-#`, `K#`, `CW#`,
  `JA#`, `PTH#`, `FC#`, `PD#`, `REH-D#`, …), distinct from the specs' `S#`/`D#`.
  **Never mint a new ID series** for a new doc in an existing area — extend
  the area's series, using sub-numbering (`JR3.3`–`JR3.9` extending `JR3`) for
  follow-on rulings, with a forward pointer at the series home.
- **Style going forward**: design docs focus on capturing the **design and
  the reasonings**. Implementation details, where needed, are kept **briefly
  in an Appendix** — not interleaved with the design (older docs mixed them;
  do not imitate that).
- **Body states current rulings only**: superseded wording moves to a
  struck-through superseded-rulings appendix (the Design_Syntax "Appendix S"
  pattern), annotated with what replaced it — not deleted, not left inline.
- **Headers** carry: ratification status and date, the spec-linkage map
  (which sections became which `S#`/`D#`), and scope.
- Ratification flow: a design is argued in vibe → ratified into the formal
  spec with mapped IDs → the spec states the ruling briefly and the vibe doc
  keeps the argument.
- Caution: a few `vibe/` files are special artifacts, not working design docs
  (`vibe/Lambda_Semantics.md` holds the Redex model — never overwrite it with
  prose).

## 5. Implementation plans (`vibe/impl/`)

Full implementation plans, phase breakdowns, progress tracking, and
implementation status live here — including the implementation records of
issue fixes.

- Filename status suffixes are the convention: `Lambda_Impl_X (done).md` for
  completed plans, `... (retired).md` for retired/archived documents that keep
  their detail and evidence.
- An impl doc may freely carry code-level detail, measurements, and war
  stories — that is its job.

### 5.1 Working notes and task checkpoints

Substantial tasks that span milestones or sessions maintain one short,
current checkpoint so work can resume after interruption or context
compaction. Small, single-step changes do not need a checkpoint.

- **Location and discovery:** put a `Current checkpoint` section near the top
  of the task's existing `vibe/impl/Lambda_Impl_<Area>.md` plan. For a temporary
  investigation without a plan, use `temp/<task>/checkpoint.md`. When an
  investigation gains a plan, move the checkpoint into it. Keep one current
  checkpoint per task; avoid a shared project-wide status file.
- **Contents:** record the task's goal and scope; worktree, branch and last
  update date; settled decisions and constraints; remaining questions;
  implementation state; verification evidence; outstanding failures; and
  the concrete next action. Cite formal ruling IDs where applicable and
  distinguish agreed decisions from proposals awaiting an answer.
- **Size and history:** aim for 30–60 lines, updated in place. Keep detailed
  rationale and implementation history in the plan body, design records and
  Git history; link to logs and reports instead of copying their output.
- **Update timing:** refresh after a material decision or scope change, at
  milestone and verification boundaries, and before a handoff or planned
  interruption. Updating after every command is unnecessary.
- **Verification identity:** record the tested commit plus relevant
  uncommitted changes, executable/build configuration and execution backend
  where relevant, commands and results, and evidence paths. Identify skipped
  checks and known failures. If affected inputs change, mark earlier results
  as superseded rather than implying they qualify the current tree.
- **Resuming:** read the task's checkpoint, confirm the actual worktree,
  branch and working-tree changes, and reconcile any differences before
  continuing. Repeat checks when changed inputs or unresolved concerns
  justify them; resuming alone does not invalidate recorded evidence.
- **Completion and retention:** replace the active checkpoint with a compact
  completion record in the plan. Temporary notes may be removed once their
  useful findings and evidence references are preserved. Before deleting a
  worktree, preserve any checkpoint still needed for unfinished work and the
  evidence it references outside that worktree. Checkpoints are informative;
  formal rulings and the central issue ledger retain their existing roles.

`AGENTS.md` carries only the rule for finding and maintaining checkpoints,
with a link here; task state and the convention's detailed format live in
the locations above.

## 6. The issue ledger (`vibe/Lambda_Issue_Ledger.md`)

- **Lambda ownership.** Add Lambda core issues to this ledger, not to a new
  Lambda sibling ledger or an archive. Retired Lambda ledgers live in
  `vibe/impl/` with the `(retired)` suffix; their live residue is indexed here.
  `lambda-input` and Radiant are separate owners under D9.1.1v4 and D9.1.3v2.
  Their issue ledgers live beside Lambda's ledger in `vibe/`, within the
  Lambda checkout. Record new issues in the
  [Lib and Input Issue Ledger](../vibe/Lib_Input_Issue_Ledger.md) or the
  [Radiant Issue Ledger](../vibe/Radiant_Issue_Ledger.md), respectively.
  The older mixed Radiant
  ledger stays in `vibe/radiant/Radiant_Issue_Ledger.md`; it retains
  Lambda-owned, input-owned and resolved records, and historical claims still
  require review.
- **Verification discipline**: entries are periodically re-checked against a
  named commit and marked **OPEN** (reproduced, `file:line` anchors
  re-resolved), **PARTIAL** (residue stated), or **RESOLVED** (moved to the
  ledger's resolved appendix). Entries carry stable HTML anchors
  (`<a id="lr02-r9">`) so specs and design docs can deep-link.
- The actual fixing of an issue is recorded in `vibe/impl/*`; the ledger holds
  the issue, its status, and the pointer.

## 7. Developer guides (`doc/dev/`)

`doc/dev` holds the contributor guides (`Developer_Guide.md`, `Make_Guide.md`,
`C_Plus_Convention.md`, `Lambda_Lint_Rules.md`, …). It is not a design tier.
Detailed design lives in the vibe records (§4). The per-subsystem design sets
that used to live here were retired on 2026-11-06 (USER): they duplicated the
vibe records, and §9 treats a copy as a fork that will silently diverge. Do not
add a detailed-design document under `doc/dev`.

- **Informative, never authority.** When a `doc/dev` statement disagrees with
  a formal ruling or a vibe decision record, the `doc/dev` text is stale —
  escalate per §2 if in doubt.
- **Verified-against headers**: a guide that describes current behavior
  carries, directly under its title, the line
  `> **Last verified against tree:** YYYY-MM-DD`.
  Going stale is allowed, but visibly dated. Periodic re-sync sweeps update
  the content and bump the date; there is no per-change sync duty.
- **Cite `file:line` + exact symbol names**, never quoted code — line numbers
  drift; the symbol name is what the reader confirms against.
- **Issues go in the owning project's ledger, never in a document's own
  "known issues" section.** LambdaJS issues remain in
  `vibe/jube/JS_Issue_Ledger.md`; Input and Radiant issues go in their
  ledgers in `vibe/` (§6).

## 8. User-facing docs (`doc/*.md`)

The remaining `doc/` files are the formal user-facing documentation: the
language reference set (`Lambda_Reference.md`, `Lambda_Data.md`,
`Lambda_Type.md`, `Lambda_Expr_Stam.md`, `Lambda_Func.md`, …), tool guides
(`Lambda_CLI.md`, `Lambda_Validator.md`), and per-area support docs
(`Math_Support.md`, `HTML_CSS_SVG_Support.md`, …). The tutorial lives in
`doc/tutorial/`; besides the code-fence gate below, `make check-tutorial`
replays its commands and compares every output it shows. Images and other
assets live in `doc/img/`.

- They **describe the rulings**; on any doubt the formal specs win.
- **Every `lambda` code block must parse** against the current grammar. A
  syntax migration is not complete until the user-doc sweep is done — the S16
  migration left 60 of 172 blocks unparseable (tracked as O4), which is the
  failure mode this rule exists to prevent.
- Keep examples runnable and outputs current; prefer small examples that a
  regression test also covers.

### 8.1 Code-fence markers

`lambda` fences are a **test corpus, not decoration**: the doc-example gate
extracts every one and compiles it. The fence info string declares how the
block is meant to be checked. The first token stays `lambda`, so syntax
highlighting and GitHub rendering are unaffected — everything after it is a
space-separated directive.

| Fence | Contract |
|-------|----------|
| ````` ```lambda ````` | Runs as a Lambda script and compiles clean. **This is the default**: any unmarked block is held to it. |
| ````` ```lambda error=E211 ````` | Must **fail**, with exactly that diagnostic code. For blocks that illustrate an error. |
| ````` ```lambda expr ````` | The whole block is one **expression**; the gate compiles it as `(…)`. |
| ````` ```lambda type ````` | The whole block is one **type pattern**; the gate compiles it as `type x = …`. |
| ````` ```lambda no-run ````` | Cannot be checked standalone. Skipped by the gate. |

- **Opt-out, never opt-in.** An unmarked block must compile. A newly written
  block is therefore covered the moment it lands, which is the only
  arrangement under which rot stays visible; an opt-in marker would leave
  every unmarked block silently unchecked — the state §8 already forbids.
- **`error=` is a positive test, not a suppression.** The block asserts that
  the diagnostic is still produced *and* still carries that code, so a
  reworded or renumbered error surfaces here instead of rotting. Prefer it
  over `no-run` whenever the block is meant to fail.
- **Every marker compiles the block whole.** A marker says what the block
  *is*, never how much of it to check: the gate wraps the entire block once
  and compiles that. `expr` exists because some expressions are not legal at
  statement level — a bare `1 < 2` is rejected (*"comparison requires
  parentheses at statement level"*) but `(1 < 2)` compiles. `type` exists
  because a type pattern is not a statement — `fn (int) int` is rejected but
  `type x = fn (int) int` compiles.
- **`no-run` carries a reason.** Write it as a comment on the first line of
  the block (`// no-run: needs a companion module`). The legitimate cases are
  narrow — multi-file examples that show two files in one fence, and syntax
  catalogues that name modules which deliberately do not exist. A block that
  merely fails is rot, not a `no-run`.
- **Deliberate errors are marked, not left bare.** `add(5) // Error: missing
  required parameter` is a claim the gate can check; without `error=` it is
  indistinguishable from a broken example.

**Annotated tables.** Reference tables carry code too, and a table cell cannot
hold a fence — GFM cells take inline content only. A table opts in with an
HTML comment on the line above it, carrying the same info string a fence would:

    <!-- code-fence: lambda type -->
    | Form | Meaning |
    |------|---------|
    | `fn (int) int` | Takes int, returns int |

- The gate reads **each row, first column only**. A cell that is a single
  inline code span (`` `…` ``) is code, and is run under the annotated fence
  type; every other cell — prose, two spans, an empty cell — is skipped, so
  a table may mix checked and unchecked rows freely.
- **Escape `|` inside a cell as `\|`**, even within a code span; an
  unescaped pipe ends the cell. The gate unescapes it before compiling, so
  `` `int \| string` `` is checked as `int | string`.
- The comment is invisible in every renderer and leaves table syntax
  untouched. `code-fence:` prefixes it so the marker is greppable and cannot
  collide with an ordinary comment.
- **Comment and table both start at column 0.** An indented line is an
  indented *code block* in GFM, never a table — which is why the illustration
  above, indented, is inert rather than a live annotation on this page.

*Census 2026-08-30: 416 `lambda` blocks across `doc/`, 104 of which do not
compile. Only 28 are legitimately unrunnable — the rest are rot that no test
was watching, the same failure mode as O4.*

## 9. Cross-cutting rules

- **Agent instructions have one home, `AGENTS.md`**: `CLAUDE.md` only
  imports it (`@AGENTS.md`) and `.github/copilot-instructions.md` only points
  to it, so a documentation-convention change that touches agent instructions
  is made in `AGENTS.md` alone.
- **Dates are absolute** (2026-08-27), never relative ("last week").
- **Filenames**: `Lambda_Design_<Area>.md` for vibe design docs,
  `Lambda_Semantics_<Area>.md` for semantics records,
  `Lambda_Impl_<Area>.md` for impl plans; status suffixes per §5.
- **Links over restatement**: when one doc needs another's content, link to
  it (deep anchors where available) rather than copying — a copy is a fork
  that will silently diverge.
