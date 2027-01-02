# Lambda Formal Semantics — Specification

**Spec version:** 105.2.0 (2027-01-01)

**Status:** normative — the single source of truth for Lambda language semantics.
This document records what Lambda's semantics **is by decision**, not what any
build implements. Where any other document — including the `vibe/` design
records — or the implementation disagrees, this specification wins; the design
records govern the history and preserve the full deliberations.

**Ruling IDs.** Every ruling carries a section-path ID: `S4.6.2` is the second
ruling of §4.6. A revised ruling keeps its ID with a version suffix
(`S4.6.2v2`), replacing its predecessor in place; superseded text is not
carried. The spec itself uses semantic versioning: MAJOR — an existing ruling
changed meaning, **or** added rulings break existing programs; MINOR —
rulings added compatibly; PATCH — editorial.

**Implementation marks.** A ruling marked `*` is not, or only partially,
implemented; Appendix A carries the footnote. Unmarked rulings are believed
implemented; any conformance gap is a bug, never a semantics change.
Appendix B lists open design issues.

**Basis:** decision records C1–C17
([`Lambda_Semantics_Formal.md`](../vibe/Lambda_Semantics_Formal.md),
[`Lambda_Semantics_Formal2.md`](../vibe/Lambda_Semantics_Formal2.md));
int v5 ([`Lambda_Semantics_Int_Type.md`](../vibe/Lambda_Semantics_Int_Type.md));
the number model
([`Lambda_Semantics_Number_Model.md`](../vibe/Lambda_Semantics_Number_Model.md));
TE-1–TE-20
([`Lambda_Design_Type_Enforcement.md`](../vibe/Lambda_Design_Type_Enforcement.md));
TE-13.1–TE-13.3, TE-16.1–TE-16.4, TE-18.1–TE-18.2 ([`Lambda_Design_Type_Error_Handling.md`](../vibe/Lambda_Design_Type_Error_Handling.md));
ER-D1–D13 ([`Lambda_Design_Exec_Recovery.md`](../vibe/Lambda_Design_Exec_Recovery.md));
REH-D1–D14
([`Lambda_Design_Runtime_Error_Handling.md`](../vibe/Lambda_Design_Runtime_Error_Handling.md));
K11–K32 ([`Lambda_Design_Concurrency.md`](../vibe/Lambda_Design_Concurrency.md));
PD9–PD16 / FC1–FC11
([`Lambda_Design_Data_Processing.md`](../vibe/Lambda_Design_Data_Processing.md),
[`Lambda_Expr_For_Clauses.md`](../vibe/Lambda_Expr_For_Clauses.md));
RF1–RF6 ([`Lambda_Design_Sys_Func.md`](../vibe/Lambda_Design_Sys_Func.md));
R1–R5 and the effect doctrine
([`Lambda_Semantics_Features.md`](../vibe/Lambda_Semantics_Features.md));
C4/CW ([`Lambda_Design_Runtime_COW.md`](../vibe/Lambda_Design_Runtime_COW.md));
surface syntax
([`Lambda_Design_Syntax.md`](../vibe/Lambda_Design_Syntax.md));
OB1–OB22 ([`Lambda_Type_Object.md`](../vibe/Lambda_Type_Object.md)).
PTH1v2, PTH2v4, PTH3, PTH4v2, PTH5–PTH15, PTH13.1–PTH13.2, PTH16v3, PTH17–PTH20, PTH21v2,
PTH22–PTH27, PTH28v2, PTH29
([`Lambda_Type_Path.md`](../vibe/Lambda_Type_Path.md)).
Appendix C maps sections to records.

---

## S1 Core Principles

Every rule below is an instance of these axioms; new design questions are
answered from them first.

- **S1.1 — Emptiness is not nothingness.** An empty value is a value (`""` is a
  string; an empty box is a box). General absence is `null`. [C1, C2]
- **S1.2 — Values versus containers.** Scalars are identified by content alone;
  containers are *things* that hold content. [C2]
- **S1.3 — Exactness lives in the exact tier.** `integer` and `decimal`
  arithmetic is exact; parsed data always lands in an exact home (§S4.3).
  `int` is exact over its whole domain (§S4.1); `float` is the explicitly
  inexact type. [C3, C13, C16, v5]
- **S1.4v2* — Mutation is visible or it does not exist.** Container values
  copy observably; mutability belongs to bindings marked `var`. A local
  mutable root may belong to an `fn` or `pn` activation; `fn` may write only
  its own locals. Explicit inout parameters and the nested-`pn` capture
  permission are governed by S9.1.3v2–S9.1.4v2. Module-level mutable bindings
  remain forbidden (S9.1.7v2). [C4, RG14; Design_Procedural §4–§5]
- **S1.5 — Set-oriented: absence flows, failure is deliberate.** *Total reads,
  checked writes, deliberate failures.* Absence lets set processing continue;
  every error value is deliberate. [C5, C14]
- **S1.6 — Representation is invisible.** Boxing, COW sharing, unboxed arrays,
  JIT inference, decimal width, thread count: implementation strategies, never
  observable in results. Every violation is a bug by definition. [B7, C4, C8, K13]
- **S1.7 — One symbol, one concept.** Each operator spelling has one meaning
  everywhere; container operators mean one thing across the map/list duality,
  because an element is both. [C6, C5.3a]
- **S1.8 — Strings are never code.** Programs enter as source files or
  constructed AST values; no API accepts a runtime string for execution. [C9]
- **S1.9 — Equality is the root relation.** `==` is total (two designed poison
  carve-outs); the sort order totally refines it; hashing respects it; two
  numbers are equal iff they print the same. [C8, C11]
- **S1.10v2* — The effect doctrine.** *Color what changes the caller's contract;
  infer what doesn't; put must-respond channels in types.* `fn` declares purity.
  A procedure can bound its effects. A `function` call accounts for its own
  effects and its callback arguments (S12.1.4v7). Errors and resource ownership
  live in return types. May-suspend is inferred and invisible. [Features §3.6]

### The invariant ledger (SI)

Standing invariants distilled from the rulings — the checkable face of the
principles. Any observed violation is a bug, never a semantics change; the
representation-facing subset is verified by the differential and forced-GC
harnesses.

- **S1.11 — References, not authorities.** When a system function's semantics
  are otherwise under-determined, resolve them by consulting **ECMAScript
  first, Python second**. Both are references, not authorities: Lambda departs
  from either whenever a Lambda principle (S1.1–S1.10), an existing Lambda
  ruling, or internal consistency with a sibling operation says otherwise, and
  the departure is then recorded as a ruling rather than left implicit. A
  *hosted* language keeps its own specification — LambdaJS follows ECMAScript
  and the Python guest follows CPython regardless of what Lambda chose for the
  same-named Lambda builtin. Two orderings are settled by this: closing an
  under-determined edge case beats inventing one, and matching a sibling
  Lambda operation beats matching the reference. [S17]

- **SI1 — Boxing invisibility.** Representation choices — tagging, unboxed
  arrays, decimal width, lane selection — never affect results. [S1.6]
- **SI2 — COW unobservability.** Sharing until first mutation is
  undetectable; `let`-finality holds absolutely; reference identity is not
  observable — `===` compares node identity carried as data, never whether
  two bindings share storage (S5.1.4v2). [S9.1, S5.1.4v2]
- **SI3v2 — Inference evaluation-invariance** (the gradual guarantee,
  revised 2026-08-18). **A script with no type error evaluates identically
  regardless of inference**: erasing all inferred types and running boxed
  produces the same results. Inference IS statically observable — improved
  precision may turn a previously-compiling script into a static compile
  error, and Lambda rejects **straightaway** (no warn-first transition).
  The sanctioned observable change is exactly this: a script that carries
  a type error moves from "runtime soft error, possibly partial results"
  to "static error, no result" — a rejected script has no evaluation to
  preserve. Type-error strictness is a per-surface policy: **Lambda is
  strict by default** (static type errors reject) with an explicit
  per-invocation opt-out (`lambda --static-warning`) that reports the same
  findings as warnings and still runs the script; **LambdaJS is lenient**
  (static type findings are warnings only and the script still runs — a
  dynamic result containing errors is preferred over no result in
  browser-style use). In relaxed mode a diagnosed contract never drives
  representation: an unresolved or rejected annotation falls back to the
  inferred value type, so the binding never lies about its bits (SI14).
  [S11.4]
- **SI4 — Equality laws.** `==` is total (cross-family is `false`, never an
  error) and an equivalence modulo exactly two poison carve-outs (`nan`,
  `error`); numbers tie across all representations;
  `a == b ⟹ hash(a) == hash(b)`. [S5]
- **SI5 — Order refinement.** The total order totally refines `==` — equal
  values always tie; sort is stable; `desc` is exact reversal. [S6.2]
- **SI6 — Printer injectivity.** Distinct doubles print distinctly;
  print→parse round-trips exactly; two numbers are equal iff they print the
  same (modulo the nan carve-out). [S4.7, S4.8]
- **SI7 — Int totality.** `int` is closed and total under `+ - * div % neg
  abs`, bitwise, shifts, and `**`: the result is always an `int` — finite,
  saturated `±inf`, or `nan` — and integer math never returns `error()`.
  [S4.1, S4.5]
- **SI8 — Poison symmetry.** Every unbounded numeric domain is closed with
  its own poison; nans never equal anything, themselves included;
  same-signed infinities are one value across domains; poison is unequal,
  not untypeable — it classifies normally. [S4.2]
- **SI9v2 — Truthiness tag-decidability.** Truth classification is decidable
  from the type tag alone; the falsy set is exactly `{null, false, ""}`.
  Errors produce no Boolean answer and flow through logical evaluation. [S3]
- **SI10 — Literal strictness, data totality.** An unsuffixed int-form
  literal outside the band is a compile error; parsed data always lands in
  an exact home — parsers never reject numeric data and never silently
  place it in float. [S4.3]
- **SI11 — Total reads, checked writes.** Invalid member reads never raise —
  they yield `null`; slices clamp. The corresponding invalid member write
  always fails with a language error. [S7.1]
- **SI12 — The length law.** `len(x)` is exactly the number of iterations
  `for (i in x)` performs; `len` is shallow; for a sequence literal,
  `len([x₁, …, xₙ]) = Σ count(xᵢ or 1)`. [S8.3]
- **SI13 — No aliasing.** Values never alias; construction captures by
  value; cycles are unconstructible natively, so deep `==` terminates
  (depth-limited only against interop imports). [S9.1, S9.3, S5.1.3]
- **SI14v3 — A binding's static type is never a lie.** A readable binding's
  effective type covers its actual outcome. A deferred initializer or
  whole-variable reassignment check
  against declared `T` binds an admitted value or an error, so its effective
  type retains the error alternative (S7.7.2v2, S7.7.4v2); the annotation alone
  never proves that outcome error-free. Reassignment updates the effective facts;
  branch and loop joins retain every possible outcome until a valid proof
  excludes it. There is never a null-for-failure placeholder. Every error
  value is deliberate; discharge strips error
  constituents from its success type; no boundary silently substitutes
  `0`, `null`, or reinterpreted bits. (Fault *timing* is exempt from SI3v2.)
  [S7.4, S7.7, S11.4]
- **SI15 — Schedule invisibility.** `fn` results are identical under any
  schedule, thread count, or backend; builtin reductions are bit-identical
  by the pairwise spec; thread count is semantically unobservable.
  [S12.1, S13.4]

---

## S2 The Value Domain

### S2.1 Types

- **S2.1.1v4** Scalars: `null`, `bool`, `int`, `integer`, `i64`, `u64`,
  sized ints `i8 i16 i32 u8 u16 u32`, `f16 f32`, `float`/`f64`,
  `decimal`, `string`, `symbol` (with `path` as a special symbol), `binary`,
  `datetime` (with `date`/`time` sub-kinds; its textual notation follows a subset of ISO 8601); `string`, `symbol`, and
  `binary` are the text scalars, placed as one value and walked as sequences
  (S2.5.8). Containers: `array` (transparently unboxed numeric variants) with
  its two specialized kinds `range` and `list` — `list <: array`,
  `range <: array`, and `type()` names the specific kind (S2.5.1v2) —
  `map`, `element` (a list of children *and* a map of attributes). First-class: `function`, `type`,
  `error`. **`object` is a nominal container, not a container kind**: a map,
  array, or element whose type is nominal (S2.1.4). `A is object` asks whether
  A carries a nominal type and is orthogonal to the structural test, so a
  nominal map is both `map` and `object`. `object` remains a valid type and a
  valid order band (S6.2.1). This is deliberately **not** the OOP sense in
  which everything is an object: a structural value is not one. `entity` is
  not a type — the word is retired from the keyword table. [OB1, OB2, OB13]
- **S2.1.2** `number` is a declared union only; `type()` never returns it, an
  alias, or a storage-tier name. Aliases in, canon out. [NM §2.6]
- **S2.1.3v2*** An object type `type T { … }` declares a structure of exactly
  one structural kind — map, array, or element — plus methods and
  constraints, each optional; a content pattern is legal only when that kind
  admits content. Its literal is the element form `<T a: 1, "child">` under
  S16.9.3's two-regime commas, whatever the kind. A derived type
  (`type U : T`) has T's kind — **inheritance never changes the base kind** —
  merges attributes with its base, and its content pattern **replaces** the
  base's. When formatted to a markup format the type name is the tag. Input
  without a schema yields structural values only; input with a schema —
  `input(doc, schema: …)`, or a document that declares its own schema —
  yields the same maps and elements **stamped** with the declared nominal
  types. Structural elements never carry methods. [OB2, OB3, OB7–OB9, OB14,
  OB17]
- **S2.1.4*** **A nominal instance is sealed to its type and open in its
  fields.** Three parts. (1) The instance's binding to its nominal type is
  sealed: it changes only by instance type alteration (S2.1.5). (2) The
  nominal type itself is sealed during evaluation: it does not change while a
  program runs. (3) The instance's layout follows its type — declared fields
  at their declared positions — but the instance is **open by default** and
  may hold fields the type does not declare. Extending an instance with an
  extra field is an ordinary S9.1.6 member addition and a shape transition,
  and every shape so reached **shares the one nominal record**: the value
  remains an instance of its type, its methods still resolve, and the
  declared prefix keeps its layout. SO9's closed-shape opt-in remains the
  reserved route to a type that forbids extras. [OB15, OB16]
- **S2.1.5*** **Instance type alteration is reconstruction.** A future
  operation may give an existing instance a different nominal type; it builds
  the instance anew under the new type, and is the only way the S2.1.4(1)
  binding changes. It acts on one instance. Altering a **type** itself —
  which would touch every instance — is a separate matter, not ruled, and
  would relax S2.1.4(2). Neither exists today (SO42, SO43). [OB18]

### S2.2 Empty and solid values

- **S2.2.1** `""` is a genuine `string` with `len 0`. `"" == null` is false;
  `"" is string` is true. [C1]
- **S2.2.2v2** `symbol` and `binary` are **solid types**: every value has
  `len ≥ 1` — with one predefined exception, `symbol.empty`, the zero-length
  symbol that stands for the empty name (S8.2.2v3). The literals `''` and
  `b''` do not exist — writing them is a compile error, and `symbol.empty`
  prints by its name; runtime operations that would produce a zero-length
  symbol or binary still produce `null` (`symbol("")` is `null`). [C1, C1.6a,
  C1.6b]
- **S2.2.3** Element construction normalizes empty text: `<e "">` ≡ `<e>` — a
  tree-construction rule (the XDM position), independent of string equality;
  one case of the content model's S2.6.2. [C1]
- **S2.2.4** An empty file is a childless `<file>` element, not an empty
  binary: existence lives in the container, content in the value. [C2]

### S2.3 Ordered storage, unordered equality

- **S2.3.1v2** Maps store keys in source/insertion order while map **equality
  compares keys unordered** (§S5.4). In a map literal or element/object
  attribute list, repeated explicit names are a compile error (E242), including
  across spreads or computed entries; names use S8.2.2v6 identity. Computed
  entries and overlapping spreads are allowed, even when their keys are
  statically knowable: entries evaluate left to right, the last value wins,
  and the first insertion fixes the key's position. The constructed literal
  contains one field per key; reads, length, iteration, formatting and equality
  observe that same field set. A bracketed key is computed regardless of
  constant folding. *Catch written mistakes; permit generated overrides.*
  (Revised 2026-11-04, v2.) [C8.6-R, C8.6b]

### S2.4 Paths

- **S2.4.1v3*** **The path escape captures an address.** `\.file.users.peter.doc`
  is an absolute `path`. `\.a.b` is a relative `path`, resolved from the active
  base when dereferenced. An unquoted registered scheme at the head of the
  escaped chain selects its provider. A quoted or computed first key selects
  an ordinary relative entry, as in `\['file'].users`. Logical `/` selects the
  resolver's global root (S2.4.5v6). `~~` is
  the parent step, never a root: `\.~~.a` is parent-relative and `\.~~.~~.a`
  applies two parent steps. The retired `/a`, `..a`, bare-dot `.a.b`, and
  compound `_..` spellings do not exist. Quoted, wildcard, and dynamic steps
  retain their ordinary dotted/indexed forms. [PTH1v2, PTH2v4, PTH3, PTH4v2,
  PTH11, PTH17, S16.9.4]
- **S2.4.2v6*** Every hierarchical address is a typed root plus ordered
  operations. A bare `/` selects the logical root node and `\` captures the
  empty relative path. Ordinary keys are
  `NameKey` or non-negative `IntKey`, and an integer key may come first:
  `\.1` and `/.1` each start with `IntKey(1)`. A subscript on a path is the dotted step
  with a computed key and never forces the target: `p[k]` ≡ `p.k`, so
  `(/)[1]`, `/[1]` and `/.1` select the same rooted node. `\[1]` and `\.1` capture the same path. Inside
  a path literal every step is a key step: `\[1].name` is `\.1.name`, never
  a property read. A dot is always followed by a step, so `\.` alone and
  `.[` anywhere (`/.[1]`, `\.[1]`) are errors. A dynamic subscript is
  evaluated and normalized through S8.2.1v4 before lookup.
  A key-domain mismatch is an invalid member access: its read yields `null`
  under S7.1.1v3 and its write fails with a language error under
  S7.1.3v3/S7.4.1v2. It never implies container conversion. Root, parent, and
  wildcard navigation are operation kinds, so `a.1.b` and `a.'1'.b` remain
  distinct. Postfix root `./` discards descendant steps back to the logical or
  provider/authority anchor; unresolved relative root selection remains as
  `\./`. Parent steps apply left-to-right: they remove a preceding child,
  accumulate at the relative root, and clamp at an anchored root. Equality,
  hashing, printing, target resolution, and
  `base ++ relative_suffix` observe the same normalization. [S1.6, S8.2.1v4,
  PTH7–PTH9, PTH12–PTH14, PTH13.1–PTH13.2, PTH25, PTH28v2]
- **S2.4.3v4*** **An absolute access expression denotes its target node.**
  Both rooted and explicit provider chains use ordinary value access.
  If the target is a file,
  `file.users.peter.doc is file` holds. In a type slot `file` denotes `<file>`. When its document exposes a body
  element, `file.users.peter.doc.body is element` holds. Binding the file to
  `d` gives the same `d.body`. The path escape captures the typed steps as a
  first-class address. Postfix `#` dereferences it. Thus `\.file.users.peter.doc#`
  denotes the same file as the bare access, and `(\.file.users.peter.doc ++ \.body)#`
  denotes its body. A dereference ending at a file yields the file itself.
  Names read their statically selected bindings. Symbols denote name keys.
  Member and index expressions apply their steps to the evaluated base.
  Name-position parsing is maximal: once an element tag or attribute name has
  the namespace-qualified `ns.name` form, the complete dotted name is consumed
  before element content is considered, and whitespace does not terminate it.
  Thus `<svg.rect>` and `<svg .rect>` name the same qualified tag. A relative
  path child needs no boundary at all: S16.9.4 respells the relative path
  `\.a.b`, so `.rect` can no longer be a path and `<svg \.rect>` is
  unambiguously tag `svg` with a path child. It takes **no comma** — the
  S16.9.3 boundary comma is a biconditional and this element has no
  attributes; `<svg, \.rect>` is an error, and the former `<svg; .rect>`
  spelling is retired with the divider `;`.
  Static specialization and generic dynamic lookup must be semantically
  identical; the scheme introduces no mutable reference identity. [S1.6,
  S5.1.4v2, S8.2.2v3, S9.1.5v2, S16.9.3, S16.9.4, PTH13–PTH15, PTH16v3, PTH20]
- **S2.4.4v2*** Each evaluation's immutable resolver deterministically maps
  logical `/` prefixes, namespaces, and provider aliases to qualified roots.
  Resolution obeys lexical visibility, exports, sandboxing, and capabilities;
  it never uses mutable process-global bindings or existence/failure-based
  provider fallback. Capturing, qualifying and composing an address perform no target I/O.
  Bare access and dereference observe the same provider effect and error
  contract. Resolve only as far as the observation requires. A file-kind
  test may consult metadata and must leave payload bytes and parsing deferred.
  Access to a member of the document may demand its contents.
  [S1.10, PTH16v3, PTH17–PTH19]
- **S2.4.5v6*** **A file authority occupies the hostname position.**
  `file.hostname.a.b` denotes the node at `file://hostname/a/b`. On the
  default local mount, `/.a.b` denotes the local node at `/a/b`.
  `file.localhost.a.b` selects that machine's file provider explicitly,
  corresponding to `file://localhost/a/b`. `file./.a.b` is the alias for
  `file:///a/b` and selects the same local node as `file.localhost.a.b`.
  Their escaped forms compare equal and hash as the same local address.
  Source printing preserves the written `file./` or `file.localhost`
  authority spelling. `file.local.a` addresses host `local`.
  On Windows, a named authority other than `localhost` selects a UNC share,
  even when it names the current machine: `file.myhost.C.path` denotes
  `\\\\myhost\\C\\path`. `file.localhost.C.path` denotes the local
  `C:\\path` instead. A UNC reference written with server `localhost`
  captures the current machine's named authority.
  Logical `/` uses the evaluation's resolver. Explicit provider access
  bypasses its mounts. Escaped references retain their selected
  root for equality and composition. [PTH21–PTH28; RFC 8089 §2]

- **S2.4.6v2*** **A wildcard enumerates the hierarchy it reaches.** A wildcard
  in a captured path records a step. On access or dereference, `*` enumerates
  one level and `**` includes its base and all descendants (S8.2.5). Over a
  directory the results are concrete entries. Recursive enumeration can
  list files without reading their payloads. A further step that selects
  document content enters each selected file on demand. Thus `\.src.**#`
  needs only directory entries and `\.src.**.**#` also walks file contents.
  Apply subsequent steps per match (S8.2.6). Directory traversal deduplicates
  by normalized address in first-appearance order. Inside a document preserve
  the result run, including repeats (S8.2.4v3). [PTH81–PTH84]
- **S2.4.7v2*** **A query over directory entries tests their node kinds.**
  A captured `?T` or `.?T` step includes its type operand in path identity.
  On access or dereference, the query walks the proper or inclusive closure
  respectively (S8.2.4v3, S8.2.5). For a directory, `\.src?file#` selects
  files beneath it using metadata. A single directory query never searches
  the contents of those files. A query applied to a file's contents uses
  ordinary document query semantics. [PTH85]

- **S2.4.8*** **A named context root selects a value in the evaluation.**
  The fused words below can head an access expression wherever that expression
  occurs. A following member or subscript applies to the selected value.

  | Root | Value |
  |---|---|
  | `~cwd` | The evaluation's working-directory node. The CLI uses its working directory at invocation. |
  | `~user` | A virtual object for the user running the evaluation. Its `.name` is the account name as a string and its `.home` is the home-directory node. |
  | `~home` | The same directory node as `~user.home`. |
  | `~doc` | The document root supplied to the evaluation, or `null` when none was supplied. Reading another input or calling an imported function preserves that selection. |
  | `~script` | The source file containing this expression, or `null` for an expression without a source file. A function defined in an imported module sees that module's file. |
  | `~temp` | The evaluation's temporary-directory node. |
  | `~proc` | The value of `sys.proc.self`, with the same member values, types and access rules (S17.3.1v2). |

  The escape captures an absolute reference with the context of its occurrence.
  For example, `\.~script` in an imported function still addresses its defining
  file when the caller dereferences it. Capture and composition perform no
  target I/O. `(\.~home ++ \.config)#`, `~home.config` and `~home[\.config]`
  select the same entry under the resolver's ordinary access rules
  (S2.4.2v6–S2.4.4v2, S8.2.1v5). A context word is independent of the current
  item. `~.home` reads its member and `~key` reads its key or index.
  An unknown fused `~word` is a compile error. [Lambda_Expr_Path §Named context roots]

### S2.5 Lists and blocks

- **S2.5.1v2** **A list spreads; an array does not.** A list is a
  specialized array, as a range is: `list <: array`, `type((1, 2))` is
  `list`, `(1, 2) is int[]` holds, and the three are one sequence family
  (S5.3.1) that differs in one bit. A list auto-spreads: wherever it sits as
  an item — in a list, an array literal, or content (S2.6.3) — its items are
  spliced in place, recursively, so `[(1, 2), 3]` has three items and
  `((1, 2), (3, 4))` is `(1, 2, 3, 4)`: **a list never nests**. An array or a
  range is always one item, whatever it holds. A list does **not** normalize
  its items: `(1, null, 2)` keeps three and `("a", "b")` two; normalization
  happens only where a list lands in content (S2.6).
- **S2.5.2v2** **A for-expression produces a list, whatever its clauses**
  — `where`, `order by`, `limit`/`offset`, `group by` included — so its
  results spread where it lands: `[for (i in 1 to 2) (i, i)]` has four items.
- **S2.5.3v3*** **A functional block `{…}` produces a list** of its
  statements' results, in order: `{ 1; 2 }` is the list `(1, 2)`.
  Local imperative statements in an `fn` do not switch its fallthrough to
  procedural replacement: declarations, assignments and statement `while`
  loops contribute no result; `return e` completes the callable with `e`
  instead of the accumulated results (S12.1.2v3, S2.5.7v4).
  A procedural block follows S12.1.2v3 instead: each normal result replaces
  the preceding result, including `null`; a statement producing no result
  leaves it unchanged. On normal completion the block yields its most recent
  result, or `null` if none was produced. [Design_Procedural §2.4]
- **S2.5.4v3** **Declarations produce no result, not a `null` result.** `let`/`var` bindings and
  `type` and function (`fn`/`pn`) declarations bind names and contribute
  nothing to the enclosing block, list, or content — as `let` does in a
  list: `(let x = 5, x + 1)` has the single item `x + 1`, and
  `{ let y = 1; y + 1 }` the single item `y + 1`. In a procedural block a
  declaration leaves the preceding result unchanged. **No result is absence
  of a contribution, not a Lambda value or type**; `null` is a value and
  does contribute. A `let` is an expression
  **only** as an item of such a parenthesized list, anywhere among its
  items; elsewhere it is a statement, so `[let x = 1, x]` and
  `f(let x = 1)` are syntax errors. [USER 2026-09-24, Design_Syntax §7.18]
- **S2.5.5v2** **A list has at least two items.** A one-item list *is* its
  item and the empty list *is* `null`: `(x)` ≡ `x` and `()` ≡ `null`, so
  `(((e)))` is always `e`; blocks collapse alike (`{ let y = 1; y + 1 }` is
  `2`, a block of declarations only is `null`). Collapse counts items after
  spreading and never drops one: `(1, null)` stays two items. **Void versus
  null**: a list *expression* sitting in an item position splices whatever it
  has, including nothing, while a list *value* — bound, passed, returned,
  stored, compared — has collapsed, and a collapsed empty list is the `null`
  value, placed as an item like any other: `[for (x in []) x, 1]` is `[1]`,
  but `let e = for (x in []) x; [e, 1]` is `[null, 1]` and `push(a, e)`
  pushes `null`. A non-text scalar has no content (S8.3.1v3), so a computed
  one-item list is invisible to `for`, `len`, and indexing —
  `len(for (x in [10]) x)` is `len(10)` = 0. Wrap when a stable collection is
  wanted: `[for …]` always yields `[]` when empty; a function result is
  already an array and never collapses (S2.5.7v4).
- **S2.5.6** **A list is transient; where it lands decides.** The
  persistent data model — maps, elements, objects, arrays, scalars: whatever
  can be serialized — holds no lists. A list in a *sequence-item position* (a
  list or array literal, content, an insertion by `push`/`splice`/`a[i] = v`)
  splices (S2.5.1v2); a list in a *single-value slot of a persistent
  container* (a map field, an attribute, an object field) is stored as the
  array it is — `{f: (1, 2)}.f` is `[1, 2]`; everywhere else — binding,
  argument, return, operand, subscript — it passes through unchanged, and an
  annotation checks it without changing its kind (S11.1.6v2). A list prints and
  formats as its array; the spread bit is never serialized; a top-level list
  is content (S2.6.1).
- **S2.5.7v4** **A list is built, never computed: functions and pipes return
  an array for any sequence input; operators keep the operand kind.** The
  list kind (S2.5.1v2) belongs to construction — a list literal, a `for`
  expression (S2.5.2v2), a block (S2.5.3), content (S2.6), a query (S8.2.4v3) —
  because those compose values and content and must splice where they land.
  Everything that *processes* a sequence returns an array: the mapping pipe
  and `|:` (S10.1.2v7, S10.1.6v3), `sort`, `reverse`, `unique`, `take`, `drop`,
  `slice`, the positional selections `[i to j]`, `[mask]` and `[[i, j]]`
  (S8.2.4v3), `zip`, `fill`, `split`, `find`, `varg()`, rest
  parameters, `content(e)`, `keys`/`values`/`names` (S8.4.1v2), and the
  vectorized sys funcs (S7.10.5v3): `(1, 2, 3) |> ~ * 2` is `[2, 4, 6]`,
  `take((1, 2, 3), 1)` is `[1]`, `zip(list, list)` is an array of pairs,
  `fill(2, (1, 2))` is `[1, 2, 1, 2]`. A function result is therefore `T[]`:
  it never collapses (S2.5.5v2 collapses built lists only), it is sound under
  a `T[]` contract, and it chains through a multi-step pipe; a splice into
  content is written `*(…)` or as a `for`. **Operators are broadcast
  notation, not processing, and keep the operand kind**: a scalar operand
  leaves the kind alone, list `⊕` list is a list, and any array or range
  operand gives an array — `(1, 2, 3) + 1` is `(2, 3, 4)`, `[1, 2, 3] + 1` is
  `[2, 3, 4]`, `(1, 2, 3) + [1, 2, 3]` is `[2, 4, 6]` (the list is demoted),
  `(1, 2) ++ 3` is `(1, 2, 3)`, `(1, 2) ++ [3]` is `[1, 2, 3]`. This is sound
  because no operator shrinks: `+ - * /` (S10.2.1), the mask comparisons
  (S10.2.2), and `++` (S10.6.1) return at least as many items as a list
  operand had, so an operator result is never a collapsing one-item list.
  Text follows S2.5.8 (a text kind is a type, not a bit). [Expr_Pipe §F.6]
- **S2.5.8** **Text is placed as one value and walked as a sequence** —
  exactly like an array. Iteration, `len`, indexing, `in`, the pipe, `|:`,
  and every sequence operation see a string or symbol as its code points and
  a binary as its bytes (S8.3.1v3, S8.1.1): `"a" in "cat"` is character
  membership (substring search is `contains`), `reverse("abc")` is `"cba"`,
  `"abc" |: ~ != "b"` is `"ac"`. A sequence operation over a text value
  yields that text kind when every result item is of that kind — concatenated:
  `"abc" |> upper(~)` is `"ABC"`, `"abc" |> ~ ++ "-"` is `"a-b-c-"` — and an
  array otherwise: `"abc" |> ord(~)` is `[97, 98, 99]`; an empty result is
  `""`. For `++` and for placement a text value is one item (S10.6.1).
- **S2.5.9v2** **NUL is a string code point.** A string can contain U+0000 at
  any position. In a double-quoted string literal, `\u0000` denotes U+0000.
  `"a\u0000b"` has length 3, with `"\u0000"` at index 1 and `"b"` at
  index 2. String operations treat U+0000 as an ordinary code point.
  XML output returns a format error when the text to be serialized contains
  U+0000. [Lambda_Type_String §1.5, Input_XML §XML Formatter, user 2026-11-24]

### S2.6 Content

- **S2.6.1v2** **Element content and script top level share one content
  model.** Content is an ordered sequence of items — in general an array of
  any values — that *normalizes* as it is built (S2.6.2–S2.6.4) and stays
  normalized (S2.6.5); a script body is the content of a virtual
  `<file>`/`<script>` element (S16.7.1). Parsed documents are content too:
  an input parser yields normalized content, and strings that must stay
  apart are carried inside a non-merging item — e.g. an array,
  `<cmd ["a", "b"]>` — never as adjacent content strings. LaTeX commands
  with consecutive string arguments use that array-child representation;
  parsers have no exception to string merging. Normalization
  belongs to content alone: collections never normalize, lists included
  (S2.5.1v2), so `[1, null, "", 2]` keeps all four items. [C1; Design_Syntax §7.23, §7.27]
- **S2.6.2** **Absent and empty items are dropped.** A `null` contributes
  nothing, however it arose — written literally, read from a missing key
  (S7.1.1v3), or produced by an `else`-less `if` (S16.6.3) — and neither does
  an empty string `""` (S2.2.3). An empty binary cannot arise (S2.2.2).
- **S2.6.3** **Lists spread into content; arrays do not (S2.5.1v2).** A list
  item — a for-expression's or a block's result among them (S2.5.2v2, S2.5.3) —
  splices its items inline, recursively, each spliced item normalized as if
  written in place; an array or a range stays one item. So
  `<e for (i in 1 to 2) (i, i)>` has four items, while `<e [1, null]>` and
  `<e 1 to 3>` have one each.
- **S2.6.4** **Adjacent strings merge, adjacent binaries merge, nothing else
  does.** After S2.6.2 and S2.6.3, each run of consecutive `string` items
  becomes one string and each run of consecutive `binary` items one binary —
  the two array-like scalars. A string never merges with a binary. Every
  other item is kept as it is: symbols, numbers, and all other values never
  merge, and a non-merging item keeps its neighbours apart (`"a" 'x' "b"` is
  three items; so is `"a" b'\x01' "b"`). Dropping precedes merging, so
  `"a" null "b"` is `"ab"`.
- **S2.6.5** **Content stays normalized under mutation.** Every content
  write — child assignment `e[i] = v` (S12.2.2), insertion, removal — leaves
  content satisfying S2.6.2–S2.6.4, exactly as if the result had been built
  afresh: writing `null` or `""` removes the child, a written list spreads in
  place, a string or binary written beside one of its kind merges with it,
  and removing an item that kept two strings apart merges them. Positions
  after the write may therefore shift.
- **S2.6.6v3*** **An explicitly PDF-formatted file selects a byte-output
  destination.** In an evaluated `<file format:'pdf', …>` (also accepting
  string `"pdf"`), strings contribute UTF-8 bytes and binaries contribute
  their exact bytes, in evaluation order; null and empty text contribute
  nothing, and lists spread. Selection follows evaluated attributes and
  leaves ordinary files and script top level unchanged. Construction builds
  an in-memory value; `output(file, path)` writes its payload under S12.1.1v3.
  PDF generation, source snapshot/layout, callbacks and resource preparation
  are functional; only saving the completed file is procedural. Source loading
  uses a private read-only document snapshot with scripts disabled. This does
  not reclassify general `input`/`fetch` (S7.4.5).
  A completed PDF file contributes its immutable bytes to another PDF file;
  `binary(file)` copies those bytes into an owned binary. This grants no
  retained-child indexing or mutation contract. Pure result producers may
  receive an explicit output destination through their sequence/control-flow
  paths. Bound values and explicit arrays keep their ordinary meaning.
  Appends check errors immediately. A destination-aware error handler rewinds
  its operand's partial bytes before emitting the selected replacement.
  Map contributions encode as PDF dictionaries with surrounding ASCII spaces;
  nested maps/arrays preserve object slots, including null and empty text.
  Dictionary entry order follows S2.3.1.
  Text keys and symbols encode as case-preserving PDF names (`#XX` escapes,
  no NUL); strings encode as escaped ASCII literals or UTF-16BE hex strings
  with a BOM, and binaries as hex strings. Booleans and integers retain their
  values; finite floats use shortest round-trip digits expanded without an
  exponent. Decimal encoding, remaining object kinds, and retained-content
  observation/update contracts remain open (SO48). Unsupported object values
  reject construction instead of publishing partial bytes.
  [PDF_Output §2, §5]

---

## S3 Truthiness

- **S3.1v2** The falsy set is exactly **`null` · `false` · `""`**.
  **Errors are neither truthy nor falsy: they produce no Boolean answer.**
  Every other value is truthy — all numbers (`0`, `-0.0`, `nan`), all
  containers (empty or not), datetimes, symbols, binaries, functions, types.
  [C2.4, TE-22]
- **S3.2v2** **Truth classification is decidable from the type tag alone**
  — a design invariant, not an accident. The outcomes are truthy, falsy, or
  an error to preserve, never a Boolean coercion of that error. Any proposal
  to make a *value* of a truthy type falsy must clear this bar; `nan` stays
  truthy because poison carries no falsy tag. [C17, C2.4]
- **S3.3v3** Consequences to teach: truthy-0 keeps `or` a safe coalescing
  operator (no `??` needed); `if (results)` does not mean "any results" for
  an array — write `len(results) > 0`; for a list result the empty case is
  `null`, so `results or default` works, but a one-item list is its item and
  the item's own truthiness applies — a single `false`, `""`, or `null`
  selects the default, while an error remains an error (S2.5.5v2);
  `a div b or 0` does not rescue a zero divisor (poison is truthy) — guard
  the divisor or test `is nan`.
  [C2.4, C17]
- **S3.4** **Logical evaluation preserves an encountered error.** `not e`
  returns `e` unchanged when it is an error. `a and b` and `a or b`
  evaluate `a` once; an error returns unchanged without evaluating `b`.
  Otherwise ordinary scalar short-circuit selection applies, and a selected
  `b` is evaluated once and returned unchanged, including an error. Thus
  `false and error("unused")` is false and `true or error("unused")` is
  true: an unevaluated operand contributes no error. [C2.4, TE-22]
- **S3.5** **An `if` expression evaluates its condition once.** An error
  condition is the result of the whole expression; neither branch runs.
  Otherwise truthiness selects exactly one branch. The result type includes
  possible condition errors as well as selected-arm results. This is
  expression-value flow, not implicit postfix-`^` propagation from the
  enclosing function (S7.7.1, S7.6.3v2). [C2.4, TE-22]

---

## S4 Numerics

**The poison symmetry.** *Every unbounded numeric domain is closed and total
with its own poison; classification flows up, checks only guard the way down.*
Only the sized machine ints stand outside it: bounded, wrapping, poison-free.
[C16, Int_Type §2.1]

**Interior versus ingress.** Poison arises only *inside* number math (computed
zero divisors, saturation); failure at the numeric world's boundaries —
parsing, casting, narrowing admission, validation — reports `error()`. So
`1 div 0` is `inf` while `int("abc")` is an `error`; `int(s) ^ { 0 }`
handles a conversion error, while `a div b or 0` does not rescue numeric
poison. Explicit `int()` conversion saturates under S4.1.6; narrowing
contract admission still rejects an out-of-band value. [C14c, C17, S7.5.3v2]

### S4.1 The `int` type (v5: int53, total)

*"int is an i64 that borrows IEEE's edge semantics."* Authority:
[`Lambda_Semantics_Int_Type.md`](../vibe/Lambda_Semantics_Int_Type.md) §3/§5.

- **S4.1.1** The `int` domain is **{n ∈ ℤ : |n| ≤ 2⁵³−1} plus the three
  closure points `inf`/`-inf`/`nan`**, carried natively in i64. The int53 band
  is simultaneously the domain, the carrier capacity, the saturation point,
  and the `int ⊑ float` subtyping edge — *the band is the subtyping edge*.
  (Supersedes the v4/C16 float64-representable domain — argument in
  [Int_Type §3](../vibe/Lambda_Semantics_Int_Type.md).)
- **S4.1.2** `int` arithmetic is **closed and total**: `+ - * div % neg abs`,
  bitwise `& | ^`, shifts, and `**` never change type. An out-of-band finite
  result **saturates to sign-preserving `±inf`**; `nan` is reserved for
  indeterminate forms (`0 * inf`, `inf - inf`). Overflow has a definite sign
  and direction; wrapping bit-mixing belongs in `i32`/`i64`. [C16, v5]
- **S4.1.3** Aggregates use **mathematical-value semantics**: the result is the
  true sum if in band, `±inf` by the true sum's sign otherwise, `nan` if any
  element is nan. Intermediate excursions do not saturate (reassociation must
  not change the answer). Arithmetic sys funcs returning int stay total
  (`sum` overflow → `inf`, never an error). [v5 §5.2]
- **S4.1.4** `int ∥ i64`: poison has no `i64` home; every finite int is an
  `i64` value. Narrowing into `int` is band-membership — former sparse
  representables (`2⁵⁴`) are admission errors, *loud where v4 was quietly
  non-contiguous*. [v5 §5.5]
- **S4.1.5** Machine ints are Go-aligned: runtime overflow wraps
  two's-complement; literal/constant overflow is a compile error;
  poison-free. [C3]
- **S4.1.6** **A successful `int(x)` result is always an `int`.** Numeric
  fractions truncate toward zero; finite results outside ±(2⁵³−1) saturate
  to sign-preserving `±inf`. Numeric infinities and NaNs convert to the
  corresponding `int` closure points. A string or symbol accepts only an
  optional sign and one or more ASCII decimal digits, with optional
  surrounding ASCII whitespace; arbitrarily large valid integers saturate.
  Fractional/exponent text, malformed text and unsupported values yield an
  ordinary error; error operands propagate unchanged (S7.9.3). Explicit
  conversion is distinct from narrowing admission (S4.1.4).
  [Int_Type §5.9; USER, 2026-11-03]

### S4.2 Poison

- **S4.2.1** `int` and `float` share **one poison identity**, spelled bare
  `inf` / `-inf` / `nan` — ordinary IEEE values. `integer` and `decimal` keep
  their prefixed spellings (`integer.inf`, `decimal.nan`, …). There is no
  `int.`-prefixed spelling. [v5 §5.1, C16]
- **S4.2.2** A value shared across domains **types as its narrowest**:
  `type(nan)` → `int`; `nan is int` and `nan is float` are both true. The
  classification seam lives at `type()`/`is` only. [Int_Type §2.1]
- **S4.2.3** Same-signed infinities are **one value** across all
  poison-bearing domains (`inf == decimal.inf`); **nans are never shared** and
  never equal anything, themselves included. *Poison is unequal, not
  untypeable* — `is`, `match`, and the total order classify it normally. [C16]
- **S4.2.4** Classification flows up: widening admits poison with no check
  (`nan` flows into a `float` or `integer` position and stays `nan`); at
  *narrowing* boundaries a foreign nan is rejected exactly like `3.5`;
  sized-int boundaries admit no poison at all. [C16 f14]
- **S4.2.5*** **Numerical domain outcomes stay numerical.** Numerical
  operators and system functions use their result domain's `nan` or signed
  infinity for undefined results, singular scalar limits, and overflow, where
  that domain admits them. Numeric NaN and infinity are not invalid input
  types. Incompatible types or shapes, and failed structured computations
  such as singular linear solves, remain ordinary errors. Array operations
  retain their shape and place numerical domain outcomes in the affected
  lanes (S7.10.5v3). Null absence, explicit conversions, checked admission,
  and sized-integer wrapping keep their separate contracts. NumPy's
  [numerical handling](https://numpy.org/doc/stable/reference/routines.err.html)
  and [linear solves](https://numpy.org/doc/stable/reference/generated/numpy.linalg.solve.html)
  are informative references; Lambda's own fault and numeric-domain contracts
  govern. [Number_Model §1.1; USER, 2026-11-17]

### S4.3 Literals and ingestion

- **S4.3.1** Literal type is **lexical, never value-selected**: a numeric
  literal is `int` iff it has no decimal point and no negative exponent
  (`10e1` is int 100; `10.0`, `10e-1` are float). [C16 f9]
- **S4.3.2** An unsuffixed int-form literal outside ±(2⁵³−1) is a **compile
  error** — under v5 the literal band *is* the domain band. [C16, v5]
- **S4.3.3** The suffix names the type: `n` = `integer` always; `m` = `decimal`
  always (including integer-valued `100m`); fractional `n` is a compile error
  pointing at `m`. The retired uppercase `N` suffix is not in the grammar. [C13]
- **S4.3.4** **Data cannot be rejected**: input parsers place integer tokens in
  the smallest exact home — `int` if in band, else `i64`, else `decimal` —
  never silently in float. *Literals are strict; data always fits.* [C3, C16]

### S4.4 Promotion lattice

- **S4.4.1** One subsumption principle: `T1 ⊑ T2` iff every T1 value embeds
  **exactly** into T2. Chains: `i8 ⊑ i16 ⊑ i32 ⊑ int ⊑ i64 ⊑ integer ⊑
  decimal` (with `int ∥ i64` per S4.1.4 — finite ints embed, poison does
  not); `u8 ⊑ u16 ⊑ u32 ⊑ int`; `f16 ⊑ f32 ⊑ float ⊑ decimal`;
  `int ⊑ float`. Never `i* ⊑ u*`; same width never fits its float. [NM §3.4]
- **S4.4.2** Meets are **type-directed, never magnitude-directed**:
  int×int→int; int×integer→integer; int×float→float; ×decimal→decimal;
  integer×float→**decimal**.
- **S4.4.3** Every **bounded** integer type (`i8`…`u32`, `int`, `i64`, `u64`)
  meets `float` in **`float`**; only the unbounded `integer` meets `float` in
  `decimal`. *Exactness is already gone* once a binary float is an operand.
  [NM 2026-07-29]
- **S4.4.4** Sized×sized selects the smallest containing machine lane and
  stays there for `+ - *`, bitwise, shifts (`i8 + u8 → i16`,
  `i64 + u64 → u64`); sized×non-sized leaves the machine domain first
  (`i8`…`u32` → `int`; `i64`/`u64` → `integer`). [NM §3.3]

### S4.5 Division and modulo

- **S4.5.1** A **literal** zero divisor (`x div 0`, `x % 0`) is a compile
  error; the rules below govern computed zeros. Division by zero never
  raises, at any width or tier. [C14b]
- **S4.5.2** `/` is true division, domain-selected: `int / int → float`;
  float-involved → `float` (IEEE: `1/0 → inf`, `0.0/0.0 → nan`);
  `integer / integer → decimal`; any decimal participation → decimal.
- **S4.5.3** `div` and `%` **stay in their operand domain**: `int div int →
  int`; a computed zero divisor yields the domain's poison (`7 div 0 → inf`,
  `0 div 0 → nan`, `x % 0 → nan`; `integer div 0 → integer.inf`). Integer
  math stays in number and never returns `error()`. Sized operands enter the
  non-sized domains first (`i8 div 0 → inf`; `i64 div u64 → integer`). [C16, C14c]
- **S4.5.4** `div` truncates toward zero; `%` takes the dividend's sign (C
  convention, not Python flooring). IEEE closure rows apply: `inf - inf =
  nan`, `inf * 0 = nan`, `x % ±inf = x`, `0 ** 0 = 1`. [A2, v5 §5.2]
- **S4.5.5** Vectorized integer division is per-lane: the result stays an
  int-family array with `inf`/`nan` at offending lanes — representable and
  type-stable. [C16]

### S4.6 Decimal

- **S4.6.1** `decimal` is one source-level type with invisible storage tiers
  (decimal128 when it fits, unbounded above); `type()` reports `decimal` at
  every tier; literal digits are preserved exactly. [C13]
- **S4.6.2** `+ - *` are exact and may grow storage; division and other
  inexact operations round at the documented decimal context — per-operation
  or per-value, **never a mutable global**. A rational (`p/q`) type is
  rejected: no data format round-trips rationals. [C13]

### S4.7 Float ↔ decimal

- **S4.7.1** **A float denotes its shortest round-trip decimal** — the fewest
  digits that parse back to the same double. This one injective conversion
  governs every mixed float↔decimal operation: `==`, ordering, arithmetic,
  hashing. `0.1m == 0.1` → true; `0.1 + 0.2 == 0.3m` → false (the float sum
  *is* a different number); **decimal contagion is the escape**:
  `0.1m + 0.2 == 0.3m` → true. [C8.5a]

### S4.8 Printing

- **S4.8.1** Floats print as their shortest round-trip decimal; the printer is
  **injective** — distinct doubles print distinctly, print→parse is exact.
  With S4.7.1, WYSIWYG equality holds: two numbers are equal iff they print
  the same (modulo the nan carve-out).* [C8.5a]
- **S4.8.2** Finite `int` values print as integers at every magnitude — no
  decimal point, no exponent — keeping int and float output visibly distinct.
  Merged poison prints bare `inf`/`-inf`/`nan`; `integer`/`decimal` poison
  prints prefixed, and all poison spellings round-trip through the grammar. [C16, v5]

### S4.9 Guest boundary

- **S4.9.1** Numeric FFI is **type-directed, never value-directed** — one rule
  per type, per direction; no rule consults magnitude. Lambda `int` → JS
  `number` (exact always: int53 ⊂ exact doubles); JS number → Lambda `float`,
  always; BigInt ⇄ `integer` losslessly; `i64`/`u64` → BigInt; a guest
  whose numeric type is IEEE double maps to `float`, never `int`. Poison
  crosses as itself. [NM §5, v5 §5.6]

---

## S5 Equality

### S5.1 Error-preserving deep value equality

- **S5.1.1v2** `==` is deep, structural, value-based equality. **An error
  operand is an error result, never a Boolean answer.** Non-error
  cross-family operands compare false; within-family comparisons recurse
  under S5.1.5. `!=` negates a successful Boolean result and preserves a
  comparison error unchanged. Types must retain the possibility of an error
  from either operand or a visited nested comparison. [C8.8]
- **S5.1.2v2** **NaN is unequal; errors propagate.** If neither operand is
  an error, a `nan` (the whole family) equals nothing, itself included.
  An error operand instead propagates even against `null` or `nan`; an
  error is not a non-reflexive successful value. Detection remains
  `is error` / `is nan`, never `==`. [C8.5, C8.8]
- **S5.1.3** Structural recursion is depth-limited; exceeding the limit
  **raises** a system fault (a wrong `false` would be silent; a hang worse).
  Cycles are unconstructible natively (§S9) but importable via interop. [C8.5-8]
- **S5.1.4v3*** `==` is the only **value** equality and compares content
  alone. **Identity is data, not a reference**: a container loaded from or
  created within an addressable document may carry a universal node
  identity — conceptually the document path plus the node's id within it,
  one scheme across local and online documents. `===` compares that identity
  and never content; a direct error operand propagates, while a non-error
  operand without identity compares `===`-false, never equal to anything.
  `==`, hashing, and the total order ignore
  identity. No `ref_eq` or address comparison exists — reference identity
  (sharing versus copying) remains unobservable (S1.6, S9.1.2). Which
  operations preserve an identity and how it is carried are open (SO39).
  [C4, C8.8, OB10]
- **S5.1.5*** **Container equality recursively compares content and
  short-circuits.** A visited child comparison that yields an error is the
  whole comparison's error: `[e] == [e]` and `{a:e} == {a:e}` yield `e`.
  A decisive mismatch ends comparison without inspecting remaining content;
  sequences compare corresponding items in increasing index order, so
  `[1,e] == [2,e]` is false and `[e,1] == [e,2]` is `e`. Length or shape
  mismatches can decide inequality without a content walk. There is no deep
  error pre-scan, and shared storage must not bypass required content
  comparisons. This recurses through S5.3–S5.5; map traversal and competing
  error selection are SO50. [C8.8]

### S5.2 Numbers

- **S5.2.1v2** Numeric equality is exact mathematical-value equality across
  ranks: `1 == 1.0 == 1n == 1.0m == 1.00m`; `-0.0 == 0.0`; storage width and
  decimal scale are non-semantic metadata, not identity; `decimal.inf == inf`.
  The numeric order has the same ties, so neither `1.0m < 1.00m` nor
  `1.00m < 1.0m`. [C8.5, C8.6a, C16]

### S5.3 Sequences

- **S5.3.1** `range`, `list`, and `array` are one sequence family:
  `(1 to 3) == [1,2,3]`, element-wise in order. Unboxed numeric arrays are
  representation only — equality is never layout-based.* [C8.5-2]

### S5.4 Maps, objects, elements

- **S5.4.1** Map equality is key-unordered (JSON/XML, the document standards);
  accepted consequence: `a == b` does not imply `format(a) == format(b)`. [C8.6-R]
- **S5.4.2v3*** A nominal value equals only a value of the **same nominal
  type**, whatever its structural kind; a structural value never equals a
  nominal one, even with identical fields. Sameness of type is identity of
  the shared nominal record (S2.1.4), never equality of the type's name, so
  two modules' `Point`s stay distinct and an imported type stays itself.
  Given the same type, equality is structural over the **full** key set —
  declared fields and any extras alike — as an unordered map, then content
  ordered where the kind has content (the S5.4.3 shape). Methods belong to
  the type and identity is not content (S5.1.4v2), so neither takes part.
  [OB4, OB10, OB16, OB19]
- **S5.4.3** Element equality = tag + namespace, attributes as an unordered
  map (XML InfoSet), children ordered (document order is meaning).* [C8.6-R]

### S5.5 Functions and types

- **S5.5.1v2*** Function equality is **intensional**: same definition site +
  deep-equal captures. Site = static AST node identity `(module, node)` —
  never a memory address. Dynamically constructed functions compare by the
  content hash of their normalized AST (alpha-normalized), so
  `(x) => x + 1 == (y) => y + 1`. Captures compare recursively under
  S5.1.5, including errors and nan; self-identity does not bypass that
  comparison. [C8.7, C8.8, C9]
- **S5.5.2** Type equality is **representational** — normalized forms compare
  (`int|string == string|int`), not semantic equivalence (undecidable with
  constraints). [C8.5-4]

### S5.6 Dedup, grouping, hashing

- **S5.6.1v2*** `unique`, set semantics, and grouping use `==`: nulls group
  together and each `nan` stands alone. A comparison error must be preserved
  as failure, never treated as false or a successful singleton group; sort
  ties do not substitute for equality. The containing operation's error
  result boundary is SO50. [C8.6, C8.8]
- **S5.6.2** `a == b ⟹ hash(a) == hash(b)` wherever values are hashed: maps
  hash in canonically sorted key order; numbers hash via canonical value
  across representations. [C8.6-R, C8.5a]

---

## S6 Ordering and Sort

### S6.1 Two relations, by design

*The total order says where things go on a shelf; `<` says which is smaller.*

- **S6.1.1** The comparison operators `< <= > >=` answer magnitude questions
  only. Comparable: numbers, strings (dictionary order), datetimes (same-kind
  by instant; `date` vs `datetime` via day-start coercion; `time` vs the
  others → `error()`). Not comparable — `error()`: symbols, binaries,
  booleans, containers, all cross-family pairs. Statically-visible invalid
  comparisons are compile errors; dynamic ones return `error()`.* [C11.5]
- **S6.1.2v2** An error operand to `< <= > >=` propagates unchanged,
  including against null or nan. For non-error operands, poison stays
  incomparable (`nan < x` false both ways); `null < x` → `null`
  (absorption, one rule with `null + 1 → null`). [C11.5, C8.8]

### S6.2 The Lambda total order

- **S6.2.1** `sort` and `order by` use the separate total order:*

  > **null < false < true < number (by value) < datetime < symbol (path ⊂
  > symbol) < string < binary < sequence (range = list = array) < map <
  > object < element < type < function < nan < error**

  *Null is less than everything (absence); nan and error are beyond
  everything (broken).* [C11.4]
- **S6.2.2v3** The total order **totally refines `==`** — equal values always
  tie; ties resolve by stability. Numbers order by mathematical value with no
  representation ranks. Within-band: strings/symbols/binaries bytewise UTF-8
  (no locale collation); sequences lexicographic; maps via canonically sorted
  keys; elements by tag, attributes, children; objects — nominal values of
  ANY structural kind, the object band being orthogonal to the structural
  kinds (S2.1.1v4) — by type name, then attributes, then content.* [C11.4,
  OB4, OB13]
- **S6.2.3** Sort is stable; `desc` is **full reversal** — one pure order, no
  pinning exceptions. [C11.4]

---

## S7 Absence and Errors

*Total reads, checked writes, deliberate failures.*

### S7.1 Reads are total; writes are checked

- **S7.1.1v3*** Every invalid member/index **read yields `null`**. This
  includes out-of-bounds or negative sequence/string positions, missing named
  members, a key outside the base's domain (`array["name"]`, `array[5.5]`,
  `named_map[1]`), and a non-error base with no applicable member face. No invalid
  read raises or returns an error value. Null propagates through chained access
  (`data.users[5].name` → null end-to-end) and scalar arithmetic
  (`null + 1` → null). `arr[i] or default` is the coalescing idiom. [C5,
  C5.3b]
- **S7.1.2v2** Slices **clamp** to bounds and return an empty collection (or
  `""` for string results — the result type is preserved). Clamping is
  symmetric: a negative offset clamps to 0, never wraps from the end
  (`slice("hello", -2, 3)` = `"hel"`). An absent source *or absent offset*
  makes the whole selection `null` — a missed search degrades end-to-end
  instead of returning a plausible wrong prefix. An invalid non-error source
  or offset, including a fractional or non-finite offset, yields `null`
  (S7.10.7). [C5, RF3D, RF3E; USER, 2026-11-17]
- **S7.1.3v3*** Every invalid member/index **write fails with a language
  error**, subject to S7.4.1v2/S7.5 — never null or a silent no-op. This
  includes the same bounds, key-domain, and base failures covered by
  S7.1.1v3. Existing mutation control/reporting boundaries (§S7.7) remain;
  unification adds neither a new implicit exit nor automatic continuation
  after a failed write. *Reads ask a question; writes issue a command, and
  a command that silently does nothing hides bugs.* Growth is explicit
  (`push`/`splice`). [C5, C5.3b, TE-13.2]

### S7.2 Indexing and `last`

- **S7.2.1** Indexing is 0-based; an index is a position, not a direction.
  **Negative indices carry no meaning**: `a[-1]` is out-of-range → `null`,
  exactly like `a[len]` — both failure directions of a computed index are
  symmetric absence. [C15]
- **S7.2.2** Reaching from the end is the reserved word **`last`** =
  `len(container) − 1` of the innermost enclosing subscript's container;
  ordinary arithmetic applies (`a[last - 1]`, `a[5 to last]`). On an empty
  sequence `last = −1`, so `a[last]` → null and `a[last] = v` raises — no
  special case. On N-D arrays `last` resolves against the leading axis.* [C15]
- **S7.2.3** **The two-homes rule**: `last` is legal only inside subscripts
  and as a modifier in `limit` clauses (`limit last 10` — the last 10, in
  original order); everywhere else it is a syntax error. No `last()`
  function, `.last` property, or `first` keyword. [C15a]
- **S7.2.4** Functions never take the `last` keyword and never accept signed
  counts. The blessed API mirror is the named-option pair — the standard for
  every limit-taking function: `{limit: n}` = first n, `{last: n}` = last n;
  both = error; `{limit: 0}` means zero (*a count counts* — no zero
  sentinel); unlimited is absence, never `-1`.* [C15b]

### S7.3 Aggregation

- **S7.3.1** A `null` input makes the aggregate `null` — uniformly. `sum =
  reduce(+, v, 0)` stays literally true (SQL's skipping aggregates contradict
  SQL's own scalar algebra). Skipping is explicit: `xs[!null]`, or the
  `skip_null` option on denominator-sensitive statistics.* [C5.3]
- **S7.3.2** Monoid identities: `sum([])` = 0, `prod([])` = 1; identity-less
  aggregates (`avg`, `min`, `max`) over empty input yield `null`. [C5.3]

<a id="s74-the-three-failure-channels"></a>
### S7.4 Ordinary errors and system faults

*Ordinary errors have one value model and one acknowledgement discipline.
System faults retain their separate runtime policy.* [TE-13.2, C14]

- **S7.4.1v2** **Ordinary errors are values with uniform acknowledgement.**
  Constructing, returning, raising, or producing an error through validation
  creates no distinct soft/hard category. Every possible ordinary error
  outcome is subject to S7.5, independently of producer, return spelling,
  or `fn`/`pn` colour. Inference must retain the error possibility.
  *How an error was produced does not change what its receiver owes.* [TE-13.2]
- **S7.4.2v4** **`T^` is shorthand for `T | error` in every type position,
  including function returns.** Ordinary unions are the sole mechanism for
  specifying particular error outcomes: `T | E`, or `T | E1 | E2`, where the
  error alternatives classify error values. `T^E` is removed, not a second
  spelling of the union. No implicit broad ordinary-error allowance augments
  `E`; an error outside the contract must be handled, converted to an admitted
  error, or disclosed by widening the contract (S11.4.2v3). Equivalent types
  have identical admission and acknowledgement, irrespective of error origin;
  `raise` requires a return contract admitting its error, not caret spelling.
  Normal values undergo T's ordinary admission, including conversion and
  reification (S11.4.6v4); adding an error alternative does not weaken it.
  An ordinary non-error alternative does not become an error type by unioning
  it with `T`. Exceptional system faults retain S7.11. [TE-13.2–TE-13.4]
- **S7.4.3** **System faults** — stack exhaustion, out-of-memory, the `==`
  depth limit, compiler-inserted boundary defects. Never in types;
  transparent through `fn` frames; caught only at a `pn` `^ { }` boundary or
  the global handler (§S7.11). *We handle it for the user.*
- **S7.4.4** An error value is a first-class value carrying `code`, `message`,
  and source location; constructors `error(msg)`, `error(msg, source)`,
  `error({...})`. **Every error value is deliberate** — constructed by
  `error()`, returned by a `T | error` computation, raised under an error-admitting return
  contract, or produced by a failed deferred type check. Rich diagnostics are
  mandatory at every checked-channel failure (fault-channel records are
  pre-reserved and lean).* [C14, TE-4, TE-9]
- **S7.4.5v4*** System `fn` failures and effectful-reader failures obey the
  same ordinary-error discipline. *Absence in / no answer → `null`* (or `""`
  for string results); present-but-invalid → `error()` (§S7.10).
  Resource `input` and `fetch` are pn-family operations permitted in
  expression position. Resource `input` uses a cached acquisition. For a
  URL, the query is part of the resource identity. Changing a query value
  selects a separate cache entry. Each
  executed `fetch` initiates a fresh operation, including repeated calls
  with identical arguments. A cache hit has the same effect requirement
  as a miss (S12.1.6, D9.1.2v2). `e ^ { ^ }` returns
  the same error value, with no conversion to a softer category. [C14, C14a,
  TE-13.2]
- **S7.4.6v3*** **`raise v` completes the enclosing callable early with an
  error.** An error operand is returned unchanged; a non-error operand is
  normalized by `error(v)` (S7.4.4), stamped at the raise site, then returned.
  Constructing `error(v)` alone does not exit. In either `fn` or `pn`,
  this completes the call with the normalized error; `return` is also legal
  in both under S12.1.2v3. A caller receives the same outcome as an ordinary
  error return. [TE-21, TE-13.2; Design_Procedural §2.4]

### S7.5 Acknowledgment

- **S7.5.1v6** **Acknowledgement follows possible ordinary-error outcomes.**
  A receiving context acknowledges through an `error` arm in `match`, a
  handler (S7.6), explicit error classification (S7.5.6), postfix `^`, an
  initializer or whole-variable reassignment under S7.5.2v4, or an
  error-admitting parameter, return, or container destination under its
  existing contract. A filtered handler
  acknowledges only its matched error alternatives; residual errors still
  need a receiver. Error origin and equivalent type spellings do not alter
  the obligation. *Retaining or forwarding an outcome acknowledges it;
  inspection, recovery, and proof of success are not mandatory.* Composition
  follows S7.5.4; no binding or return annotation acknowledges unrelated
  expressions throughout its scope. [TE-13.1–TE-13.2, TE-16.3–TE-16.4, TE-18.2]
- **S7.5.2v4** **Binding acknowledgement follows type admission.** A
  `let`/`var` initializer or whole-variable `var` reassignment is acknowledged
  when its declared or inferred receiving type admits the possible error
  outcomes. `any` includes error
  (S11.4.3), so `any` and `any | error` acknowledge identically; aliases and
  equivalent type expressions do not change admission. An inferred binding
  preserves the error possibility, using a conservative type if necessary.
  A proven incompatibility is a static error. If an explicit contract's error
  admission is undecidable, **warn and defer to the ordinary runtime check**
  (S11.4.1v5); bind the admitted value or validation error and continue
  (S7.7.2v2, S7.7.4v2). The effective binding type retains the failure possibility.
  Mere inference imprecision does not require an acknowledgement warning.
  An admitted error is retained as a value, so subsequent statements can
  execute. The warning permits unresolved
  binding admission; it never authorizes an unchecked value as `T` or an
  implicit block exit. An unannotated variable's earlier inferred type is
  not a fixed admission contract for later assignments. Capturing the outcome
  acknowledges it without mandatory immediate inspection; later uses respect
  its effective type. Other receiving-position rules are unchanged.
  [TE-13.1, TE-18.1–TE-18.2]
- **S7.5.3v3** `a or b` defaults only `null`, `false`, and `""`; an error
  from `a` remains the expression's error and `b` is not evaluated (S3.4).
  Its type must retain that possibility: `or` does not itself acknowledge or
  recover an error. The resulting outcome can be received under S7.5.1v6.
  Recovery is explicit, as in `int(s) ^ { 0 }`; ordinary defaulting after
  propagation is `a()^ or b` where the enclosing return permits propagation.
  [TE-22, TE-13.2]
- **S7.5.4** **Acknowledgement composes through error-preserving operations.**
  When an operand's possible error reaches the enclosing expression's outcome,
  its receiving context may acknowledge that outcome once; inference must
  preserve the error alternative. Thus `let n = int(text) + 1` retains the
  composed value-or-error outcome without a separate handler at each operand.
  This grants no acknowledgement to nested statements or calls whose errors
  do not reach that receiver. An error produced by a handler body is a fresh
  outcome requiring its own receiving context. [TE-13.2]
- **S7.5.5v2** **An unacknowledged fallible result may not be silently
  overwritten in a procedural sequence.** Statically reject a possible ordinary-error
  outcome whose result is replaced without capture, handling, or propagation;
  a later statement or the function's return annotation does not acknowledge
  it. A final outcome is checked against its actual receiving return contract.
  No-result statements do not overwrite it (S12.1.2v3). This static obligation
  adds no runtime early exit. A captured but uninspected outcome remains
  legal; an unused-fallible-binding lint is a separate question. A rejected
  element or field store that can reach the caller as a procedure's error
  outcome under S7.7.6v2 requires the same acknowledgement, including for
  a `pn` with no declared return type. The originating store keeps its
  existing containment boundary. [TE-13.2; LR12-27, USER, 2026-11-24]

- **S7.5.6** **Explicit error classification acknowledges the tested
  outcome.** `e is (error | null)` evaluates `e` once and tests its value
  against the union; errors and null match, while false, empty text, zero,
  and empty collections do not. The explicit `error` alternative acknowledges
  the tested ordinary error; the test does not recover the original value
  or assert success. Use this type test, not new `=^` or `^=` operators:
  those proposed shorthand operators are rejected. [S7.9.1, TE-16.3]

- **S7.5.7** **No `empty` keyword or predefined error-or-null shorthand.**
  Users may declare `type empty = error | null;` and test `e is empty`.
  This is an ordinary scoped type alias with the same admission and
  acknowledgement as the expanded union, not a new value category or
  truthiness rule. *Existing aliases meet the need without reserving a
  word.* [TE-16.3]

<a id="s76-discharge-the-handler-and-postfix-"></a>
### S7.6 Discharge: handlers and postfix `^`

- **S7.6.1v9*** **`e ^ { … ^ … }` is the unfiltered postfix error handler and is
  origin-independent** — it receives ordinary error values and (at `pn`
  boundaries) system faults, binding the error to handler-local `^`
  (innermost-wins). The operand is evaluated exactly once; the handler
  introduces no `~` binding: `~` retains the current-value meaning supplied by an enclosing pipe,
  match, constraint, or view context, and a non-error operand passes through
  unchanged, including `null`, `false`, and `""`. Typing removes the handled
  error alternatives:
  `type(e ^ { h }) = (type(e) \ error) | type(h)`.

  An error selects the handler body; its normal result becomes the expression's
  result. An error produced by the body is a fresh outcome and is not consumed
  again by the same handler. **The handler produces its normal result for both
  `fn` and `pn` operands**, including when used as a standalone statement. In a
  procedural sequence that result replaces the preceding result under
  S12.1.2v3; a later result may replace it in turn. A final handler supplies
  the block's result. A `null` result replaces an earlier value; it is not
  suppressed. `return` inside the body exits the enclosing callable, not just
  the handler; `raise`, `break`, and `continue` retain their ordinary targets.

  The receiving type must retain any error returned by the handler body;
  using a handler does not by itself prove a clean result. A body that exits
  through `raise` / `return` contributes no normal recovery result. The
  outcome type and its receiver obey S7.5.4 and SI14v3.

  Ordinary error outcomes always reach this handler by normal return and a
  local generated branch; the handler never uses non-local recovery for an
  ordinary language error. A handler may protect a procedure call
  that suspends (S7.6.7v5), with the same single-evaluation, result, and
  fresh-outcome rules after resume. [TE-16.1, TE-16.2, REH-D8, REH-D12]
- **S7.6.2v5** The unfiltered and filtered handlers are left-associative
  postfix-primary forms `primary ^ { body }` and `primary ^ErrorType { body }`
  (S7.6.9). They share member/query precedence. `a + b ^ { h }` means
  `a + (b ^ { h })`; handling the sum requires `(a + b) ^ { h }`.
  Handler results remain primary-like, and chains associate from the left.
  A caret followed by a handler body, or a named error selector and its body,
  selects handling; a bare postfix caret remains propagation (`f()^ - 1`).
  Bodies are brace-delimited under S16.2.6v2/S16.4.3v4. `or^` is a separate
  infix fallback at ordinary `or` precedence (S7.6.8).
  **There is no success or cleanup suffix.** `e ^ { h } ~ { v }` remains
  a syntax error, never `finally` or unrelated trailing expressions. There
  is no prefix-handler shorthand. Carets belong to their constructs, never
  to `call_expr`. [TE-16.2–TE-16.4]
- **S7.6.3v3*** **Postfix `e^` propagates** and occupies the same
  left-associative postfix-primary tier as the handler, member access, and
  query access. Its operand is a primary expression; parentheses admit a
  wider expression. The propagation construct owns its caret — a call has no
  optional trailing caret. Propagation yields the error-free success type (a
  type-narrowing operator — `let b = a()^` gives `b : T`,
  lane-eligible) and forwards the combined error set to the enclosing
  function's error-admitting return contract. In a declared plain-`T` function it is a
  compile error. `^` on an operand whose *explicit* type excludes error is a
  compile error; where cleanness is merely inferred, a defensive `^` is
  warn-only. [TE-13]
- **S7.6.4** **`?` is not propagation.** Postfix `?` is the query operator;
  `T?` is the nullable type marker. The propagation spelling is `^` — a
  deliberate divergence from Rust/Swift habits. [TE-13]
- **S7.6.5v4*** Retired split bindings `let a^err = e` and prefix error
  tests `^err` / `if (^err)` remain unavailable; use `e is error`.
  Postfix `e ^ErrorType { h }` is a filtered handler, not a restored prefix
  test or a new error-variable binder. Handler-local `^` denotes the caught
  error in `^ { }` / `^ErrorType { }`, and the actual triggering value in
  `or^ { }` (S7.6.8). Innermost binding wins; no handler introduces `~`.
  Type-level `T^` and postfix propagation retain their distinct grammatical
  positions. [TE-16, TE-16.3–TE-16.4]
- **S7.6.6v6*** Division of labor: `or` defaults ordinary falsy values
  and preserves errors; `^ { }` recovers errors only; `^ErrorType { }`
  recovers matching errors only; `or^ { }` recovers ordinary errors and
  defaults falsy values together. `match` branches explicitly; postfix `e^`
  propagates an error. Recovery outcomes are fresh results, and all forms
  respect their receiving contracts. Ordinary `or` does not itself acknowledge
  errors. None of the handler forms is general cleanup. [TE-16.2–TE-16.4,
  TE-22]
- **S7.6.7v5*** **Procedure handlers produce values under the same rules as
  function handlers.** In procedural context, `pn_call() ^ { h }` is valid
  in a binding, another value position, or a statement sequence; the callee's
  `pn` effect does not erase its result. The call may suspend and resumes in
  place with the same success/error selection and result as a synchronous
  call. *Suspension is invisible to error handling.* The S12.1 effect
  restrictions still apply: this does not permit a `pn` call in `fn` context.
  [TE-16.1, ER-D13, REH-D12, REH-D13, Runtime_Async RA1]

- **S7.6.8** **`e or^ { h }` combines ordinary-error recovery and falsy
  defaulting.** Evaluate `e` once. An error, `null`, `false`, or `""` selects
  `h`; every other value passes unchanged (S3.1v2). The body binds `^` to
  the actual triggering value and preserves outer `~`. Evaluate the body
  once and return its result unchanged, including a fresh error or falsy
  value; do not run the fallback again. Its result/control/suspension rules
  follow S7.6.1v9/S7.6.7v5. `or^` is one contiguous operator, left-associative
  at ordinary `or` precedence: `a + b or^ { h }` protects the sum. `^or`
  is not an alias; postfix propagation followed by `or` retains its meaning.
  This adds neither a new falsy value nor a system-fault policy. [TE-16.3]
- **S7.6.9** **`e ^ErrorType { h }` handles matching ordinary errors.**
  The selector names an error type/pattern and uses the existing `is`/`match`
  classification rules. Evaluate `e` once; a matching error selects `h`
  with `^` bound to that error. Non-errors and nonmatching errors pass through
  unchanged; a miss does not return from the enclosing callable. Only the
  matched error alternatives are discharged; residual and body-produced
  errors remain possible outcomes needing acknowledgement. `type E = error`
  still matches all errors; naming an alias does not create a new error kind.
  Chaining is ordinary left association:
  `e ^A { ha } ^B { hb }` means `(e ^A { ha }) ^B { hb }`; the second
  handler also sees errors produced by `ha`. Use a single `match` to select
  exclusively from the original outcome. Body, effect, and suspension rules
  follow S7.6.1v9/S7.6.7v5. System faults retain S7.4.3/S7.11; this rule
  specifies ordinary-error filtering. [TE-16.4]

### S7.7 Validation outcomes and boundary behavior

*Validation produces an outcome; declarations and whole-variable reassignments
do not choose a block to abandon.* [TE-18.1–TE-18.2]

- **S7.7.1v3*** **Binding validation is an expression-level operation**
  yielding an admitted value or a rich error. Failure of a `let`/`var`
  initializer or whole-variable reassignment check never implicitly exits its
  block. Validation composes with ordinary handlers and explicit propagation; its standalone
  surface spelling remains to be settled. In ordinary expression composition
  (`a + e + b`) the error flows as a value and the expression types
  `T | error`. (Strict left-to-right
  evaluation order is *not* normative.) [TE-18.1–TE-18.2]
- **S7.7.2v2** **A deferred initializer binds its validation outcome.** For
  `let a: T = val` (likewise `var` initialization), proven admission adds no
  validation-error alternative; proven incompatibility is a static error. Undecidable admission
  warns and checks at runtime: `a` receives the admitted value or a rich
  validation error, and execution continues. Its effective type includes
  `T | error`, conservatively approximated if `T` is runtime-dependent;
  declared `T` remains the admission contract, not proof of a clean outcome
  (SI14v3). No invalid original value is passed off as `T`. A declaration
  still contributes no result (S2.5.4v3); a bound error becomes the block's
  result only through ordinary result-producing code. [TE-18.1]
- **S7.7.3*** A declared parameter guards at the **call site**: on failure the
  function is not entered and **the call expression evaluates to that
  error** — call-site contagion, never a hidden early return, never a
  widening of the callee's signature. [TE-18, TE-5]
- **S7.7.4v2** **Whole-variable reassignment uses the initializer admission
  rules unchanged** (S7.5.2v4, S7.7.2v2). Evaluate the RHS once. Proven
  admission stores its outcome; proven incompatibility is a static error;
  undecidable explicit admission warns and validates at runtime. Store the
  admitted value or rich validation error, replacing the previous value, and
  continue without implicit block exit. Update the effective type without
  weakening the declared target (SI14v3). A known `int | error` source still
  cannot enter declared `int`; an inferred receiver or declared `int^` can
  retain it. An RHS handler does not bypass subsequent annotation validation.
  Explicit RHS control transfer retains its ordinary target and does not
  complete the assignment. [TE-18.2]
- **S7.7.5v3** **Initializer or whole-variable reassignment failure inside
  a loop does not skip its body or abandon the loop.** Declarations and
  accumulator reassignments follow S7.7.2v2/S7.7.4v2; later statements and
  explicit recovery remain reachable.
  The enclosing `for` collects its body's ordinary result, including an
  error if that is the result, under the existing collection rules. This
  ruling does not settle dedicated typed loop-variable admission. [TE-18.1–TE-18.2]
- **S7.7.6v2*** **Element/field stores keep their separate failure contract.**
  They reject invalid writes before commit and retain their diagnostic tiers:
  static error for proven incompatibility, warning for deferred failure with
  a tail to abandon, and a runtime report of retained/partial container state.
  Store failure-control boundaries are unchanged. Containers are not scoped
  away; S7.7.4v2 does not authorize storing an error
  in a clean element/field. Whole-variable reassignment has no extra
  module/closure failure exit; the restrictions on module state and writes
  through captures remain (S9.1.4). [TE-18, TE-18.2]
- **S7.7.7v4** **Validation errors can be handled as ordinary values.**
  Recovery after a deferred initializer or whole-variable reassignment failure
  is reachable through the bound outcome: `a ^ { … }`. A handler on either
  RHS handles that expression's outcome, not a later failure of the annotation
  check. To recover or propagate before binding a clean `T`, include validation itself in the
  handled or propagated expression. `or` never recovers an error.
  [TE-18.1–TE-18.2, TE-22]

### S7.8 Containers and errors

- **S7.8.1*** Acceptance is read from the **destination contract**, never from
  syntactic position — uniformly for literal elements, indexed/field stores,
  `push`/`splice`, parameters, and returns: a contract that admits error
  (`any`, `error`, `T | error`, unannotated boxed slot) **accepts**; a native
  lane whose source is provably infallible enters the lane branch-free; a
  native lane whose source is only `T | error` **cannot enter the lane** —
  the value stays boxed until discharged, and the standing acknowledgment
  obligation is what narrows it. *Typed containers are all-or-nothing by
  construction; per-element error retention is a capability of Item-lane
  containers.* [TE-17]
- **S7.8.2** Both spellings are visible in source:
  `[ f(x) ^ { 0 } for x in xs ]` → `int[]`, lane preserved;
  `[ f(x) for x in xs ]` → `(int | error)[]`, boxed, per-element errors
  retained. This is type-level, not representation-level: `int[]` excludes
  error because its element type does; `ArrayNum` may hold `nan` (a float
  value, not an error). [TE-17]

### S7.9 What an error participates in

*An error is a failure that has not yet been discharged.* The split is one
question: **can the result be mistaken for a successful computation?** [§7.6 record]

- **S7.9.1** **Type family participates**: `err is error` → true, `type(err)`
  → `error`, `match` dispatches the error arm — detection must always work.
- **S7.9.2v3** **Logical evaluation and comparisons propagate**: `if (err)`, `not err`,
  `err and x`, and `err or x` yield the encountered error (S3.4–S3.5).
  Recovery remains explicit through the handler or a type-directed branch.
  Equality and magnitude comparisons likewise preserve encountered errors,
  including recursive content comparisons (S5.1.1v2–S5.1.5, S6.1.2v2).
  Type classification (S7.9.1) and total sorting (S6.2) remain separate.
  [TE-22, C8.8]
- **S7.9.3** **Value family propagates**: `string/symbol/name(err)`,
  `len(err)`, arithmetic, comparisons, conversions, `err in x`, `err at x`,
  and every other value function return the error. `in` searches one level,
  so a `false` would read as "error-free" — the honest answer is that the
  question was not answered. One exemption: **`print(err)` participates** —
  inspection, and it emits rather than returning a flowable value.
- **S7.9.4** **Containment is not participation**: `[err]` is an array,
  `len([1, err, 3])` is 3 — propagation concerns an error *being* the
  operand, not being reachable from it. A recursive content comparison does
  make a visited child its operand, so S5.1.5 applies there.

### S7.10 The sys-func return contract

*Take input broadly; keep results in domain. Preserve the successful result's
cardinality, and keep failure on a separate channel.* [RF1–RF6, §7.7 record]

- **S7.10.1v3** Result shape is fixed by the contract, never by cardinality,
  for array, list, and text inputs: zero-to-many → `[]`; zero-or-one →
  `null`; string-valued no-content → `""`; non-admissive invalid input →
  `error`. The four are distinct and must stay distinguishable. A list input
  is processed as the array it is and yields an array result (S2.5.7v4) —
  `take((1, 2, 3), 1)` is `[1]`, never the collapsing item.
- **S7.10.2v2** Admission is an explicit per-function contract: an **admissive**
  case has a meaningful no-answer reading and returns result-domain absence
  (`arr[-1]`, `argmin([])`); a **non-admissive** case returns a detailed
  `error()` where absence would hide a malformed source (`int("abc")`,
  malformed `parse`). Both absences are falsy, so `f(x) or default` handles
  absence uniformly; an error requires explicit recovery (S7.5.3v2).
  The query functions in S7.10.7 classify invalid non-error inputs as absence
  and return `null`, independently of their successful result's cardinality.
  A declared type boundary is always non-admissive on mismatch.
- **S7.10.3** **No in-band sentinels, ever.** `index_of`, `last_index_of`,
  and `ord` return `int | null` — absence is never `-1`, never an unchanged
  input. *A sentinel is only a sentinel at rest; `null` survives
  computation.* Migration: `idx >= 0` remains a valid found test; `idx < 0`
  silently breaks (null comparisons are false) — absence is tested with
  `is null`. Private `-1` adapters must normalize at the Lambda boundary.
- **S7.10.4** Error operands are rejected at the call boundary (parameters
  are `any \ error`), keeping "error operand" distinct from "no match".
- **S7.10.5v3*** Vectorized sys funcs are sequence-in, array-out
  (S2.5.7v4): array or list in → array out, one lane never collapsing to a
  scalar and zero lanes a typed empty `[]`; `null` in is `null` out, so
  `null ⊕ x` is `null`; lane exceptions produce lane values (`nan`/`inf`),
  never a shape change. The vectorized *operators* keep the operand kind
  instead (S2.5.7v4, S10.2.1).
- **S7.10.6** A mutator family picks one public convention (updated owner, or
  unit) and holds it; `[]` never means "mutation succeeded"; invalid mutation
  is `error`, never the unchanged input. (Which convention — open, App. B.)
- **S7.10.7** **Query system functions are total on non-error inputs.**
  `slice`, `take`, `drop`, `find`, `replace`, and `split` return `null` for
  invalid non-error inputs, including unsupported sources, selectors,
  pattern domains, and option values. Valid empty results keep their normal
  shape: `[]` for collections and `""` for strings; a valid replacement with
  no matches returns the source. Existing errors retain S7.10.4 and system
  faults retain S7.11. Pattern construction and parsing keep their own
  checked contracts. [Sys_Func RF3E; USER, 2026-11-17]

### S7.11 System faults and recovery

- **S7.11.1v2** Fault reasons are a closed, typed native set: stack overflow,
  side-stack exhaustion, out-of-memory, and runtime boundary defect. Faults
  never enter function types and are never a normal call-result ABI —
  recursion never forces an error alternative into a function return type. Structural-equality depth
  exhaustion is instead a language-visible ordinary error and propagates by
  explicit completion through each frame. [ER-D4, ER-D9, D1.4]
- **S7.11.2v2** Faults pass transparently through `fn` frames; only `pn`
  boundaries and execution boundaries own them. A caught fault cannot resume
  the abandoned expression. A task's boundaries live on its own activation
  and stay armed across its parks; a fault in a task is contained there, and
  the task completes with the fault result. (Revised 2026-10-05, v2: v1 said
  recovery frames never survive a scheduler yield.) [ER-D9, ER-D11,
  Runtime_Async §4.5]
- **S7.11.3** Transaction barriers (module init, hosted-guest entry) take
  priority over inner handlers: no handler may resume through a
  half-initialized module or abandoned guest activation. Fault delivery
  cannot allocate; on OOM-during-error the primary error is discarded and
  `OUT_OF_MEMORY` is raised with the prior code attached. [ER-D2, ER-D6]
- **S7.11.4** Production containment is fail-stop: recoverable faults use
  recovery frames; arbitrary memory faults terminate the process and are
  never recast as language errors. Unhandled faults abort with a report.
  Fault *timing* is exempt from S1.6 — when a stack limit fires may differ
  across execution tiers.* [ER-D10]

---

## S8 Membership and Iteration

### S8.1 The `in`/`at`/`of` axis

- **S8.1.1v2** **Three axes, one key class each.** `in` is value membership
  over every member; `at` is name membership — the `NameKey` class; `of` is
  position membership — the `IntKey` class (S8.2.1v4). Each axis is used
  identically in iteration and membership: `for (x in coll)` ↔ `x in coll`;
  `for (k at m)` ↔ `k at m`; `for (i of a)` ↔ `i of a`. Operand order:
  member left, container right. `of` tests a key, never a value: `i of c`
  holds iff `i` normalizes to an `IntKey` that `c` holds — `1.0 of [10, 20]`
  is true; `-1 of [10, 20]`, `"1" of [10, 20]` and `0 of {a: 1}` are false —
  so `i of arr` is the index-bound test. *Whatever `for…in` walks, `in`
  tests; whatever `for…at` walks, `at` tests; whatever `for…of` walks, `of`
  tests.* The one-name form always binds what the axis is named after — a
  value, a name, a position — so `for (x of a)` yields positions where
  JavaScript's `for (x of a)` yields values; the values are `for (x in a)`.
  (Revised 2026-10-12, v2: added the `of` axis; `in` and `at` are unchanged.)
  [C5.3a, C22]
- **S8.1.2v3** On elements and objects, `in` ranges over attribute values
  then children; `at` ranges over attribute keys; `of` ranges over content
  positions — one meaning across the map/list duality. On a structural map
  `of` walks nothing, as `at` walks nothing on an array (S8.1.3v2); on a VMap
  `of` walks its `IntKey` entries, which are keys rather than positions and
  may be negative (S8.2.1v4). (Revised 2026-10-12, v3: `of`.) [OB4, C22]
- **S8.1.3v2** **Axis and arity are independent.** The axis (`in`/`at`/`of`)
  selects WHICH members are walked; the arity of the binding selects the
  PROJECTION over those same members. One name binds the axis's own element —
  `for (x in c)` a value, `for (k at c)` a name, `for (i of c)` a position.
  Two names bind `(key, value)` of each walked member, on any axis:
  `for (k, v in c)`, `for (k, v at c)` and `for (i, x of c)`. The axis still
  decides membership, so the paired forms are not synonyms — on an element
  `for (k, v at e)` yields attribute pairs only and `for (i, x of e)` child
  pairs only, while `for (k, v in e)` walks both; on an array `for (k, v at
  a)` is empty because an `IntKey` is not a name, and on a map `for (i, x of
  m)` is empty because a name is not an `IntKey` (S8.2.2v6). An index
  annotation names a key class, so on `in` it narrows the walk —
  `for (i: int, x in c)` ≡ `for (i, x of c)`, `for (k: symbol, v in c)` ≡
  `for (k, v at c)` — while on `at` or `of` it must restate the axis:
  `for (i: symbol, x of c)` is a compile error. S8.1.1v2's mirror law is
  unaffected: it equates the single-name iteration with membership on the
  same axis, and the paired form walks that identical member set. (Revised
  2026-10-12, v2: `of`.) [C5.3a, C22]

### S8.2 The key space

- **S8.2.1v5*** **A relative path subscript navigates from its receiver.**
  For a concrete node and a relative path value `r`, `node[r]` applies the
  recorded steps from `node` and returns the selected value. For example,
  `node[\.body.0]` reads `node.body[0]`. A path held in a variable works
  like a literal. An absent member follows S7.1.1v3. Ordinary scalar keys
  use the following domains.
  Every container has a fixed key domain. The sequence face of
  arrays, lists, and ranges uses non-negative `IntKey`s. An `int`, `float`, or
  `decimal` subscript normalizes to an `IntKey` only when its value is finite,
  mathematically integral, exact in the index integer domain, and
  non-negative: `a[5]`, `a[5.0]`, and `a[5.00n]` select the same member.
  Fractional values such as `5.5`, negative integral positions, strings, and
  symbols do not name sequence members. A structural map's named face accepts
  string and symbol subscripts as `NameKey`s; the empty string is a valid,
  distinct name rather than absence. A **VMap** has exactly two canonical key
  classes: `NameKey` (a symbol key, with string and symbol spellings
  normalized by exact contents) and `IntKey` (any finite, mathematically
  integral numeric value). Thus `1`, `1.0`, `1n`, `1.0m`, and `1.00m` name one
  VMap entry; fractional numbers, `nan`, infinities, booleans, and every other
  kind name none. VMap `IntKey`s are map keys, not sequence positions, so they
  may be negative. An element or an object exposes both faces: an `IntKey`
  selects a content child, while a `NameKey` selects an attribute.
  Any subscript not admitted by the selected container face is an invalid
  member access: the read yields `null`, while the write fails with a language error
  under S7.1.3v3/S7.4.1v2. On an object a `NameKey` subscript is the dynamic
  form of dot — `obj["m"]` resolves exactly as `obj.m` does (S12.3.3v2),
  reaching the type's methods before yielding `null`.
  `for (k, v in c)` exposes the resulting canonical key uniformly
  (`[for (k, v in [10,20]) k]` → `[0, 1]`). [C5.3b, C8.6a]
- **S8.2.2v6*** **One name space, keyed by namespace and normalized
  spelling.** A *name* is a `NameKey`. Lambda spells a key three ways — a bare
  name (`a`, `ns.a`), a symbol literal (`'a'`, S16.8.7) and a string (`"a"`,
  as a subscript or a key carried by data; a map literal admits only a name
  or a symbol as a key, since a symbol is accepted nearly everywhere a name
  is and admitting a string there would make those positions ambiguous —
  Design_Syntax §7.8, ruled 2026-10-06) — and all three denote keys in one
  space: a key's
  identity is its resolved namespace plus its normalized characters, the
  characters of the literal once quotes are removed and escapes decoded.
  **Canonical encoding is UTF-8, with lossless WTF-8 for hosted JS lone
  surrogate units (S1.11).** Valid surrogate pairs use their scalar UTF-8
  encoding; lone units stay distinct. Canonicalization never applies Unicode
  normalization, case folding, locale rules, or replacement characters. A
  string key and an unqualified name or symbol live in the global namespace,
  so `{a: 1}` and `{'a': 1}` declare one key, and `m.a`, `m['a']` and
  `m["a"]` read it; the empty name is a valid, distinct key. A qualified name
  `ns.a` is a key in namespace `ns`,
  distinct from the global `a`; a namespace is itself a name, qualified
  recursively, and two spellings name one namespace iff the evaluation's
  resolver (S2.4.4) takes them to the same root — identity follows the
  resolved namespace, never the prefix as written (S2.4.3v3). Iteration
  exposes the empty name as `symbol.empty` (S2.2.2v2), so
  `for (k, v in {"": 1})` yields `k == symbol.empty` and `len` still counts
  every name the walk yields; `m[symbol.empty]` reads it. `at` ranges over
  names, so `1 at [10, 20, 30]` is **false** — the narrower reading is what
  lets `for (k at e)` give an element's attributes without its children;
  positions are the `of` axis, so an index bound is written `i of arr`
  (S8.1.1v2). *An implementation identity — an
  interned id, a pooled pointer — may prove two keys equal; it never proves
  them different (D3.4.4).* (Revised 2026-10-06, v4: v3 normalized string
  and symbol spellings by contents but left bare names and namespaces
  unstated, so the design layer had taken interned ids as identity. v6,
  2026-10-12: the index-bound idiom is `i of arr`, not `i < len(arr)`.)
  [C5.3b, C1.6b, C21, C22; §8.0.1 record]
- **S8.2.3*** **Methods are members of the type, never of the value.** An
  object's key domain is its attributes and content; its methods live on the
  type value `T`. Everything that walks the key domain — `in`, `at`, `of`,
  `for … in`/`for … at`/`for … of`, `len`, `keys`/`values`/`names`, `==`, the total
  order, formatting — sees attributes and content only: `"m" at obj` is
  false even when `obj.m` resolves a method, exactly as `"sum" at {a: 1}`
  is false today while `{a: 1}.sum()` calls the builtin. `"m" at T` may be
  true. Member access — `obj.m` and its dynamic form `obj["m"]`, one
  operation — resolves beyond the key domain (S12.3.3v2); membership and
  iteration do not. [OB4, OB5]

- **S8.2.4v3*** **Two subscript worlds: a type key answers as XPath, a positional selection as NumPy.** `e[T]` walks `e`'s content as `for (x in e)` does — a list, range, array, map (its values) or element (attribute values, then children) — and keeps each `x` that is `T` and is not `null`; it answers as a subscript does: the match itself for one, `null` for none, a list for two or more — the run `T*` (S11.1.6v2), collapsing by S2.5.5v2 — so a lone match needs no unwrapping (`doc[<title>]`) and `if (e?T)` is the absence idiom; `count(e?T)` is the match count (S8.3.3v3), `len` is not. A list is stepped set-at-a-time: `e[T]` on a list applies the step to each item and splices, so `html[table][tr][td]` reads as XPath's `//table/tr/td` at any number of tables; a scalar item has no content, so `(1, "a", 2)[int]` is `null` where the array `[1, "a", 2][int]` is `(1, 2)` (an array is a container, a list a sequence: S2.5.1v2). `e?T` / `e.?T` (S7.6.4) is `e[T]` applied recursively in document order, the root excluded / included — on a list, each item's descendants, so `html?<div>?<div>` is the divs nested in divs. A `null` value never matches, even under `T | null` or `null`. The result is a value, never an item-position producer: `[e?T, 9]` with no match is `[null, 9]`; `*e?T` splices whatever there is. **Positional selections are NumPy's**: a range `[i to j]` (S7.1.2), a boolean mask, and an index array `[[1, 3, 5]]` yield an array whatever the count — a range clamps and is `[]` when empty; an index array keeps its own length, and an out-of-range or negative position contributes `null` (S7.1.1v3, S7.2.1) — and they compose with a type key: `e[T][1 to 3]` slices the run, on a lone match that value's own content. *Why two worlds: a type key names members, and the one expected match must not need `[0]`; a positional key names a window, whose shape must follow the key, not the data (R's `drop = TRUE`). Aligning them breaks one or the other — ruled 2026-09-26 after an array reading of the type key was tried and reverted.* [Expr_Query §4.1]

- **S8.2.5** **The item step `.*` and its closure.** `e.*` is the
  run (S8.2.4v3) of `e`'s items in walk order — what `for (x in e)` walks
  (S8.1.2v3): an array, list or range by item, a map by value, an element by
  attribute values then children — so `e.*` ≡ `e[any]`, and named and
  indexed members are both items (`users.*.name` reads JSON). `e.**` is zero
  or more applications of `.*` — `e`, then `e.*`, then `e.*.*`, … — spliced
  in document order (pre-order), so `e.**` ≡ `e.?any`, `e.*.**` ≡ `e?any`,
  and `e.*` never includes `e`: glob's `a/*/b` against `a/**/b`, XPath's
  `a/*` against `a//b`. Text is a scalar to the walk, as it is to `[any]`:
  `"abc".*` is `null`, although `for` and `|>` walk text by code point
  (S2.5.8). The steps have ordinary member precedence and chain: `e.*.b`,
  `e.**[<p>]`, `e.*.~~`. A wildcard step always has a base: bare `*.a` and
  `**.b` do not exist (`*` is spread, S12.3.5v2; `**` is power), and in a
  body that binds `~` the spelling is `~.*.a` (S10.1.7v4 leaves only bare
  names implicit). *Why closure: self-inclusion is the zero-step case, not a
  convention, which is what keeps `a.*.b` from reading `a.b`.* (Ruled
  2026-10-20, USER.) [Expr_Query §4.4, S16.8.6v4]
- **S8.2.6** **A run is stepped set-at-a-time by every key kind except
  positional.** S8.2.4v3's list rule extends from the type key to every
  navigation step: a name step (`.b`, `.'b'`, `["b"]`), the type key `[T]`,
  the queries `?T`/`.?T`, the wildcards `.*`/`.**`, the parent `.~~` and the
  root `./` apply to each item of a list in order as if it stood alone; the
  results splice into one run, `null` results drop, and the run collapses by
  S2.5.5v2 — so `html?<div>.class` is the classes, `(e?<p>).b` the `b` of
  every `p`, and a stored run steps as an inline one, since being a list is
  the whole property. Positional keys — an integer, a range `[i to j]`, a
  mask, an index array — select a window over the run itself (S8.2.4v3):
  `(html?<p>)[0]` is the first `p`, XPath's `(//p)[1]`; the per-item reading
  `//p[1]` is the pipe `html?<p> |> ~[0]`. Methods first: a name on a run
  resolves the list type's methods before mapping (S8.2.1v4, S12.3.3v2), so
  `run.len()` is the method and a field spelled like one is reached by pipe.
  An array is not a run: `arr.b` stays `null` under S8.2.1v4, `arr[T]` walks
  the array's own content, and `arr.*.b` is the uniform spelling for both
  kinds (S2.5.1v2). Steps never deduplicate (Expr_Query §4.1): `e?<p>.~~`
  yields a shared parent once per child. *This supersedes the deferral of the
  auto-mapped member step (Expr_Query §12): ruling by value kind, not by
  spelling, is what keeps `let d = html?<div>; d.class` equal to
  `html?<div>.class`.* (Ruled 2026-10-20, USER.) [Expr_Query §4.4, §12]

### S8.3 `len`

- **S8.3.1v3** The law: **`len(x)` is the number of iterations `for (i in x)`
  performs.** Consequences, not separate rules: `len("str")` = 3 (text walks
  by code point, S2.5.8); `len(5)` = **0** — a non-text scalar has no
  content, so `for (i in 5)` iterates nothing, while the mapping pipe and
  `|:` treat a scalar as one member by their own rule (S10.1.2v7,
  S10.1.6v3): a placement, not an iteration;
  `len([[1,2],[3]])` = **2** (shallow — the count indexing needs);
  `len({a: null, b: 2})` = 2; `len(null)` = 0 (absence is the empty
  sequence); `len(err)` = **error** (iterating an error yields an error, not
  nothing — collapsing it onto 0 would make a failed computation
  indistinguishable from an empty one); `len(<e a:1, b:2, "t">)` = **3**
  (attributes + children); `len(<Point x: 1, "t">)` = **2** for an object
  no matter how many methods `Point` declares (S8.2.3). [§8.1 record, OB4]
- **S8.3.2*** Lazy sequences: a forceable stream's `len` forces and returns
  the actual size; a non-forceable/infinite stream's `len` is **`inf`** — the
  honest answer, impossible to mistake for a size. Consequently a `for` over
  a statically-infinite stream is a **compile error**; unbounded streams are
  consumed by recursion with an explicit termination condition. [§8.1 record]
- **S8.3.3v3** Two lengths: `len` measures content; `count(x)` is the size
  of the run `x` is (S2.5.5v2, S11.1.6v2) — `0` for `null`, `len(x)` for a
  list, `1` for any other value (an array or text is one item) — and an error
  propagates, as for `len` (S8.3.1v3). For a sequence literal,
  `len([x₁, …, xₙ]) = Σ count(xᵢ or 1)`: a written `null` is one item of a
  literal although a run of none is `null`. A list splices
  wherever it lands as an item, bound or not (S2.5.1v2, S2.5.6): with
  `let r = for (x in [2, 3]) x`, `len([1, r, 4])` is 4. An array counts as
  one item — `[for …]` keeps a collection whole. [§8.3 record, Design_Syntax
  §7.27]

### S8.4 Projections

- **S8.4.1v2** `keys(c)` ≡ `[for (k, v in c) k]`; `values(c)` ≡
  `[for (k, v in c) v]`; `names(c)` ≡ `[for (k at c) k]` — arrays: a
  projection of a persistent container is an array (S2.5.7v4), never a
  collapsing list (`keys({a: 1})` is `['a']`, `keys({})` is `[]`). Defined by
  the comprehensions they abbreviate; deliberately not built in until a call
  site pays for one. `len(names(c))` is the `at`-axis length. [§8.2 record]

---

## S9 Mutability: Mutable Value Semantics

### S9.1 The model

*Container values copy; `var` marks mutable bindings; `fn` writes only
its locals. Inout borrows and nested-`pn` captures are explicit sharing
boundaries; module-level `var` remains forbidden.* [C4, RG14;
Design_Procedural §4–§5]

- **S9.1.1** `let` is final: nothing reachable through a `let` binding ever
  changes. `let` is the variable of algebra (referential transparency);
  `var` is the primed variable of program logic — every mutation is a total
  function of the old value (`push(b, 2)` ≡ `b′ = b ++ [2]`), which is what
  makes `pn` *locally imperative but observably functional*.
- **S9.1.2** Binding, assignment, and construction copy, observably, for
  every container kind. Implementation is COW; **sharing must be
  unobservable** — a verifiable property, not a convention.
- **S9.1.3v4*** `var` parameters (`pn f(var a: T)`) are explicit inout
  borrows; `fn` has no `var` parameters. Compile checks: arguments must be
  `var`; **exclusivity** (writer-vs-writer only: the same `var` or overlapping
  paths cannot feed two `var` params; plain params snapshot before any
  borrow's mutation begins, so readers need no check); `pn` methods require
  a `var` receiver; `var` parameters are **invariant** (S9.2.1). Nested `pn`
  capture of an enclosing `fn` local is the additional sharing permission
  in S9.1.4v2; it does not authorize arbitrary mutable aliases. Writable
  member/index places, including scalar places, are valid inout arguments:
  replacements and partial writes before an error reach the caller's place,
  while ordinary copies remain snapshots. A system procedure's `var`
  parameter declares a **bound**: the argument's declared type `T` must
  conform to it, and the procedure keeps the value in `T`. This is
  invariance at `T`. [USER 2026-11-03; CW33v2; USER 2026-11-11, Sys_Func
  RF7]
- **S9.1.4v2*** **Capture permissions follow the callable's colour.** An
  `fn` closure captures immutable snapshots: neither rebinding a captured
  name nor writing through it is permitted. A **non-escaping nested `pn`**
  may share live access to the enclosing `fn`'s local `var` bindings,
  including member/index writes; sibling `pn`s share those same bindings.
  A captured `let` or ordinary parameter stays immutable. **A closure that
  can escape the parent `fn` follows the existing rules:** snapshots at
  creation, and no writes to captures. Returning a capture-writing procedure
  is therefore rejected, not converted to a private mutable snapshot.
  Declaring or forming a procedure value does not execute it: the enclosing
  `fn` still cannot call it, directly or indirectly (S12.1.1v3). All captures
  outside this confined parent-fn case retain the snapshot rule. Capture
  permission grants no exception to the call-colour rule. [USER, 2026-11-02;
  Design_Procedural §5.3; D7.2.3]
- **S9.1.5v2** No reference cells; structural `==` is the only value
  equality (`===` compares identity data, S5.1.4v2, and creates no
  reference). The value model is a tree: cycles are unconstructible, so
  `==` is total and no cycle collector is needed; a cross-reference is
  data — an identity or a key resolved through its document, the way a
  foreign key resolves through its table. [OB10]
- **S9.1.6*** Member/index assignment may update or add only a member admitted
  by the container's existing key domain; it never changes the container kind.
  Thus `var a = []; a["str"] = 1` raises under S7.1.3v3 and `a` remains an array
  rather than being promoted to a map or object. Changing kinds requires
  whole-binding replacement with a newly constructed value, for example
  `var a = [1]; a = {value: 1}`. Such reassignment remains subject to the
  binding's declared type; an unannotated `var` may change runtime type under
  S12.2.1. [S8.2.1v4, S9.1.2, C5.3b]

- **S9.1.7v2*** **No module-level mutable binding.** A `var` cannot be
  declared at module scope, and a module-level `let` container cannot be
  written through (S9.1.1). Local mutable roots may belong to an `fn` or
  `pn` activation, a view/template instance, or an object reachable from
  such a root. An `fn` may mutate only variables declared within its own
  invocation, never an enclosing or caller-owned binding; its nested `pn`
  has the separate permission in S9.1.4v2. Merely being in `fn` effect
  context does not create an activation or authorize top-level statements.
  A closure leaving that invocation carries immutable snapshots under
  S9.1.4v2, never a retained mutable root; there is still no global mutable
  state hidden behind a module-held closure. [RG14; Design_Procedural §4–§5]

### S9.2 Covariance, borrows, and views

- **S9.2.1v2** *Covariance where values copy, invariance where they're
  borrowed*: `int[] <: any[]` holds for `is`, reads, value params, and
  assignment (which copies — the covariant-array hole cannot arise); passing
  `var xs: int[]` to `pn f(var a: any[])` is a compile error. A system
  procedure's bound is not covariance: the procedure keeps the value in the
  argument's type, so the hole cannot arise (S9.1.3v4). [C12; Sys_Func RF7]
- **S9.2.2v2*** Read views are first-class values with snapshot semantics (a
  zero-copy slice observably behaves as a copy taken at creation).
  Write-through views are **borrows, never values** — legal only in
  `var`-param position, exclusivity-checked, non-escaping. Creating a
  mutable borrow over shared storage un-shares first. Ordinary numeric-row,
  subview, reshape, transpose and ravel results are snapshot values at every
  value boundary; none grants write-through access. The mutable-view migration
  deferral is lifted. [CW16, CW32v3; USER 2026-11-03]
- **S9.2.3*** Iterating a `var` container walks the entry-time value: the
  loop share-marks at the head, and the first in-body mutation copies — no
  iterator invalidation. The same rule covers pipes over `var` containers.
  [CW §11.6]
- **S9.2.4v2*** A **view-state** `var` may not be passed as a `var` argument
  (no call-site check can see the callee's independent path to the same
  storage). The original ruling also named module-level `var`; that half is
  **vacuous by construction under S9.1.7 / RG14** — Lambda has no global
  mutable state, so no module-level `var` exists to pass. Ruled out by design,
  not left unimplemented. View state remains a real mutable binding outside any
  `pn`, so the rule stands for it alone. [CW §11.4, RG14]

### S9.3 Construction captures values

- **S9.3.1*** Placing a value into a container captures it **by value** at
  every constructor and insertion point — literals, field/index writes,
  `push`/`splice`. After construction, container and source are independent.
  A corollary of "values never alias", and what makes cycles
  unconstructible. Porting hazard (silent): *fill-after-storing* leaves the
  stored copy empty — fill before storing, or read-modify-write. [C4]
- **S9.3.2** **Construction preserves each element's type and precision.**
  An array literal, comprehension, pipe, or other builder stores every element
  exactly as given — it never promotes elements to a common numeric type:
  `[1, 2.5][0]` is `int`, `[1, 2i64][1]` is `i64`, and an `i64` beside a
  `float` keeps every digit, in a 1-D array or as an N-D row. A packed numeric
  representation is chosen only when every element already has one exact type
  (D3.2.2); otherwise the array stays generic. Storing a scalar in a container
  and reading it back keeps its type at every magnitude. A declared `T[]`
  contract still admits elements by S11.4.5. [USER 2026-10-21; Typed_Array §4]

*Replacement idiom for reference sharing — the **handle store**: one container
owns each record, every other reference is a key into it, the store travels as
one `var` parameter. Identity that aliasing supplied implicitly becomes data.
Not a ruling; see [C4.2e](../vibe/Lambda_Semantics_Formal.md) and
[`Lambda_Procedural.md`](Lambda_Procedural.md).*

---

## S10 Operators

### S10.1 Union, pipe, and filter

- **S10.1.1v5*** **`|`, `&` and `!` are the type operators**: type expressions, match or-patterns, string patterns and value expressions alike (types are first-class); `|>` is the pipe. In type patterns and ordinary expressions, left-associative binary operators bind from tightest to loosest in this order: `to`, `&`, `!`, `|`. Inside a string or symbol pattern (S11.1.2v4) `|` is the only binary operator, as alternation, and `!` is prefix-only and complements a set of single characters. Intersecting or excluding patterns is `&` or `!` between whole patterns, `\(A) & \(B)` or `\(A) ! \(B)`. In a value expression a type operand is itself and any other operand reads as its literal type — a scalar as the singleton of its value, a container as the pattern its literal spells in type position (a range as its range type, S11.1.3) — and the result is always a type: `1 | 2` is the type admitting 1 or 2 (an enum), `1 | 1` is a type too, `int | null` is `int?`, and `1 & 2` is the **empty type** `none` (S11.1.7), which admits nothing — distinct from the null type, which admits `null`. A type operation never collapses to a value, so its result has the same meaning wherever it is written: `type t = 1 & 2`, `let v: 1 & 2` and `let x = 1 & 2` denote the same type, and so do `type T = [1, 2] | 3` and `let t = [1, 2] | 3`. **Binary-schema annotation exception (USER, 2026-10-15):** directly after `: binary` or a binary field's complete logical type, a trailing `& {…}` is physical-layout metadata (S11.5.1v2), not a type intersection. It does not change `&` in another type or value expression; `that` remains a predicate. Set algebra on containers is not an operator: it is the functions `unique(a, b, ...)` (≡ `unique(a ++ b ++ ...)`), `intersect(a, b, ...)` (the first operand's items held by every other) and `except(a, b)` (its items not held by the second), in first-operand order without duplicates, membership by `in` (S8.1.1), returning an array (S2.5.7v4) — text keeps its kind (S2.5.8). *Why: union is the concept Lambda needs everywhere; letting a container turn `|` into a merge made one operator mean "either" or "both" by operand kind, which C6 ruled out.* [C6, C6.4; SP17, SP18, SP20]
- **S10.1.2v7*** The pipe is dual-mode on a parse-time syntactic test: a body
  with a **free current-item or key reference** is a mapping pipe. It binds
  `~` per item and `~key` to its key or index. The context roots in S2.4.8
  do not count as either reference. A body without either reference selects whole-value application
  (`data |> sum` ≡ `sum(data)`; extra args append: `data |> take(3)` ≡
  `take(data, 3)`). A non-callable whole-value destination is a type error except for the file sink in S10.1.4v2. On live process stdout the mapping pipe walks lines and yields a stream (S14.3.5). On ordinary values the mapping
  pipe walks what `for … in` walks — an array or list by item, a map by
  value, an element by attribute values then children (S8.1.2v2), text by
  code point (S2.5.8) — and its result is an **array** for every sequence
  source, a list included (S2.5.7v4: `(1, 2, 3) |> ~ * 2` is `[2, 4, 6]`),
  text excepted, which gives its own kind when every result item belongs to
  it (S2.5.8). A non-sequence scalar pipes as one value: `5 |> ~ + 1` is `6`.
  Dual mode belongs to `|>` alone: the filter stage `|:` (S10.1.6v3) shares the
  walk and the kind rule. Its body must refer to the current item or key. [C6]
- **S10.1.3** `~` is lexically scoped to the RHS of its pipe; nested
  constructs shadow, **innermost-wins** — uniformly for pipes, `|:` filters,
  `that` provisos, match arms, and `last` (S7.2.2); reach an outer item via a
  `let`.
- **S10.1.4v2*** In a procedural context, a whole-value pipe from live process stdout to a local file path
  writes the exact stdout bytes to that file. `live |> dest` is equivalent to `output(live, dest)`,
  including its byte-count result, write policy and errors. A path literal and a binding holding that
  path have the same meaning. Other source values and text destinations do not select this sink.
  Append uses explicit `output` with append mode. [C6a; Shell Piping §Writing stdout to a file]
- **S10.1.5v3** **`that` is the single-value proviso.** `x that p` is `x`
  when `p` — with `~` bound to `x` — is truthy, and **`null`** otherwise: a
  failed proviso is absence (S7.1), never an error, so `x that p` composes
  with the whole `?` family (`(x that p) ?? d`, truthiness in `if`) and is
  typed `T?`. The left operand is **one item whatever it is**; a collection
  is not walked — `xs that len(~) > 2` is all of `xs` or `null`. This is the
  same predicate, binding, and word as the type constraint `T that cond`
  (S11), with one difference of channel: the expression *asks* and answers
  with the value or nothing, the type contract *asserts* and fails as a type
  contract does. A bare name in `p` may read a field of `x` (S10.1.7v4). It
  sits at the pipe precedence tier, left-associative, so
  `c |> f that p` applies the proviso to the piped result. Filtering the
  members of a sequence is `|:` (S10.1.6v3): the former filter reading of
  `that` (S10.1.5v2) is superseded, and an old filter site `xs that p` is
  still legal under the new meaning — the fixture sweep converts every one.
  The filter was spelled `where` before `that` (S10.3.1v3). [Expr_Pipe §F.5]
- **S10.1.6v3*** **`|:` is the filter stage of the pipe family.** `c |: p` walks
  live process stdout by line and yields a stream of the survivors (S14.3.5). On ordinary values it walks
  exactly what `c |> body` walks (S10.1.2v7) — an array or list by item, a map
  by value, an element by attribute values then children (S8.1.2v2), text by
  code point (S2.5.8), a non-sequence scalar as one member — binds `~` to the
  member and `~key` to its key or index (S10.1.3), and keeps the members for
  which `p` is truthy. **Its result kind is the pipe's, by reference**, not a
  rule of its own: as S10.1.2v7 and S2.5.7v4 give the mapping pipe, `|:`
  returns an **array** of the survivors for every sequence source — a list
  included, so `(1, 2, 3) |: ~ > 2` is `[3]` and never collapses — `[]` when
  none survive (a map's keys are dropped, SO38); text gives its own kind,
  `""` when empty (S2.5.8); a non-sequence scalar gives itself or `null`. **`|:` is single-mode:** a body with no free
  current-item or key reference (S10.1.2v7) is a compile error — `xs |: is_even` is rejected, the idiom is
  `xs |: is_even(~)` — because `|>` reads a `~`-free body as whole-value
  application (S10.1.2v7) and the two pipes must not read the same text two
  ways; for the same reason its body never reads a bare name as a field
  (S10.1.7v4). Pipe precedence tier, left-associative: `c |: p |> f |: q` chains left
  to right. The spelling is set-builder "such that" (`{x ∈ S | P(x)}`,
  `{x ∈ S : P(x)}`), which it shares with the type-position `that`; the
  arrow is deliberately absent because a filter selects and does not
  transform. Static type: `T[]` for a source of element type `T` (range →
  `int[]`, map or element → `any[]`), text → its kind, scalar → `T?`; sound
  for a list source too, since the result is an array. [Expr_Pipe §F.2–§F.4,
  §F.6]
- **S10.1.7v4*** **A body about one subject may leave `~` implicit; the pipe
  family always spells it.** A body that binds `~` to one subject, its
  current item, may read a field of it by the field's bare name, the OOP
  receiver convention. Such bodies are a method (S8.2.3), an object-level
  `that` constraint and a type constraint `T that cond` in any position
  (S11), the `that` proviso (S10.1.5v3), and a `match` arm (S11.2.1).
  Unfiltered/filtered handlers and `or^` bodies bind `^` only and retain
  their enclosing `~` context (S7.6.1v9, S7.6.8–S7.6.9). In `or^`, `^`
  can be an error or an ordinary falsy value. No handler success-arm context
  exists. [TE-16.2–TE-16.4]

  So `user that age >= 18` and `match user { case map: age >= 18 }` both
  read `~.age`, and `~` may still be spelled. The current item is scoped to
  its body: a nested body binds its own, spelled or implicit, and when it
  ends the outer binding is back. In
  `order that (match kind { case map: total }) + total == 9`, the first
  `total` is `kind`'s and the second is the order's.

  Declared fields (a method, an object constraint) are names of the body's
  scope and shadow outer bindings. Elsewhere the current item has no
  declared shape, so a bare name is the member `~.name` (S12.3.3v2) only
  when no binding claims it: not a scope name, an `import math` constant, or
  a module or namespace prefix (`m.sqrt(x)`). An implicit read is a read
  only. It never supplies a callee — `xs that len(~) > 2` calls `len`, not
  `~.len` — and never a write target: `x = 1` in an arm assigns the
  variable `x` or fails, and never stores into the matched value.

  A pipe-family body (`|>`, `|:`) reads bare names as ordinary names, even
  nested in one of these bodies. `|>` tells mapping from application by the
  free `~` its text spells (S10.1.2v7), and `|:` must read that text the
  same way (S10.1.6v3). A field supplied behind the text would also let a
  misspelled `xs |: is_evne` pass E238 as a silent `[]`. For the same
  reason, a `~` that a nested body binds, spelled or implicit, is never free
  in an enclosing pipe body (S10.1.3): `xs |> match (1) { case int: ~ * 10 }`
  is whole-value application, not a mapping. [Expr_Pipe §F.7]

### S10.2 Vectorization

- **S10.2.1** Arithmetic `+ - * /` is vectorized (element-wise with
  broadcasting) — vector arithmetic is mathematics. Kind follows the operator
  rule of S2.5.7v4: a scalar operand leaves the kind alone (`(1, 2, 3) + 1`
  is `(2, 3, 4)`), an array or range operand gives an array
  (`(1, 2, 3) + [1, 2, 3]` is `[2, 4, 6]`). [C10]
- **S10.2.2v2*** Bare comparisons `< <= > >=` are **scalar-only**, never
  element-wise (a mask is a container, containers are truthy — exhibit in
  the C10 record). Element-wise
  comparison has its own keyword operators **`eq ne lt le gt ge`**, yielding
  bool masks on success; nan lanes compare false. Error operands or visited
  error lanes must preserve comparison failure, never become successful
  Boolean answers; the whole-result versus per-lane error shape is SO50.
  Bare `==` uses deep scalar equality under S5.1. [C10, C8.8]
- **S10.2.3** Mask consumption is explicit and non-magical: `sum(mask)`
  counts true lanes; `a[mask]` is boolean indexing. `and`/`or` remain scalar
  short-circuit operators, never mask combinators. Condition-position lints
  protect the truthiness boundary (suggest `any`/`all`/`len`). [C10]
- **S10.2.4** Element-wise arithmetic promotes exactly as scalar arithmetic
  does: each result element has the type the scalar operation gives its pair
  of elements (S4.4–S4.5), so `[1, 2.5] + 1` is `[2, 3.5]` holding an `int`
  and a `float`, `i16[] * i16[]` stays `i16` and wraps, and `int[] / int[]` is
  `float[]`. Arrays add no promotion rules of their own. Reductions widen
  instead, as NumPy, Julia and R do: `sum`, `prod`, `cumsum` and `cumprod`
  accumulate a narrow sized integer lane (`i8`…`u32`) in `int` and an
  `i64`/`u64` lane in itself, whole-array or along an axis, so
  `sum([200u8, 100u8])` is `300`; `avg`, `mean`, `variance` and `deviation`
  accumulate every bounded number in `float`, so `avg([200u8, 100u8])` is
  `150.0`; `min` and `max` keep the lane. `dot` and `matmul` follow NumPy
  instead: each product and sum is element arithmetic in the operands' common
  lane, so `math.dot([200u8, 1u8], [2u8, 1u8])` wraps to `145u8`.
  [USER 2026-10-21; Typed_Array §7.2, §7.6]

### S10.3 Keyword operators

- **S10.3.1v3** `and or not is in to div that at eq ne lt le gt ge` — Lambda is
  a keyword-operator language; new operators prefer words over sigils. `where`
  is **not** among them: binary `where` was retired as the filter spelling
  (first for `that`, S10.1.5v2; the filter is now `|:`, S10.1.6v3, and `that`
  is the proviso, S10.1.5v3), and `where` survives only as a `for`-header
  clause word. A `where` in infix position is the retired spelling and is a
  compile error naming `|:`, never a silent reinterpretation. [Grammar_Reduce2
  appendix; Expr_Pipe §F.3]

### S10.4 Parent navigation

- **S10.4.1*** Postfix `.~~` is the parent-navigation step at the ordinary
  member/index precedence tier; it chains left-to-right (`value.~~.~~.name`).
  A value domain or active traversal context supplies the parent relation;
  absence of one yields `null` and chains by S7.1.1v3. Path values use S2.4.2v5.
  A field named `.parent` remains an ordinary member, not a syntactic alias.
  [PTH3, PTH5, PTH9]
- **S10.4.2*** Bare `~~` is exactly `~.~~`: it is valid exactly where `~` is
  bound, selects the innermost current-value context, and counts as a free
  `~` for the S10.1.2v7 mapping-pipe test. Thus `~~.~~.a` means
  `~.~~.~~.a`; it never denotes a relative path, whose form starts with `\.`.
  [S10.1.2v7,
  S10.1.3, PTH6]
- **S10.4.3v2*** Contextual parent navigation is occurrence-based and
  carries lineage in the evaluation context as a navigation path, cursor, or
  zipper. It never adds parent pointers to Lambda containers or document
  values; node identity (S5.1.4v2) is data a document assigns, not lineage,
  and a document resolves a node's parent from it. [S1.4, S1.6, S9.1, S9.3,
  PTH10, OB10]

### S10.5 Root navigation

- **S10.5.1*** `/` is the one root-selection operation. Initial `/` selects
  the logical root of the implicit resolution universe; postfix `./` selects
  the root of its explicit base. The postfix form has ordinary member/index
  precedence and chains left-to-right (`value./.name`, `value.~~./.name`).
  [S1.7, PTH25–PTH26]
- **S10.5.2*** For a path, `./` selects its logical or provider/authority
  anchor. For a traversal occurrence it selects the outermost occurrence from
  the active navigation path/zipper; a declared root-aware model supplies its
  own root; a standalone hierarchical value is its own root. Absence of a root
  relation yields `null` and chains by S7.1.1v3. [PTH26–PTH28]
- **S10.5.3v2*** Dynamic root navigation is occurrence-based. Its lineage
  lives in the evaluation context as a navigation path, cursor, or zipper; it
  never adds root/parent pointers to Lambda values, and node identity
  (S5.1.4v2) is not lineage. [S1.4, S1.6, S9.1, S9.3, PTH29, OB10]

### S10.6 Concatenation

- **S10.6.1v3*** **A path right operand selects address composition.**
  The left operand must be a path and the suffix must be relative.
  `\.a ++ \.b` yields `\.a.b` by S2.4.2v6. A concrete value on the
  left is a type error, including when another arm would render text,
  append a scalar or apply the null identity. For other operands, sequence
  `++` sequence concatenates, the kind following S2.5.7v4's operator rule: `(1, 2) ++ (3, 4)`
  is a list; any array or range operand gives an array. Sequence `++` scalar
  appends the scalar as one item and scalar `++` sequence prepends it:
  `[1, 2] ++ 3` is `[1, 2, 3]`, `(1, 2) ++ 3` is `(1, 2, 3)`, `3 ++ [1, 2]`
  is `[3, 1, 2]`; strings, symbols, and binaries are scalars here
  (`[1] ++ "ab"` is `[1, "ab"]`). Scalar `++` scalar is text concatenation:
  two values of one text kind keep it (`"a" ++ "b"` is `"ab"`, `'a' ++ 'b'`
  is `'ab'`, binary `++` binary is a binary); otherwise both render as text
  and the result is a string (`1 ++ 2` is `"12"`). `null` is `()` and so the
  identity: `x ++ null` and `null ++ x` are `x`. Map `++` map is a shallow
  merge, equivalent to `{*: m1, *: m2}` (S12.3.5v2). Keys retain their first
  insertion position, new right-hand keys append in source order, and later
  values override earlier values. The operands retain their values (S9.1.2).
  Maps and elements are not sequence operands. [Design_Syntax §7.27, §7.34]

---

## S11 Types and Patterns

### S11.1 Types compose like values

- **S11.1.1v3*** A bracket type is a structural pattern whose positions mix
  values, types, and occurrence runs freely: `[1, int, "str"]`,
  `[1, int*, 2]`; `[int]` is **exactly one int** (TypeScript's reading —
  forced by compositionality at n = 1) and enforced with a teaching message.
  `T[]` is the homogeneous-array contract — every logical element satisfies
  `T`, at any length, lists included since a list is an array (S2.5.1v2) —
  and `T[n]` is `T[]` with a fixed length, so `(1, 2) is int[2]`; repeated
  postfixes preserve rank (`T[][]` means an array of `T[]`, not a flattened
  leaf array; `int[2][3]` is three arrays of two). Counts on a *run* are the
  occurrence family (S11.1.6v2): a counted array is spelled `[T{n,m}]`, never
  `T[n,m]`. A lint applies to bare `[T]` in annotation position only. [C7]
- **S11.1.2v4** **String and symbol structural patterns share the delimiter
  `\( ... )`; quotes and named patterns determine one domain per island.**
  Double quotes select strings, single quotes select symbols; named patterns
  preserve their domain. Conflicting domains are a compile error, even across
  alternatives; a mixed-domain union is written between whole islands.
  `\symbol(...)` is retired. **Only inside an island**, quoted `\d`, `\w`,
  `\s`, `\a` denote the digit, word, whitespace and alphabetic classes;
  ordinary escapes retain their literal meaning, and `\\d` is literal
  backslash-plus-d. Bare `d`, `w`, `s`, `a` are ordinary pattern references.
  Operators stay outside quotes: `"\d+"` is a digit then a literal plus;
  `"\d"+` repeats a digit. One quoted fragment is one repetition operand,
  so `\("a\s"*)` repeats the whole letter-plus-whitespace fragment.
  Bare `.` and `...` inherit the island's domain. **An island with no
  domain-bearing literal or named pattern is a compile error**: `\(.)`,
  `\(...)` and grouped or repeated wildcard-only variants are rejected,
  never defaulted to strings or made dual-domain. `"."` and `"..."` remain
  literal punctuation. Matching checks the domain before content.
  Whitespace concatenates within one text value; occurrence outside the
  island still counts separate values (S11.1.6v3). **Binding order, tightest
  first: atom (a range is one), prefix `!`, suffix, concatenation, `|`.**
  Grouping, `to` and the occurrence spellings `? + * {n} {n+} {n,m}` remain;
  `\(!"\d"+)` is `(!"\d")+`, and `\("a" | "b" "c")` matches a or bc.
  **`|` is the only binary operator inside an island. Prefix `!` complements
  a single-character set in that island's domain.** Its operand is a class,
  range, one-character literal, or a union, group, negation or named pattern
  built only from these; any other operand is a compile error.
  `\("\w" !"\d")` is a word character followed by a non-digit. Binary `!`
  and `&` remain outside islands, combining whole-pattern full matches:
  `\(A) ! \(B)`, `\(A) & \(B)`, `!\(P)` (S10.1.1v5).
  A literal-only island is representationally identical to its same-domain
  ordinary literal union. There is no implicit cross-domain reuse of named
  patterns. *Why: the delimiter distinguishes text repetition from value
  runs; quotes make string and symbol syntax symmetric without changing
  literal letters into classes or guessing a wildcard-only domain.*
  [S10.1.1v5, S11.1.6v3, D4.1.1, D4.1.2; SP17–SP20, SP24]
- **S11.1.3** A range type `X to Y` denotes inclusive membership in the
  consecutive values between its bounds. Integer ranges admit exact integer
  values; string ranges require single Unicode-codepoint strings and admit
  only single-codepoint strings in the inclusive codepoint interval. Range
  bounds of mixed domains or strings containing more than one codepoint are
  errors, not coercions. The same membership rule applies in annotations,
  match arms, and value expressions; indexing or iteration materializes each
  character-range member as a one-codepoint string. [S7.1.1v3, S11.2.1]
- **S11.1.4v2** The binary type relation is spelled `<:`. Its operands are
  type values and it returns `bool`: `A <: B` holds exactly when every value
  admitted by `A` is admitted by `B`. It is neither value membership (`is`)
  nor magnitude comparison (`<`); non-type operands are a type error. The
  relation is the conversion-free static subtype relation, not declared
  boundary compatibility: a boundary may convert a value, but conversion
  never makes a type's value set a subtype. It includes structural and
  nominal-base admission. Function-type variance is pending; until ruled,
  function-type operands are rejected. [S1.7, S6.1.1, S11.3.1v2, D4.2.1,
  D4.2.2]
- **S11.1.5v4*** **Three function types: `fn`, `pn`, and their union
  `function`.** `fn` and `pn` value types are disjoint. `function` is the
  base type of both. `is fn` and `is pn` test callable value colour
  (S12.1.4v7). A `pn (...)` contract also checks a written effect bound
  (S12.1.6v3). `function` or `function (...)` admits either colour. Since `fn` and `pn`
  are strictly narrower than `function`, a binder over a function value
  (S11.4.8v2) selects a coloured type, and the join of `fn` with `pn` is
  `function`. **A function type's signature always spells its parameter
  list**, empty or not: `fn () int`, `fn (x: int) int` — the shorthand
  `fn int` is retired. The return type is **optional**: `fn ()` and
  `fn (x: int)` constrain the parameters and leave the return `any`. When
  present, the return type starts on the line of the signature's `)`
  (S16.2.3v3), and it may itself be a signature:
  `fn (x: int) fn (y: int) int`. The `<:` relation over function-type
  operands stays pending under S11.1.4v2. A procedure type with an explicit
  result has the spelling `pn (params) -> Result @ effects` (S12.1.6v3).
  Its effect clause is optional. Existing arrowless signatures remain valid. Its error contract follows S7.4.2v4. [C20-1, C20.2; signature:
  USER 2026-09-24]
- **S11.1.6v3** **Two type families, split by concept: a run and an array.**
  The *occurrence* family — `T?`, `T*`, `T+`, `T{n,m}` (`T{n}` exactly,
  `T{n+}` at least) — describes a run of `T`s, which is
  what a list is; the *array* family — `T[]`, `T[n]`, `T[n][m]` — describes
  an array. In a **sequence-pattern slot** (inside `[…]`, `(…)`, a
  `\(…)` island, or an element pattern's content section) an occurrence is a run of the sequence's items and zero
  items is **void**: `[1, int*, 2]` matches `[1, 2]` and `[1, 5, 6, 2]`,
  never `[1, null, 2]` and never `[1, [5, 6], 2]` — an array item is one
  item, where a list would have spliced. As a **boundary type** (a binding,
  parameter, return, field, `is`, or `match` arm) an occurrence admits
  exactly the values a run *is* (S2.5.5v2): `null` for zero, a bare `T` for
  one, and a sequence of two or more `T` — a list, or its stored array image
  (S2.5.6) — for more. Hence `T?` ≡ `T | null`, the nullable type; `T*` ≡
  `T{0+}` ≡ `null | T | (T, T, …) | [T, T, …]`; `T+` ≡ `T{1+}`; and
  `{f: int*}` admits `{f: null}`, `{f: 5}`, `{f: [5, 6]}` but not `{f: [5]}`
  or `{f: []}` — those are arrays, `int[]`. The families coincide at two or
  more items and differ only where no list exists: `int{2}` and `int[2]`
  admit the same values, `int{1}` is a bare `int` while `int[1]` is `[int]`,
  `int{0}` is `null` while `int[0]` is `[]`; `T*` and `T[]` are incomparable.
  A parenthesized type list `(P, Q)` is a list pattern and collapses like a
  list (`(int)` ≡ `int`, `()` ≡ `null`); standalone it admits the list or its
  array image. Neither family changes a value's kind at a boundary: a list
  admitted by `int[]` or `int*` stays a list. The spellings `T[n+]` and
  `T[n, m]` are retired, and so is regex's open count `T{n,}` — the open bound
  is `T{n+}`, echoing the bare `+` that means one or more. Each retired
  spelling is rejected with a diagnostic naming its replacement rather than
  reading as a different type. **Element content is a sequence-pattern slot** (ruled 2026-09-25): an element pattern's content section — `<tag c, d>`, or `<tag attrs, c, d>` after the S16.9.3 boundary comma — matches the element's normalized content (S2.6) as `[c, d]` matches an array — item by item, runs included, and the whole content — so `<ul <li>*>` admits any number of `li` children and nothing else, and open content is spelled with a trailing `any*`. A pattern without a content section (`<div>`, `<div a: int>`) leaves content unconstrained; the spelling of *must be empty* is SO46. [Type_Pattern §1.3, Design_Syntax §7.28, Shape_Transitions §7]
- **S11.1.7*** **`none` is the empty type** — the bottom of the type lattice, as `any` is its top. It admits no value, `null` and errors included (the null type admits `null`; `none` admits nothing), so `none <: T` holds for every `T` and `T <: none` only when `T` is `none` (S11.1.4v2). A type operation (S10.1.1v5) **reduces** to `none` when its literal operands decide that nothing is admitted — scalar literals, and containers as the pattern their literal spells: `1 & 2`, `(1 | 2) ! (1 | 2)`, `int & "a"`, `null & int`, `[1] & [2]`, `{a: 1} & {a: 2}` — and `none` is the identity of `|` and `!` and absorbs `&`: `T | none` and `T ! none` are `T`, while `T & none` and `none ! T` are `none`. The reduction holds in value and type context alike (`type E = 1 & 2` names `none`), and a reduced form *is* its result: it prints as it, and under S5.5.2 `(3 & 4) == (1 & 2)` and `(int | none) == int`. *Informative:* the implementation reduces only what literal operands decide, so an operation that admits nothing for another reason, such as `int & string`, is left as written (Appendix A); a good implementation should detect one and warn, or reject it. As a declared type `none` is a contract no value passes (S11.4.1v5), with no rule of its own: a known source is a compile error (`let x: none = 5`, `fn f() none => 5`), and an unknown one fails the way its position fails for any type — a failed return is the call's error value, a failed declaration or argument stops. A function that only raises can declare `error`, or an admitted error type `E`; `none | E` reduces to `E`. `none` is a base-type word (S16.10.1v2). *Why: the empty type needed a spelling distinct from the null type. `none` pairs with `any`, names what it admits, and implies no exception — a failed Lambda contract is an error value, not a throw.* [C6.5]

### S11.2 Match

- **S11.2.1** `match` is a **type match**: arms are type expressions tried in
  order, first match wins, no fall-through; literal arms are singleton types
  dispatched by `==`; type arms dispatch via `is`; constrained arms add a
  predicate (`case int that (~ > 0):`). `~` is the matched value in every
  arm body, narrowed to the matched type, and a bare field name there reads
  `~.name` (S10.1.7v4) — no destructuring sub-language.
  The scrutinee evaluates exactly once; `default` must be last.* [C8.5c, Match]
- **S11.2.2** Poison is unequal, not untypeable: `case float:` catches nan,
  `case error:` catches errors; errors reach `default` only when no `error`
  arm exists. The `type(x)` trap: `match type(err) { case error: }` falls to
  `default` — a type value matches only `case type:`; *`match x` already is
  Lambda's typeof-switch.* [C8.5c]
- **S11.2.3*** Exhaustiveness is compiler-checked: unions need every
  constituent, `bool` both arms, `T?` needs `T` and `null`; open scrutinee
  types require `default`. Statement arms yield `null` in expression
  context. [Match]

### S11.3 Structural `is`, nominal objects

- **S11.3.1v2** `is` is structural for maps/arrays/elements (extra fields
  permitted; key lookup by name) and nominal for object types: `A is T` for a
  nominal `T` holds when A's nominal record is T's or derives from it, and
  `A is object` holds when A carries any nominal record. The two axes are
  independent — a nominal map satisfies both `is map` and `is object`
  (S2.1.1v4). `is` is type-directional: `3.0 is int` is false even though a deferred `int`
  boundary admits `3.0` (S11.4.5) — membership asks what a value *is*; the
  boundary asks what it may *satisfy*. [C7, TE-6, OB13]

### S11.4 Declared types are contracts

Full record: [`Lambda_Design_Type_Enforcement.md`](../vibe/Lambda_Design_Type_Enforcement.md) (TE-1–TE-20).

- **S11.4.1v5*** An annotation is a strict **admission contract**, not a hint.
  **Three outcomes, never a fourth**: statically proven, statically
  rejected, or a deferred runtime check whose failure produces a rich error
  (boundary, expected type, actual value, location) — never null, never a
  wrong value, never silence. A deferred initializer or whole-variable
  reassignment binds the check's outcome and continues; its effective type
  preserves the possible error separately from the declared target
  (S7.7.2v2, S7.7.4v2, SI14v3). The rejected value is never admitted as that
  target. Whole-variable reassignment replaces the old value with that outcome;
  element/field stores retain their separate contract. A `T[]` boundary
  validates/adopts every logical element before publishing its
  representation, and a typed array mutation validates its new element before
  changing the owner. An annotation may drive representation only if its
  boundary is enforced. An implementation may reuse an admitted array's
  representation proof only while the actual carrier matches that proof;
  otherwise it re-admits before optimized access. This internal choice never
  changes the contract, values, or failure behavior. [S7.7.2, S7.10.6,
  D4.3.3, TE-1, TE-2, TE-4, TE-9]
- **S11.4.2v3*** Signatures spell both failure dimensions: plain successful
  `T` excludes null and error; absence is `T?`, ordinary failure is `T^` or
  equivalent `T | error`, and particular errors use ordinary unions such as
  `T | E` (S7.4.2v4). **Declared returns enforce admission of every ordinary
  outcome**, including builtin and validation errors, whether raised or
  returned. No ordinary errors outside the declared union are implicit:
  handle, convert, or disclose them. A known incompatible error-possible
  return is a compile error. An unannotated `fn` retains its implicit
  `(any \ error, …) -> any \ error` contract and is enforced identically;
  no inferred fallible-return policy is introduced. Caller acknowledgement
  remains uniform. [TE-5, TE-13.2–TE-13.3]
- **S11.4.3** `any` is the top type and includes error; **`any \ error` is
  the non-error top and the unwritten default of the untyped world**
  (untyped params, dynamic reads, unannotated returns). Explicit `any` is
  the opt-in to carry errors. An error argument reaching an `any \ error`
  parameter never enters the function — the call's result is that error.*
  [TE-5]
- **S11.4.4** *When the user is explicit, we check explicitly*: an explicitly
  declared error possibility cannot enter a plain-`T` position without
  visible discharge (`let x: int = a()` where `a : int | error` is a compile
  error; the idioms are `or`, `^ { }`, `^`, or the union binding). Only
  implicitly open values cross as deferred checks. [TE-13]
- **S11.4.5*** Deferred numeric admission is **value-aware**: an
  exactly-embedding value passes and is re-represented (`float 3.0` →
  `int 3`); an inexact one fails with the rich error. Poison follows domain
  membership (S4.2.4). Static positions reject the whole class
  (`let x: int = 3.0` is a compile error). [TE-5, TE-6]
- **S11.4.6v4*** User-defined types are enforced by the validator: deep, on
  first crossing, yielding an admitted value or a rich error with a validator
  path. Initializers and whole-variable reassignments retain that outcome
  under S7.7.2v2/S7.7.4v2; a rejected argument does not enter the callee (S7.7.3).
  **An error union preserves normal admission:** for `T | E`, non-error
  values undergo the same admission as T, including numeric conversion,
  array certification and named-record reification. An admitted error is
  retained unchanged; its alternative does not select a weaker normal check.
  Thus `let x: float^ = 7` admits `7.0`, just as `float` does. This does not
  change selection among multiple normal alternatives within T.
  Named map types are **open** — extra fields pass. Constrained types
  (`T that …`) enforce the base only, for now. [TE-10; v4 TE-13.4, 2026-11-03, user]
- **S11.4.7v3*** Validation and discharge follow §S7.7–S7.8: deferred
  initializer and whole-variable reassignment checks produce bound outcomes
  without implicit block exit; containers retain destination-contract admission; `^ { }` handles an
  error value and postfix `^` explicitly propagates it. [TE-18.1–TE-18.2]
- **S11.4.8v2** A function signature may establish a **type binder** with an
  explicit `T: type` parameter, a parameter-contract site `B as T`, or the
  non-optional parameter shorthand `x: as T`, which elaborates exactly to
  `x: any ! error as T`. The shorthand is admitted only immediately after a
  parameter's `:`; it is not a general leading type expression. The bound
  name scopes over later parameter annotations, the return annotation, and
  the function body; reading it in the body yields its selected first-class
  type value. At each invocation the binder site admits its value against `B`
  before selecting its narrowest type (S4.2.2); a later `T` contract admits
  against that selection. Repeated `as T` sites in one signature join their
  selections through the promotion/nominal-base relation and never fabricate
  a union; incompatible bounds or no join are errors. A nested site binds the
  encountered subvalue, and an empty container falls back to its declared
  bound. Binders are valid only in `fn`/`pn` parameter contracts: a return
  contract may *refer* to an established `T`, but may not introduce one.
  These rules are identical at every execution tier. [TG2–TG7, TG9, TG13v2,
  TG15–TG18, D4.1.4]
- **S11.4.9** A system-function registry row may declare a **type relation**
  from one call argument to its success result. The relation is instantiated
  from the argument's inferred type and may preserve it, select its element
  type, or construct an array over it. Source notation such as
  `fn fill(n: int, value: as T) T[]` describes that relation, but does **not**
  create an invocation binder, a body-scoped `T`, a runtime check, or a
  specialization key: system functions have one native implementation.
  Unknown inputs retain the row's open fallback; transforms may preserve only
  the source families their runtime implementation actually preserves (for
  example, range transforms materialize arrays). Error behavior remains the
  row's independently declared effect. The relation can improve static
  inference but cannot affect an accepted program's evaluation. [S11.4.8v2,
  SI3v2, S17.2.1, D4.3.4]
- **S11.4.10*** **Verified at the crossing, valid while unchanged.** A
  declared type — on `let`/`var`, a parameter, a return, or a nominal binding
  of an element — is verified when the value crosses it, and the verification
  remains valid as long as the data is not changed. Under a nominal contract a
  required field is a required field: it is always present in an admitted
  value, while the container stays open beyond the declared prefix (S11.4.6).
  Structural composition is free — `<elmt …>` may carry any attributes and
  content, including errors (S7.8) — and only the nominal binding verifies.
  A value that does not fulfil its nominal binding **surfaces as an error
  value at the binding site** (the ordinary-error model of S11.4.2v3); the binding is not
  established. Host-built values are outside this rule until they cross a
  boundary that admits them. [TE-19, D4.2.6; 2026-09-17, user]
- **S11.4.11** **A `that` predicate is an `fn` body over the scope it is
  written in.** Wherever a constraint appears — a `type` declaration, an
  inline type, a field or object-level constraint, a match arm, inside a `pn`
  included — it is `fn` context (S12.1.1v2), because `is` runs it for any
  caller: a statically known `pn` callee is E224, and a callee known only at
  run time is colour-checked there. Its bare names resolve where it is written
  (S10.1.7v4), wherever the type is named: an imported type's predicate reads
  its own module, and a local type named in a nested closure reads what that
  closure captured. Every tier evaluates the whole body, with no step budget
  (S1.6) — no tier answers for a body it declined to evaluate. A falsy or
  error answer fails the test. The proviso `x that p` evaluates the same body
  the same way, in its own enclosing context (S10.1.5v3). [TE-20; 2026-09-26,
  user]
- **S11.4.12v2*** **A type name binds for its whole scope and never reads as `any`.** At a module's top level every type declaration — an alias `type T = …`, an object type `type T { … }`, a binary layout, a named string or symbol pattern, and a `grammar` — binds its name before any type expression in the module resolves, as top-level `fn`/`pn` do. A type may name itself, a type declared later, or a type that names it back: `type A = {b: B?}` before `type B = {a: A?}` is one pair of mutually recursive contracts. A type declared in a block binds from its declaration to the end of the block, its own body included, as a block-local function does. The names a `that` predicate reads are values and keep value scoping (S11.4.11). Every reference cycle among types passes through a structural position — a map field, an element attribute or content slot, an array or list item, or a `that` predicate body — so that each step consumes one level of the value. A cycle made only of aliases and type operators (`|`, `&`, `!`, occurrences, `?`) is E240, as is any cycle among string or symbol patterns, which no regular pattern can express, and a binary-layout cycle not broken by a native pointer field (S11.5.4). **E240 rejects compilation in every mode, including `--static-warning`: an invalid cycle has no executable type interpretation.** A type name that resolves to no declaration, import or base type is E204 under the strictness policy of SI3v2, never `any`. *Why: a declared type is a contract (S11.4.1v5). A name that silently reads as `any` voids that contract with only a log warning, so a schema written root-first — the usual schema style — checked nothing below its first forward reference.* [TE-23; S11.4.1v5, S11.4.6, S12.3.7; 2026-10-21, user]

---

### S11.5 Physical binary schemas

- **S11.5.1v2*** `type A : binary & {…} { field: T & {…}, … }`
  declares a physical binary layout. The optional trailing `&` maps directly
  at these declaration slots are layout metadata, a scoped exception to
  S10.1.1v5. Inside another type expression `&` remains intersection, and
  `that` remains a predicate rather than metadata. Fields expose logical
  values as element attributes;
  offsets, endianness and indirection describe their physical storage.
  Fixed-width scalars and nested schemas have explicit byte extents.
  A nested schema inherits its enclosing byte order unless it declares one;
  an unspecified root uses native byte order.
  [Binary_Schema §10]
- **S11.5.2*** `binary_decode(bytes, A)` returns a lazy, read-only element
  backed by its byte source and schema. Root truncation rejects decoding;
  an invalid field access returns an error. A decoded record retains its
  schema declaration, which `record is A` recognizes; an alias preserves
  that declaration. Native-bound schemas cannot decode arbitrary bytes.
  [Binary_Schema §10]
- **S11.5.3v3*** A native schema names a host binding. A versioned host binding
  requires an exactly matching `version` metadata value before admission. A field `T? &
  {pointer: 'native'}` exposes null or a lazy `T` value; a null nonnullable
  reference fails. Native reference fields need no script-visible pointer
  type or dereference operator. Native projections are read-only and access
  after owner invalidation fails. The host provides the frozen lifetime
  required for pure callbacks. [D9.5.1, Binary_Schema §10]
- **S11.5.4** A native pointer field `T[n] & {pointer: 'native'}` exposes a
  lazy read-only array of contiguous fixed-width scalars or native records.
  `n` is a nonnegative integer literal or an admitted integer count field;
  the count field may follow the pointer field. The host supplies a checked
  capacity and compiler-derived stride. Negative counts, overflowing extents,
  counts beyond capacity and null with positive count fail before access.
  Null with zero count is an empty array, or `null` for `T[n]?`; a nonnull
  pointer with zero count is empty in either case (USER, 2026-10-15).
  `binary[n]` exposes an owned byte copy, whose lifetime is independent of
  the native allocation after the read. Native arrays and record subviews
  retain the owner's invalidation control; their structural reads cannot
  turn invalidation into missing fields or an empty collection.
  [D4.4.2, Binary_Schema §11]
- **S11.5.5** `binary_decode_at(bytes, A, offset)` decodes a buffer record
  at a nonnegative integer byte offset in the supplied view. Offset zero
  has the semantics of S11.5.2. An inline `T[n]` exposes a read-only array
  of fixed-width scalars or fixed-size records. A literal count gives a
  fixed extent. An earlier integer field can size the last field after the
  fixed prefix of a top-level record. Negative counts, overflow and
  truncation fail at decode. An empty array has length zero. `binary[n]`
  exposes immutable bytes, with zero bytes represented by null (S2.2.2v2).
  All subviews retain the source and inherit byte order under S11.5.1v2.
  [D4.4.3, Binary_Schema §12]
- **S11.5.6** `binary_encode(value, A)` writes an immutable binary from a
  map, a childless element or a decoded buffer record of schema A. Fields
  follow the declared order, offsets, byte order and counts. Gaps are zero.
  Reject overlapping fields, extra data, missing required fields, invalid
  lengths, inexact integer conversion and range overflow. Booleans use
  one byte, 0 or 1. Floating fields preserve signed zero and infinities
  and encode NaN as a canonical quiet NaN. A scalar or fixed byte field
  with `const` can be omitted on output. A supplied or decoded value must
  match the constant. An integer with `derive:'items'` can be omitted
  when it counts the trailing `items` field. A supplied count must match.
  `binary_size(value, A)` checks the same record and returns its extent.
  `binary_bytes(view)` returns the original record extent including gaps
  without forcing lazy scalar reads. These calls exclude native storage.
  Zero output bytes give null. [S2.2.2v2, S11.5.5, D4.4.4]
- **S11.5.7** `binary_assemble(parts)` places uniquely named record and
  byte parts in array order. Each start aligns to a positive power of two
  with zero padding. The default alignment is one. A fixed-width integer
  can reference a named part's absolute byte offset or stored byte length
  excluding alignment padding. References cannot determine an extent.
  Unknown targets, duplicate names, overflow and invalid parts fail the
  whole operation. An empty output gives null. [S11.5.6, D4.4.4]
- **S11.5.8** `binary_encode(value, grammar)` accepts an eligible byte
  grammar or one of its syntax rules. Emit literals and labeled captures
  in rule order. A choice must have one selected label. Repetition follows
  capture order and the grammar bounds. Parsing the emitted bytes at the
  same rule must reproduce the selected captures and any supplied literal
  content. Unsupported productions, ambiguous choices, unconsumed data
  and changed token boundaries fail. Empty output gives null.
  [S2.2.2v2, D4.4.4, Grammar_Parser GM14]

---

## S12 Functions, Effects, Resources

### S12.1 Purity and effect bounds

- **S12.1.1v5*** `fn` is pure and deterministic under any schedule. A
  `pn` may perform effects within its bound (S12.1.6v3). An `fn` can never
  call a `pn`. It can call a `function` only at a pure instantiation
  (S12.1.4v7). Check known callees statically and dynamic ones before dispatch.
  A script's top level defaults to `fn` context. The top-level
  `function() { ... }` block admits ambient randomness, clock reads and
  printing (S16.7.7v2). Unrestricted procedural code belongs in `main()`.
  Element construction evaluates attributes and content in **`fn` context**,
  including a literal inside a `pn`. A procedure call therefore cannot be
  nested directly in `<elmt ...>`; execute it in a preceding procedural
  statement and use its bound result in the element (USER, 2026-10-15).
  The run-time check is confined to the calls that need it — never the
  statically resolved ones. Accepted price: no reified effects — a `pn` call
  executes; there is no held, unexecuted effect value. [Features §3.6, C20.7]
- **S12.1.2v3*** **Local imperative control is admitted in `fn` and `pn`.**
  Braced callable bodies admit `var`, local assignment, `while`, `break`,
  `continue`, and `return`. An `fn` writes only its own local `var`s
  (S9.1.7v2), and still cannot call `pn` (S12.1.1v3). Statements execute
  sequentially. `break`/`continue` target the innermost eligible loop in
  the same callable; `while` is eligible in either colour, and existing
  procedural `for` loops remain eligible. Comprehension extensions are
  SO51, not implied by admitting the keywords.
  **Normal completion keeps the existing result convention:** functional
  collection is S2.5.3v3; procedural sequencing retains the most recent
  normal result, including `null`, and no-result statements leave it
  unchanged (S2.5.4v3). Thus `pn f() { 1; null }` returns `null`, while
  `pn f() { 1; let x = 2 }` returns `1`. A handler contributes its normal
  result (S7.6.1v9). `return e` exits the nearest enclosing callable with
  `e`, including from a loop or handler, discarding prior body results;
  the ordinary function-result conversion and type contract still apply
  (S2.5.7v4, S11.4.1v5). Bare `return` returns `null`. No control transfer
  crosses a nested callable boundary. [USER, 2026-11-02;
  Design_Procedural §2, §6; TE-16.1]
- **S12.1.3v6*** **A `view` or `edit` template may have a `function` body.**
  Write `function() { ... }` after the template signature and optional
  state clause. This body admits ambient randomness, clock reads and
  printing (S12.1.4v7). Its bindings are local to the block. Event handlers
  run with access to template state and the matched model. Each executed
  generative call takes a fresh sample or emits its output once, including on
  re-render. The body may also read a URL
  through cached `input` (S7.4.5v4). It may reuse a valid entry or acquire
  the resource on a miss, subject to host policy (D11.1.2). Direct `fetch`
  requires procedural context. A skipped body or branch performs no calls.
  These operations are passive. They neither subscribe the template to
  changes nor schedule a render. State changes and event handling govern
  regeneration. An ordinary pure body is valid. Persistent view-state writes belong to
  procedural `on` handlers. An `edit` handler also has model-write authority.
  Element attributes and content retain their pure evaluation context
  (S12.1.1v5). [Reactive_UI §2.1]
- **S12.1.4v7*** **A `function` combines its own generative effects with
  the effects of its polymorphic arguments.** Its body uses functional
  control and result collection (S12.1.2v3, S2.5.3v3). It may directly call
  procedures whose entire bound fits the language-selected generative set.
  The initial set covers ambient random draws, clock readings and console
  printing. Database series allocation advances persistent state and is an
  ordinary procedural effect, as are general file, network and database I/O.
  SO52 covers operation mappings and further candidates.
  A call takes the union of the body's own effects, including effects reached
  through helpers, and the bounds of the supplied or default callbacks in its
  `function`-typed slots.
  Only `function`-typed slots vote. Calls through fixed-colour parameters
  count towards the body's own requirements. A pure instantiation requires
  pure voting arguments and a body that makes no procedural calls of its own
  (S12.1.1v5, S11.1.5v4). For example, `function apply_all(f: function, xs) => for (x in xs) f(x)`
  is pure with a pure callback. A function that reads the clock is effectful
  even when it has no parameters.
  A callback-only combinator crosses an `fn (...)` contract with its call
  guard. A value with intrinsic or captured effects has `pn` colour and
  retains functional body semantics. The runtime checks the callable's
  bound when it crosses a bounded procedure contract. Escaping closures
  retain their own and captured callback requirements.
  Check a known mismatch statically. For a dynamic call, reject an
  inadmissible callee or callback before dispatch with the ordinary error
  outcome (S12.3.4v2). `call(f, args)` follows the same rule.
  [Design_Procedural §1.1]
- **S12.1.5v2** **Presentation authority by state tier.** Presentation
  state has tiers, and each piece of state has one owner. An author template
  owns the high-level state it regenerates its result from; a lower tier of
  transient, implementation-level state (an in-slide animation) may live
  directly in DOM/CSS inside that result, written by handlers or scripts.
  The tiers never manage the same state, and precedence is fixed: a
  higher-tier action regenerates and discards or overrides whatever
  lower-tier state it touches, which the lower tier is written to expect.
  Scripted and templated subtrees compose on one page the same way, by
  owning different state. Behavior templates (UA default actions) attach to
  live elements and share canonical interaction state with JS; they
  regenerate nothing. *One owner per state; the higher tier wins.*
  [Reactive_UI §2.7; user, 2026-10-13]

- **S12.1.6v3*** **A procedure can declare an upper bound on its effects.**
  A declaration spells `pn name(params) Result @ effects { ... }`. A callable
  type spells `type t = pn (params) -> Result @ effects`. The optional
  trailing clause follows the full result contract, including `T | E` or
  `T^` (S7.4.2v4). Use `@clock` for a singleton or a nonempty bracketed list such
  as `@[random, clock, print]`. It bounds the call, including effects
  reached through other callables. Omitting it permits any effect.
  A restricted caller admits a callee only when its bound fits. The same
  check applies when a callback crosses a typed boundary. A legacy `fn` type
  alone gives no resource-read guarantee. A restricted caller needs an effect
  summary for an opaque call through a legacy `fn`
  helper (S7.4.5v4). Host policy still governs each operation (D11.1.2).
  The result and error contract is independent of this bound.
  [Design_Procedural §1.1]

### S12.2 Assignment

- **S12.2.1v3*** `let` bindings and parameters are immutable; only `var`
  reassigns; shadowing is allowed. An unannotated `var` may change runtime
  type on reassignment; an annotated `var` constrains every assignment to
  the declared admission type (S11.4.1v5). Deferred initialization or whole-variable
  reassignment may bind an error outcome under S7.7.2v2/S7.7.4v2, replacing
  any prior value; that does not make an invalid value a
  successful assignment to `T`. Implicit numeric widening at annotated positions is
  by **exact embedding** only (S4.4.1) — never lossy coercion; assignment
  never silently corrupts data. [Design_Procedural §3]
- **S12.2.2** Element mutation is defined on both faces: `elem.attr = v` as
  map-field assignment; `elem[i] = v` as child assignment, which keeps content
  normalized (S2.6.5).

### S12.3 The call contract

- **S12.3.1** A function has at most **16 source-language argument slots**
  (a rest collector consumes one); exceeding it is an ordinary Lambda error,
  statically diagnosed where possible. Hidden ABI operands do not count.
  [Function_Arg]
- **S12.3.2** Two dynamic-call restrictions are deliberate: a dynamic call
  with named arguments is rejected, and a dynamic call to a `var`/inout
  signature is rejected (a value span carries no writable caller location).
- **S12.3.3v2*** **Member access is resolution, not membership.** `x.name`
  and its dynamic form `x["name"]` are one operation: resolve the receiver's
  key domain (an attribute by name), then the receiver's type — its own
  methods, then the base chain — and stop at the first hit; nothing found is
  `null` (S7.1.1v3). The **member-call form** `x.name(...)` adds one more
  tier after those: a method-eligible builtin. So a member shadows a system
  function of the same name — a map field or object method called `sum` wins
  over the built-in `sum()` — without this, every builtin name would be a
  silent latent trap in user types. The builtin tier is a call-site rule
  only: bare `x.sum` on a map with no such field is `null`, never a bound
  builtin, so probing a map by key stays safe. S8.2.3 keeps membership and
  iteration on the key domain. A bare `x.m` naming an `fn` method is a
  **bound function value**: a closure
  whose environment is the receiver, captured by value (S9.3.1), equal to
  another bound method iff same definition site and `==` receivers
  (S5.5.1), and callable through `call` (S12.3.4) with the receiver already
  supplied. A `pn` method is **call-only**: taking it as a value is a
  compile error, for S12.3.2's reason — a value span carries no writable
  location, so a detached `pn` could only mutate its own copy. The
  shadow-proof accessor for intrinsic names remains `name(item)` (S15.4).
  [OB5, OB6]

- **S12.3.4v2*** **`call(f, args)` is the dynamic-application form.** It
  applies `f` to the members of the array `args` as individual arguments,
  and is the sanctioned way to forward a collected argument list — notably
  `fn outer(...) => call(inner, varg())`, which nothing else expresses when
  `inner` is itself variadic. Its colour follows `f` (S12.1.4v4). Three
  consequences follow from its being dynamic by construction, and are
  accepted rather than worked around: arity is checked at run time, not
  statically (S12.3.1 still bounds the callee's own slots); the result type
  is `any`; and the call takes the dynamic ABI, not a direct-call fast path.
  A `pn` target reached from `fn` context is an error — statically when `f`'s
  colour is known, at run time otherwise. Ordinary-error outcomes and acknowledgement follow S7.4–S7.5 for
  either colour; colour does not select a different error category. `args` must be an array; any other type is
  an error.
- **S12.3.5v2** **Spread splices into containers, never into an argument
  list; the spelling follows the container's shape.** Positional containers
  take the bare operator — `[*a, 3]`, `(*a, 3)`. **Keyed** containers take it
  in key position — `{*: m, w: 5}` and `<div *: attrs, id: "x">` — since a key
  slot needs a key, and `*` is S16.8.6v3's any-key of the unit family. `*x`
  splices the items of a sequence (list, array, range), splices nothing for
  `null` (it is `()`), and places a non-sequence value as one item — that
  is, `*x` is the list of `x`'s items, so it splices where it lands and
  collapses by S2.5.5v2 — and `[*xs]` packages any value as an array:
  `null` → `[]`, `5` → `[5]`, `(5, 6)` → `[5, 6]`, `[5, 6]` → `[5, 6]`;
  spreading never modifies its operand. In argument position `*x` passes its operand as one value; the
  expansion was considered and **rejected** — argument in
  [LR02-R10](../vibe/Lambda_Issue_Ledger.md), `call` covers forwarding
  generally.

- **S12.3.6** **No arity overloading for user definitions.** Two definitions
  sharing a name in one scope are a duplicate-definition error regardless of
  parameter count; a name binds to exactly one function (ECMAScript per
  S1.11). Optional parameters are the sanctioned alternative: `pn f(a)` and
  `pn f(a, b)` are one `pn f(a, b?)`. The builtin registry's `(name, arity)`
  keying is a dispatch optimization, never a language rule — builtins are not
  source-overloadable either. Full rationale in
  [TS-8](../vibe/Lambda_Issue_Ledger.md). [S1.11, TS-8]

- **S12.3.7*** **User definitions shadow system functions — user-first,
  module-lexical, warned.** A module-level `fn`/`pn` or value binding whose
  name matches a system function shadows it for every call site **in that
  module/script only**, resolved statically; resolution is never global
  (no JS-style prototype or global mutation). Every such shadowing draws a
  **compile warning**. A shadowing definition exports like any other:
  `pub` extends it to an importing script through the explicit import,
  never ambiently. A non-callable shadow (`let sum = 5`) makes `sum(x)` the
  ordinary not-callable error — never a fallback to the builtin; the effect
  bit follows the actual callee (S12.1). The reserved core stays intrinsic
  by S16.10.1: keywords and base-type words cannot be binding names, so
  `int()`, `string()`, `type()` are un-shadowable. *User-first is the
  forward-compatibility rule: a new sys func never changes an existing
  program.* The alternative — collision as a compile error — was rejected:
  maximum silent-capture protection, but it freezes the stdlib namespace;
  the warning recovers the protection (argument in Design_Syntax §7.25).
  A shadowed builtin stays reachable from inside the shadowing module as
  `lambda.sys.f` (S17.2.2). [S1.11, S12.3.3v2, Design_Syntax §7.25]

### S12.4 Resources

*Auto-close is `with` without the `with`. Close is not just release — it is
the last write.* [Features R1–R5]

- **S12.4.1v3*** `open()` is resource acquisition and is `pn`-only. The
  source quartet: `input()` eager value; `stream()` lazy plan; `open()`
  scoped resource. `input()` closes inside the call and returns a pure value.
  Archive input captures complete immutable bytes and validates/indexes the
  container before returning; retained members own that snapshot, never an
  open source handle. The read profile includes single-disk ZIP32/ZIP64,
  single-volume 7z, regular-file/directory tar (V7/ustar/pax/GNU and native
  gzip/bzip2/xz/zstd wrappers), non-solid legacy RAR, and single-volume RAR5.
  Encryption, archive links/special entries, split volumes and self-extracting
  containers are rejected; shared quotas bound capture, indexing, decoder
  memory, expansion and explicit nesting. [IO ZIP §2, §5, §10]
- **S12.4.2*** A resource auto-closes at the end of its enclosing **block**;
  ownership escapes only by `return`, and the escape must be visible in the
  declared return type — any other escape is a compile error.
  Cleanup-on-failure and transfer-on-success fall out (*`errdefer` for
  free*). Cleanup runs innermost-out as an error propagates, before any
  boundary handler observes it; a cancelled await is an error-shaped exit,
  so cancellation safety is inherited.
- **S12.4.3*** No `defer`, `with`, or `finally` keyword: auto-close is the
  only user-facing cleanup mechanism; non-close cases are modeled as scoped
  resources with a close capability. The GC finalizer is a backstop and
  leak detector, never the closing mechanism — *GC runs on memory pressure,
  not resource pressure.*
- **S12.4.4v4*** An `open` block that scopes a transaction commits it on a
  clean, successful exit, including when a `return`, `break` or `continue`
  leaves the block; a transfer that stays inside the block does not end the
  transaction. An error exit or cancellation rolls it back. The block, not the
  control-flow statement, owns this boundary. Before a return crosses the
  transaction boundary, its enclosing function's declared return admission
  must succeed; a failed admission is an error exit and rolls back. A SQLite
  `open` scopes a
  transaction using parameterized SQL; reads see earlier writes in that same
  transaction. A failed SQL statement marks the transaction rollback-only even
  if its error is handled; at scope exit it rolls back and raises an error.
  Outside an `open` transaction, each SQL statement is its own transaction and
  commits automatically on success or rolls back on failure. SQLite visibility
  is distinct from the document write-set rule. [RDB14v4, PTH66v4,
  S12.4.1v3–S12.4.3]

---

## S13 Concurrency

*One procedure, two tiers. Explicit concurrency enters a program through one
ordinary call surface.* Full record: [`Lambda_Design_Concurrency.md`](../vibe/Lambda_Design_Concurrency.md) (K11–K32).

### S13.1 Tasks and workers

- **S13.1.1v3** `start` is a builtin `pn`, not a keyword. It uses ordinary call
  grammar as `start(target, args = [], options = {})`, is legal only inside a
  `pn`, and requires `target` to resolve to a `pn`. `args` is an array; the
  compiler-recognized `options` literal accepts `mode: 'task' | 'thread' |
  'process'`, defaulting to `'task'`, and `owner: 'document'` (S13.3.1v2).
  Everything else (`wait`, `send`, `receive`, `select`, `cancel`, `self`) is
  also a builtin `pn`. **`async` and `await` do not exist.** [K12v2, K30g]
- **S13.1.2v2** Calls are **colorless**: `f(x)` synchronously yields the value
  and may suspend invisibly (`f(x)` ≡ `wait(start(f, [x]))` minus the handle);
  may-suspend-ness is inferred and never observable. Every Lambda `pn`
  exposed to JS is uniformly Promise-returning; a Lambda resume is a
  macrotask. [K16]
- **S13.1.3v2*** Two tiers, one handle vocabulary: tasks
  (`start(f, [x])`, shared context) and isolated workers
  (`start(f, [x], {mode: 'thread' | 'process'})`, share-nothing isolate).
  Handles are uniform:
  awaitable, sendable-to, selectable, cancellable; they compare by identity
  and only the concurrency builtins operate on them. [K11, K31v2]
- **S13.1.4** **The capture rule**: a `start` operand must not capture
  `var`s by reference — compile error. Tasks communicate only via messages
  and immutable values; consequence: **thread count is semantically
  unobservable**. [K13]
- **S13.1.5** **Failures are values; faults are not.** `wait(h)` yields
  `T^` for ordinary errors and cancellation; that surface is total
  only under process isolation — under thread isolation a hard fault is
  process-fatal. *Share-nothing is the model; read-only sharing is the
  representation.* [K18, K31/K32]

### S13.2 Messaging

- **S13.2.1** Handle = address; there is no channel type. One mailbox per
  task; N:1 by design (a shared work queue is an explicit dispatcher).
  `receive()` yields the oldest message — FIFO-head only, no in-queue
  selective receive (*the BEAM rescan trap is unrepresentable*); dispatch
  with `match`. [K20]
- **S13.2.2** `send(h, msg)` never blocks and returns `ok^`: a full mailbox
  is the error value `'mailbox_full'` — never blocking, silent drop, or
  unbounded growth. *Backpressure is an error value, visible in the type
  system.* [K20d]
- **S13.2.3** Ordering: per-sender FIFO; a task's termination becomes
  observable only after its previously sent messages are enqueued;
  end-of-stream *is* handle completion carrying the final `T^` — no
  sentinel or injected system messages. [K20e]

### S13.3 Scope and cancellation

- **S13.3.1v2** A started handle is a scoped resource owned by the nearest
  lexical block: normal exit **joins**; error exit **cancels then joins**;
  ownership escapes only by `return` (visible in the type), or at the start
  site by `owner: 'document'`, which makes the running document the owner:
  the document cancels then joins the task when it is discarded. Storing or
  sending a handle grants capability, not ownership; a handler that must
  reach a document-owned task later keeps its handle in state that outlives
  the handler (S12.1.3). [K30a/b, K30g]
- **S13.3.2** Cancellation is an error value at park points (`'cancelled'`),
  unwinding by ordinary `^` propagation with auto-close cleanup on the
  path; cleanup runs cancellation-masked. Any holder may cancel; idempotent.
  `wait(h, timeout:)` times out the **waiter** only — *observing ≠ owning*.
  [K30c–f]

### S13.4 Determinism

- **S13.4.1*** Builtin numeric reductions (`sum`, `avg`, `prod`, `variance`,
  dot, `min`/`max` join) are **pairwise-by-spec**: a fixed tree order
  depending only on n — bit-identical across runs, machines, thread counts,
  and SIMD/scalar/parallel backends. *Same everywhere, always.*
  User-supplied `reduce` stays strictly sequential (purity ≠ associativity).
  [K19]
- **S13.4.2*** In stream pipelines, `fn` stages auto-parallelize and are
  **ordered by default** (a re-sequencing buffer restores index order);
  `pn` stages are sequential anchors. [K22, K23]

---

## S14 Data Processing

### S14.1 For-clause grouping and joins

- **S14.1.1v2** `group by KEY [as NAME], … into g` binds, for each group,
  **every key under its name** and **`g` to the group's rows**: an array in
  input order holding each row verbatim — nulls and strings included,
  nothing merged. *A group is rows, not content.* (Revised 2026-10-20, v2: v1
  made a group an element — keys as attributes, members as children — whose
  content normalization, S2.6.2–S2.6.4, merged string members and dropped
  null rows, so a group lost its rows.) [FC1-B]
- **S14.1.2v2** Key equality is `==` with numeric-tower coherence (`1` and
  `1.0` group together); null keys form one group. Groups emit in
  first-appearance order; `order by`/`limit`/`offset` after `group by`
  apply to groups; loop variables and row `let`s go out of scope after
  grouping — only the key names and the `into` binding survive. An omitted
  `as` names a key only from a trailing field access; anything else
  demands `as` (no generated names), and the key names differ from each
  other and from the `into` name. Row clauses (`let`, `where`) precede
  `group by` and group clauses (`order by`, `limit`, `offset`) follow it,
  each at most once; a misplaced or repeated clause is a compile error.
  (Revised 2026-10-20, v2: keys became bindings with S14.1.1v2, and the
  placement sentence is new — a misplaced or repeated clause used to run
  in the wrong phase or replace its twin silently.) [FC2–FC4, FC9]
- **S14.1.3** Join `on` is restricted to conjunctions of equality tests
  (non-equi conditions are a compile error pointing at `where` — never a
  silent O(n·m)); `c? in src on …` is the null-padded side; **null join
  keys never match** (deliberate asymmetry with grouping, documented at
  both). Output preserves probe-side order, stable. [FC5–FC7]

### S14.2 Verbs and windows*

- **S14.2.1*** The verb surface is generic over row-oriented data —
  DataFrame, arrays of maps, element children, RDB rows — *one relational
  algebra over both documents and tables*, same names, same semantics,
  Rosetta-tested both ways. [PD15]
- **S14.2.2*** Column references in verb arguments are `~.field` (the pipe
  current-item reference extended into verb scope; the leading-dot form is
  not adopted). `over(part:, order:)` is a postfix construct on
  window-function calls only. [PD13, PD14]

### S14.3 Streams and laziness*

- **S14.3.1v3*** `input()` is eager, `stream()` lazy — symmetric over the
  same source specifiers. Archive snapshots/indexes are eager under S12.4.1v3.
  ZIP, 7z and non-solid legacy-RAR member decoding/integrity checks are lazy
  on content access; accepted-tree listing never decodes their member bodies.
  Compressed 7z headers decode at indexing; a 7z member may require solid-block
  predecessor decoding, charged to the shared expansion ledger. Compressed
  tar expands its whole outer stream, and RAR5 captures/verifies its members,
  inside `input()`; their payload failures surface there. Member parsing stays
  lazy for every archive kind; other deferred payload failures surface as `T^`
  at content access. Nested archives open only by explicit member input.
  **Laziness is carried by the data, never by the operator**: `|>` and `for`
  are unchanged; stream in → the stage is recorded onto a plan; terminals
  force. Plan construction never performs I/O and never errors.
  [PD9, PD10; IO ZIP §5, §10.2]
- **S14.3.2*** Two stream kinds: value-backed streams are true values
  (re-forcible, usable in `fn`); live-I/O streams are one-shot resources,
  `pn`-only. `fn` stages are fusible by verified purity; `pn` stages are
  plan barriers. Ordinary stream failures surface as `T^` at the forcing point. [PD10–PD12]
- **S14.3.3*** Handles are stream sources/sinks (`stream(h)`,
  `send_to(h)`); a forced pipeline is an implicit task scope — early
  termination cancels upstream. WHATWG Web Streams are the committed compat
  target; legacy Node streams are best-effort. [K21, K26, K28]
- **S14.3.4*** **A shell pipeline reports an unexpected failure in any stage at completion.**
  A successful final stage or file write cannot mask an upstream failure.
  An upstream broken pipe caused by a successful early consumer is expected.
  Completion retains the individual stage statuses. [PL8; Shell Piping §Execution and completion]
- **S14.3.5*** **Per-item pipes on live process stdout consume UTF-8 lines.**
  A mapping `|>` or a filter `|:` binds `~` to each decoded line and yields a stream of Lambda values.
  Decode incrementally across read boundaries. Remove each LF or CRLF terminator, preserve blank lines,
  and emit a final unterminated line. Empty stdout yields zero lines. Invalid UTF-8 raises a decoding
  error during consumption, including an incomplete character at EOF (S14.3.2).
  Whole-value connections to external commands and file sinks carry the original bytes. [PL2, PL4]
- **S14.3.6v2*** **A list, array or stream of Lambda values piped to an external command supplies its stdin.**
  Write each outer item in order, followed by one LF. For a string, write its UTF-8 contents verbatim.
  For any other item, write its usual CLI result representation without the CLI's final newline.
  Nested containers remain single items (S2.5.6). An empty input supplies zero bytes.
  Encode a value stream incrementally. Direct process-to-process pipes carry exact bytes (S14.3.5).

---

## S15 Metaprogramming

- **S15.1** Lambda is homoiconic through elements: the canonical AST is an
  element tree in the ambient **`lm.` namespace** (`<lm.if …>`, `<lm.add …>`)
  — namespaced because AST tags must be distinguishable from the world's
  documents (HTML has a real `<var>`). Quoted-symbol tags (`<'if' …>`) are
  general grammar orthogonality. [C9a]
- **S15.2** Element literals are inverted quasiquotation: expression children
  evaluate (splice); element-literal children are structure (quoted). *The
  angle bracket is the quote mark.* A `quote { … }` authoring form is
  deferred, next in line. [C9, C9a]
- **S15.3*** `input(f, 'lambda')` parses Lambda source into the `lm.` AST;
  `compile(ast, env?) fn^` compiles a **closed** function — stdlib plus
  explicitly passed bindings, never ambient scope; deterministic and pure.
  **Strings are never code**: `compile` accepts AST values only; no
  string-eval API exists in any form. Constructed functions take identity
  from their normalized-AST hash (S5.5.1). [C9]
- **S15.4** `name(item)` is the shadow-proof accessor for intrinsic names
  (element tag, function name, type name); `null` for unnamed values.
  Operators and functions, not properties, are the reliable surface over
  open containers. [C9a]

---

## S16 Surface Syntax

Syntax is ruled here because it decides meaning: separation, brace role, and
element scope each select *which program* a text denotes. A dedicated formal
syntax document may follow; until it does, this section is the single source.
Argued in [`Lambda_Design_Syntax.md`](../vibe/Lambda_Design_Syntax.md), cited
below by its section.

### S16.1 Whitespace and separation

- **S16.1.1*** **Line breaks carry no meaning.** Replacing any line break in
  an accepted program with a space yields the same program with the same
  semantics. The converse direction may *reject* — inserting a line break can
  make a valid program a syntax error (S16.2.3) — but never reinterprets one.
  [Design_Syntax §3.1]
- **S16.1.2v2*** `;` is a **strict separator** between statements — never a
  terminator, and `,` obeys the same discipline in every list. A separator
  sits between two items: trailing separators (`{ a; b; }`, `[1, 2,]`,
  `f(a, b,)`) and empty slots (`{ a; ; b }`, `[1, , 2]`) are syntax errors.
  No separator discards a value: a block's value is the list of its
  statements' results (S2.5.3). [Design_Syntax §3.2, §7.27]
- **S16.1.3v2*** Adjacent statements need **no separator** when the second
  begins with a token that cannot continue the first, **or when the first
  has a closed tail**. A tail is closed after the structural closer of a
  non-postfixable construct — `fn`/`pn`/`type`/`view` bodies, braced
  `if`/`for`/`while`, `match` — or a self-complete keyword statement
  (`import`): *after a block, never `;`*. Open tails, which do require the
  S16.2.3 repair, are `let`/`var`/assignment, type aliases, `=>` bodies,
  `return`, and every bare expression (primaries take postfix). Declarations
  are not expressions, so `(fn () {})[1]` is impossible by construction.
  [Design_Syntax §3.2–3.3, §7.14]

### S16.2 Line-start classification

- **S16.2.1*** An **incomplete** expression continues across a line break
  unconditionally: a trailing operator, an unclosed bracket, or a keyword
  form awaiting its remainder binds the next line. [Design_Syntax §3.2]
- **S16.2.2v3*** After a **complete** expression, a line-start token that can
  only continue an expression does continue it: `|> | & ! ? .? ** ++ % > =`,
  `== != <= >=`, the compound operator `or^`, and word operators `and or to in is at div that eq ne
  lt le ge gt`, plus `else case default`. These are unambiguous in any
  position and need no separator. `!` is here, not below: it is a pure
  infix token (S16.8.1). [Design_Syntax §3.3, §7.1]
- **S16.2.3v3*** After an **open-tail** statement (S16.1.3v2), a line-start
  **dual-role** token — one that could either continue the expression or
  start a new one — is a **syntax error**. The set is final:
  `( [ - + * ^ / < .` — the whole arithmetic family `- + * /` is banned
  uniformly rather than freeing `+` alone (S16.8.5). One position adds a
  name: after a function-type signature with no return type on its line
  (`type F = fn (x: int)`), a line-start **name** could be the return type
  or begin the next statement, so it too is an error. A keyword that cannot
  begin a return type — a statement keyword, or a declaration head such as
  `fn f` — starts the next statement as usual. Neither reading wins by
  default; the repair is explicit (`;` to separate, or move the token to the
  end of the previous line to continue). This is what makes S16.1.1 hold:
  the parser never guesses, so a line break can never silently split or
  merge. [Design_Syntax §3.1, §3.3, §7.29]
- **S16.2.4v3*** One carve-out: `.` followed by a step other than a digit
  — a name, `'sym'`, `*`, `**`, `~~`, or `/` — at line start is **member or
  path continuation**, sanctioning full leading-dot fluent chains and
  broken paths (`\.a` ⏎ `.~~` is `\.a.~~`): once the relative path was
  respelled `\.a.b` (S16.9.4), no statement can start with any of them, so
  the joined line means the same (S16.1.1). `.` is sub-classified, not
  retired: `.digit` stays dual-role, since `a.5` is member access with an
  integer field. [Design_Syntax §3.4, §7.15]
- **S16.2.5*** `return` followed by a line break and a start token returns
  that value: `return` ⏎ `42` is `return 42`. A bare return is `return`
  followed by a separator or the closing brace. The JS restricted-production
  trap is fixed by inversion, not by a special rule. [Design_Syntax §3.3]

- **S16.2.6v2*** Handler bodies open on the same line as their introducer:
  `e ^ { h }`, `e ^ErrorType { h }`, `e or^ { h }`. A filtered handler's
  selector and opening brace stay on that line. A line-start `{` does not
  turn a trailing caret into a handler. Line-start `^` retains the dual-role
  restriction; line-start `or^` follows ordinary binary continuation
  (S16.2.2v3). [Design_Syntax §3.6, TE-16.3–TE-16.4]

### S16.3 Juxtaposition

- **S16.3.1*** Juxtaposition **sequences, never combines.** Adjacent
  expressions are separate statements or content items; no juxtaposed form
  denotes a value computed from its neighbours. The general `expr expr expr`
  construct (application, unit suffixes) is therefore permanently
  unavailable — S16.1.3 claims that syntax space. Constructs needing operand
  adjacency must use an introducer keyword, a sigil, or explicit delimiters.
  [Design_Syntax §3.8]

### S16.4 Braces

- **S16.4.1v4*** **Interior decides, wherever braces are an expression.** A
  map needs a key and `':'` at the front — a name, or one balanced `[expr]`
  group (S16.8.9) — and neither `ident ':'` nor `[…] ':'` occurs in
  statement space — Lambda has no labels — so the two interiors are
  **disjoint grammars**: `{a: 1}` and `{[k]: 1}` are maps, `{let x = 1 x}`,
  `{f(1)}` and `{[1, 2]}` are blocks. This is a decidable bounded lookahead
  (one balanced group, then a colon), not a guess, and it holds in every
  expression position **and in control-form bodies of both spellings**.
  Grouping parens never flip the reading: `if c {a: 1}` and `if (c) {a: 1}`
  are the same program, as grouping parens must be. Block expressions
  therefore exist — `{statements}` is legal in any expression position, its
  value is the list of its statements' results (S2.5.3), and its `let`s are
  block-scoped (`let x = { let y = 1 y + 1 }`), which is what gives arrow
  functions block bodies without a JS-style `({...})` quirk.
  [Design_Syntax §5.9, §7.27]
- **S16.4.2v2** **Empty `{}` resolves by context, and only where a tie
  exists.** Value position — initializers, call arguments, operands, in `fn`
  *and* `pn` — is the empty **map**. Content position is an empty map item,
  which is meaningful because it serializes. `if`/`for` bodies take **fn
  context → empty map, pn context → empty block**, aligning with value use:
  fn control bodies produce values, pn control bodies discard them. An
  unprefixed arrow's body is fn context by definition, even written inside a
  `pn`; a procedure arrow's braces are its body (S16.4.3, S16.6.7v3), so
  `pn () => {}` is the empty procedure. A bare `{}` **statement** in `pn` is
  a syntax error — dead code under either reading — which removes the context
  rule from statement position entirely. [Design_Syntax §5.9, §7.30]
- **S16.4.3v4*** **Declaration braces are structural and never read as maps.**
  `fn`, `pn`, `view`, and `on` bodies, braced match arms (`case T { ... }`),
  handler bodies (`^ { ... }`, `^ErrorType { ... }`, `or^ { ... }`),
  and `while` bodies are always
  blocks; `{}` in each is the empty body. `while` belongs here by the same
  value-use principle — its body value is discarded in both `fn` and
  `pn`, so a map body is dead by construction. Each declaration has an
  expression escape where a value body is wanted (`fn f() => {a: 1}`,
  `case int: {a: 1}`). `match`'s outer braces delimit the arm list
  (S16.6.4); `type` bodies have their own interior; map-*type* patterns
  (`{a: int}`) live in type space and are untouched. The dividing test
  between S16.4.1v4 and this ruling: interior decides exactly where a
  bare-expression second form exists; the brace is structural exactly
  where it is mandatory — all handler bodies require structural braces,
  including filtered recovery and combined fallback (S16.2.6v2).
  [Design_Syntax §5.9, TE-16.2–TE-16.4]

  | Braces | Reading |
  |---|---|
  | value/expression position, call args, initializers (`fn` **and** `pn`) | map or block by interior; `{}` = map |
  | `if`/`for` bodies (both spellings), `else`, colon-form match arms, arrow bodies | map or block by interior; `{}` by fn/pn context (arrows: always fn) |
  | `fn` `pn` `view` `on` bodies, braced match arms, error-handler bodies, `while` bodies | always block; `{}` = empty body |
  | `match` outer braces | arm list (structural) |
  | `type` bodies | fields/constraint/methods interior |
  | content position | map item (`{}` = empty map item, meaningful) |
  | bare statement position in `pn` | **error** (dead either way) |
  | type-annotation `{...}` | type space, unaffected |

### S16.5 Element scope

- **S16.5.1v2*** In an exposed element attribute value or bare content
  expression, `< > <= >=` **are not operators**: `>` closes that element and
  `<` opens a child. Other comparisons remain available. Every explicitly
  delimited subexpression — parentheses, call/index arguments, arrays, maps,
  and braced bodies — uses the full expression grammar within its delimiter.
  A control head whose body is braced (`if`, `for`, `while`, or `match`) also
  uses the full grammar through the opening `{`; a parenthesized control head
  uses the full grammar through `)`. An unbraced `if`/`for` body and `else`
  body, or an unparenthesized `that` predicate, remain exposed and exclude
  the four angle operators. Parenthesize an exposed comparison
  (`attr: (a > b)`) or use the keyword operators, which are element-wise by
  S10.2.2 and agree with the symbol forms on scalars only. This keeps the
  markup boundary unambiguous under S16.1.1. [Design_Syntax §5.10]

### S16.6 Control forms

- **S16.6.1*** `if`, `for`, and `while` each have **one node with two
  spellings**: parenthesized head with any-expression body
  (`if (c) e`), or bare head with braced body (`if c { … }`). There is no
  separate statement form; the expression/statement distinction is semantic,
  not syntactic. [Design_Syntax §5.1]
- **S16.6.2*** `(` immediately after `if` or `while` **commits** to the
  parenthesized spelling. Consequently a bare head must not begin with `(`:
  `if (a+b)*2 { … }` is a syntax error, repaired as `if ((a+b)*2) { … }`.
  `for` is unaffected — loop declarations begin with an identifier.
  [Design_Syntax §5.2]
- **S16.6.3*** `else` is **optional** in both spellings. An absent else
  yields `null` in value position and contributes nothing in content
  position. A dangling `else` binds to the nearest `if`. [Design_Syntax §5.4]
- **S16.6.4*** `match` keeps its single braced form: its braces delimit an
  arm list, not a body, so no parenthesized spelling exists.
  [Design_Syntax §5.5]
- **S16.6.5v2*** **Control capability and call effects are separate.**
  Semantic analysis admits local imperative statements in `fn` and `pn`
  bodies (S12.1.2v3) while independently checking call colour, mutable-root
  ownership, statement/value position and lexical control targets. A `for`
  remains a comprehension in functional context and an effect loop in
  procedural context; adding a local `var` does not change that meaning.
  Comprehension mutation and early-control extensions are SO51.
  [Design_Syntax §5.6; Design_Procedural §6]
- **S16.6.6*** Control statements require braces. `return`, `break`, and
  `continue` are statements and are admitted **only inside a braced body**.
  Every unbraced control body — the paren-form `if`/`for` body, an `else`
  body, a `case T:` arm, and every `=>` arrow body — is an expression
  position and rejects them (`raise` is an expression and remains valid
  there). A braced block in any of those positions is the statement spelling
  and admits them: `if (c) { return x }`, `case T: { return x }`. Each
  rejection names the repair; the two grounds are argued in Design_Syntax
  §6 point 35. [Design_Syntax §6 point 35]
- **S16.6.7v3*** **A procedure's body is always the braced statement
  block, and the arrow is the one anonymous function.** A declared procedure
  is `pn name(...) { ... }`, never `=>`-bodied. An anonymous function is an
  arrow: the unprefixed `(x) => e`, whose body is fn context (S16.4.2v2), or
  the **procedure arrow** `pn (x) => { ... }`, whose body must be braced
  (`pn (x) => e` is rejected): its braces are the procedure's body
  (S16.4.3). An unprefixed arrow whose body is a block may also use
  `fn`-local statements (S12.1.2v3); a map body still returns a map, and
  `() => {}` keeps its empty-map meaning (S16.4.2v2). `fn` never begins an
  anonymous function — `fn (x) { ... }` and `fn (x) => e` are not
  expressions (S16.1.3v2), and the repair is `(x) => e`. *The arrow makes a
  function anonymous; `pn` only sets its colour.* A procedure arrow is a
  nested `pn` without its name: capture permissions follow S9.1.4v2, its value
  is a `pn` (S11.1.5v2), and it may be created in any context, since only
  calling it is `pn`-only (S12.1.1v2). It takes no `var` parameter, because
  it is only ever called through a value (S12.3.2). [Design_Syntax §7.30,
  §6 point 36; USER 2026-09-26]
- **S16.6.8v3*** **An imperative control block is a statement, not a
  general expression.** A block containing `return`, `break`, `continue`,
  `var`, assignment or statement `while` cannot be embedded as a tuple
  item, argument, operand or colon-form match value. Such statements are
  admitted in a named callable body and in an anonymous callable's block
  body, including an unprefixed arrow (S16.6.7v3): that body establishes its
  own control target and mutation owner. Ordinary value blocks and maps
  remain expressions. Statement classification does not imply `pn` effect
  colour. [Design_Syntax §6 point 37, §7.31; Design_Procedural §2]
- **S16.6.9v2*** **Branch homogeneity.** An `if`/`else` chain or `match` is
  either a **value form** — every branch an expression, where functional
  blocks, maps, and diverging `raise` arms all count as expressions — or a
  **control form** — every branch a control block, the whole form a
  statement that yields no value and is illegal in value position. Mixtures
  (`if (c) { return 1 } else 0`, a braced-statement `case` arm beside a
  `default: expr` arm) are rejected. Match surface reading: `:` arms are
  value arms, braced arms are control arms. This classification is
  independent of the enclosing callable's effect colour (S16.6.5v2).
  [Design_Syntax §6 point 38]

### S16.7 Script top level

- **S16.7.1** **A script's top level is element content, not a list.** The
  statement sequence forming a script body is modelled as the content of a
  virtual `<file …>` / `<script …>` element. This is why the two share a
  syntax: top-level juxtaposition, separation, and line-start classification
  (S16.1–S16.3) are the element-content rules applied to the file. The mental
  model is the normative one — a script *is* content, so it normalizes like
  content (S2.6) rather than accumulating like a list.
  [Design_Syntax §7.23]
- **S16.7.2v2** **Nulls and empty strings are dropped (S2.6.2).** If
  normalization leaves the content empty, the script's value is a single
  `null`; that residual is the only null observable at top level. A null is
  observed by placing it in a value (`let r = [s.b]`), never by writing it as
  a bare statement.
- **S16.7.3v2** **Lists spread and adjacent strings or binaries merge (S2.6.3,
  S2.6.4)**, after dropping, so `"a" ⏎ null ⏎ "b"` yields `"ab"` — the
  dropped null does not keep its neighbours apart.
- **S16.7.4** **A REPL entry echoes its value unless it is declarations
  only.** An interactive session evaluates each completed entry as a fragment
  of one script (entries are separated per S16.2.3v3). An entry whose
  top-level items are all declarations (`let`, `fn`, `pn`, `type`, `import`)
  produces no item (S2.5.4v2) and prints nothing; every other entry prints
  its value, a `null` result included — the S16.7.2v2 residual is a script's
  value, not an entry's echo. [Repl_Interp RI1]
- **S16.7.5** **A session top level rebinds nothing.** A later `let`/`fn`/
  `pn`/`type` of a name already bound at the session top level is E209,
  duplicate definition, exactly as in a file: the session's top level is one
  scope, not a sequence of scopes. `clear` starts a new session.
  [Repl_Interp RI2]
- **S16.7.6** **Two session kinds.** `lambda` opens a **functional**
  session: entries are top-level content (S16.7.1), and `var`, assignment and
  procedure calls are rejected as they are at a file's top level. `lambda run`
  without a script opens a **procedural** session: entries are statements
  appended to one persistent implicit procedure body, so `var` bindings
  persist across entries and procedure calls run; the session warns at start
  that entries carry out effects. A trailing expression statement echoes per
  S16.7.4. [Repl_Interp RI3]

- **S16.7.7v2*** **A script can enter a generative context explicitly.**
  A top-level `function() { ... }` block runs when script evaluation reaches
  it, including when opening a page with `lambda view`. It contributes its
  functional result to script content (S16.7.1, S2.5.3v3). Within the block,
  the caller may use the ambient random, clock read and print effects of
  S12.1.4v7. An `apply` call checks the selected template before entering
  its body. In a top-level generative block or a generative template body,
  `apply` also admits the selected template's cached URL input. The
  permission belongs to rendering the selected body. Direct URL acquisition
  in the template still follows host policy (D11.1.2). [Design_Procedural §1.1]

### S16.8 Lexical forms

- **S16.8.1** **`not` is the one logical negation.** Unary `!` is removed
  from value expressions; `!` keeps its type-level roles (infix exclusion,
  complement) and is therefore a pure infix token (S16.2.2v3).
  [Design_Syntax §7.1]
- **S16.8.2** **`not` binds loose** — below comparisons and `is`/`in`/`at`/`of`,
  above `and`/`or`: `not a == b` ≡ `not (a == b)`, the Python placement.
  [Design_Syntax §7.2]
- **S16.8.3** **Numeric spelling.** Sized floats accept integer spellings
  (`1f32`, symmetric with `1i32`); `_` is a digit separator in every numeric
  family, hex included, and is spelling only; **hex is the only radix
  prefix** — `0b`/`0o` are rejected. [Design_Syntax §7.3–§7.5]
- **S16.8.4*** **No implicit adjacent-literal concatenation**, strings or
  symbols: `"a" "b"` never combines into one value (S16.3.1). Distinct and
  kept is content normalization, where adjacent string *items* merge into
  one text node (S2.6.4) — document construction, not expression-level
  concatenation. Explicit concatenation is `++`. [Design_Syntax §7.9]
- **S16.8.5** **Unary `+` is kept** (identity, plus string→number
  coercion), and `+` stays banned at line start: the arithmetic family
  `- + * /` is banned as a class, not per token. [Design_Syntax §7.12]
- **S16.8.6v4** **`*` is spread; `*` and `...` are two wildcard families,
  not one.** `*` is the unit wildcard (path segment, the item step `.*` and
  its closure `.**` on any value — S8.2.5 — any-key, `T*` repetition,
  spread); a wildcard step always has a base, so bare `*.a` and `**.b` do
  not exist (S8.2.5); `T{n,m}` is the counted repetition — `T{n}` exactly,
  `T{n+}` at least (S11.1.6v2) — which retires `T[n+]`, `T[n, m]`, and
  regex's `T{n,}`: braces carry the count, and `+` inside them means "or
  more" exactly as the bare suffix does;
  `...` is the elided run (pattern gap, rest parameters), with the normative
  equivalence `...` ≡ `any*`. Paths keep `*`/`**` — an ellipsis would
  collide with path dots. (Revised 2026-10-20, v4: the value steps.)
  [Design_Syntax §7.10, §7.28]
- **S16.8.7** **A single-quoted literal is a symbol, not a string**, and
  comma decomposition (`let a, b = expr`) is by design; bracket destructuring
  patterns are rejected. [Design_Syntax §7.8]

- **S16.8.8*** **The backtick syntax space is reserved and must not be spent
  otherwise.** String interpolation is deferred with its direction fixed: if
  built, `` `...` `` is a quoted-DSL mechanism — interpolated text being one
  instance — never plain string interpolation. [Design_Syntax §7.13]
- **S16.8.9v2** **Computed keys: `[expr]: val`.** A map literal or element
  attribute list admits an entry whose key is a bracketed expression, chosen
  for symmetry with the dynamic read `m[expr]` (S12.3.3v2): `{[k]: v}`
  defines what `m[k]` reads. `expr` must yield a name (string or symbol,
  S8.2.2v6); any other value is an error, as the literal `{1: v}` is — the
  key domain is unchanged and a computed key never makes a `VMap`. Entries
  evaluate left to right; computed and spread collisions replace the earlier
  field under S2.3.1v2, while repeated explicit names are E242. A literal
  holding a computed key builds its shape at run time exactly as a
  spread-holding literal does. `(expr): val` is rejected: grouping parens
  must stay inert (S16.4.1v4). The keyed for-splice `{for … [k]: v}` is not
  ruled. (Revised 2026-11-04, v2.) [Design_Syntax §7.26]

- **S16.8.10** **Computed element tags: `<[expr] …>`.** An element
  literal may compute its tag with a bracketed expression. Evaluate that
  expression once before its attributes and content; it must yield a string
  or symbol (S8.2.2v6), and any other value is an error. An error result
  propagates. The resulting ordinary element uses that name as data, with
  the same attribute and content rules as an element literal (S2.3.1v2,
  S2.6.1v2–S2.6.5, S16.9.3); a computed `file` tag retains S2.6.6v3.
  A computed name does not resolve a lexical object type or namespace prefix.
  (Ruled 2026-11-11.) [Design_Syntax §7.33]

### S16.9 Declarations, elements, paths

- **S16.9.1** **`pub` is a uniform prefix modifier** — `pub let` / `pub fn`
  / `pub type`. Bare `pub x = 1` is removed; `pub var` stays illegal by
  non-composition. [Design_Syntax §7.6]
- **S16.9.2*** The **`apply;` fused token is retired**: bare `apply` is the
  keyword statement, disambiguated from `apply(...)` by the S16.2.5 pattern,
  and any neighbouring `;` is ordinary separation. [Design_Syntax §7.7]
- **S16.9.3** **`;` has exactly one role language-wide: statement
  separation.** `,` takes over inside elements and object types, under the
  two-regime doctrine — **pair-lists are strict comma lists** (maps,
  attributes, named arguments, parameters, fields/methods: the comma is
  always required, so `{a: b c: d}` and `<div a:1 b:2>` are both rejected),
  while **content and statements juxtapose**. The element attribute/content
  boundary comma is a **biconditional**: present exactly when the element
  has both attributes and content. `<div "text">` and `<div a:1>` take none;
  `<div a:1, "text">` requires one; `<div a:1 "text">` and `<div, "text">`
  are errors. This retires the language's last optional delimiter, so
  S16.1.2v2 has no exception. [Design_Syntax §7.11]
- **S16.9.4v2*** **`\.` introduces a path reference in expression position.**
  `\.name` captures a relative address and `\.file.users.peter.doc` captures
  an absolute address (S2.4.1v3). The empty relative address is `\`, and
  `\[k]` starts with a computed relative key. A trailing dot still needs a
  step (S2.4.2v6). Import syntax follows S16.9.8. [Design_Syntax §7.15]
- **S16.9.5** **`a?: T` marks an optional field** — the whole field may be
  absent — which is distinct from `a: T?`, where the field is present and
  its value nullable. The marker applies in every type-field position:
  object-type fields, pattern position, and map-type items.
  [Design_Syntax §7.22]
- **S16.9.6** **`.` is the only import separator**: `import .a.b` and
  `import a.b`. Neither `\` nor `/` separates import names (`import .a\b`,
  `import .a/b` and `import \a` are errors), so a module path reads the same
  as a dotted name. [Design_Syntax §7.15]
- **S16.9.7** **A rest parameter `...` closes a parameter list** — a
  declaration's or an anonymous arrow's alike
  (`(x, ...) => x + len(varg())`): one at most, with nothing after it.
  `varg()` reads the innermost callable's own rest arguments.
  [USER 2026-09-24, Function_Param §3]
- **S16.9.8** **An import path's first token picks one of three roots.**
  **A name starts a package path**: the name space of import roots belongs
  to packages. `lambda` is the reserved root for everything Lambda ships
  (D9.3.4); a built-in or runtime-registered module is named by its root
  (`import math` ≡ `import lambda.math`); every other root is reserved for
  packages from the Lambda package registry. A package path never names a
  file beside the importer or in the working directory, so a root no
  package claims is an error (E216): `import test.benchmark.x` is rejected,
  as there is no `test` package. **`.` or `~~` starts a relative path**,
  resolved against the importing script's directory: `import .a.b` names
  `a/b` beside the importer, and `~~` is the parent step (S2.4.1v2), so
  `import ~~.a` names `../a` and `import ~~.~~.a.b` names `../../a/b`.
  The `~~` steps form the leading run and nothing else: `import .~~.a`,
  `import ~~.a.~~.b` and a module-less `import ~~` are errors, so every
  relative module has one spelling. **`/` is reserved**: a rooted import
  (`import /.a`) is an error. [USER 2026-09-29, Design_Syntax §7.15]

### S16.10 Keywords as names

- **S16.10.1v3*** **Keywords never name bindings — where they could
  capture.** A word is barred as a binding name when it can **begin a
  construct**: declaration and statement keywords (`let` `var` `fn` `pn`
  `type` `view` `edit` `if` `for` `while` `match` `return` `import` `apply`
  `not` `last`, …), base-type words, and the named values. The bar covers
  `let`/`var` names, parameters, `fn`/`pn`/`type`/`view` declaration names,
  and import aliases (`import edit: …` declares a binding and is rejected);
  the rejection is a compile error at the declaration site (E201). Words
  that can never begin a construct stay **legal** as binding names:
  for-header clause words (`order` `by` `group` `into` `limit` `offset`
  `asc` `desc` `where` `as`), infix word operators (`and` `or` `to`
  `is` `in` `at` `of` `div` `that` `eq` `ne` `lt` `le` `ge` `gt`), and the
  continuation-only words `else` `case` `default` (S16.2.2v3) together with
  `on`. **Where both readings fit, the clause wins** — an enclosing `if`,
  `match`, `for`, or view claims its clause word before an expression is
  parsed, so `let default = 4` then `if (false) 1 else default` reads the
  clause `else` and the binding `default`. A word legal as a binding must
  also **read** as one in expression position: accepting a declaration whose
  every use fails is the defect this ruling exists to remove. *Leaving clause
  words bindable is the same forward-compatibility rule S12.3.7 applies to the
  library: a new clause word must not capture a name existing programs already
  bind, just as a new sys func must not.* **There is no
  quoted escape**: `import 'edit': …` is rejected too — at a use site
  `'edit'.x` is a symbol member expression, and symbols never implicitly
  read bindings (S2.4.3). Two words are barred by **reservation rather than
  capture**: `state`, a view-signature clause today but held for a possible
  standalone word (`expr is state`), and the namespace root `lambda`, so the
  `lambda.sys.*` escape of S17.2.2 can never itself be shadowed. The barred
  and allowed words are enumerated in
  [Design_Syntax Appendix K](../vibe/Lambda_Design_Syntax.md). (v3,
  2026-10-12: `of` joins the infix word operators — bindable, never leading.)
  [Design_Syntax §7.24]
- **S16.10.2*** **Data names admit keywords.** Container name positions —
  map keys, element tags, and attribute names — accept keywords:
  `{type: 1}`, `<if a:1, "x">`, `<div class:"a">` are legal. Definition and
  use are both sigil-guarded (after `{` `<` `,` before `:`; after `.`), so
  no keyword construct can begin there and no capture arises. Advisory, not
  enforced: prefer the quoted-symbol spelling (`<'if' …>`, `{'type': 1}`)
  where a bare keyword would read as its construct; quoted-symbol tags
  remain general grammar orthogonality (S15.1).

  **A declaration's own name is a binding; the members it introduces are
  not** — and this covers **methods as well as fields**. In
  `type T { a: int, fn f() {} }`, only `T` is a binding and takes
  S16.10.1v2's bar; `a` and `f` are data names, so both may be keywords, and
  both are reached through a receiver (`x.a`, `x.f()`) under S16.10.3 rather
  than spoken bare. A method is therefore never a shadow of anything
  (S12.3.7 governs module bindings only), and renaming one is an API change
  to its call sites. [Design_Syntax §7.24]
- **S16.10.3*** **Member steps admit keywords.** After `.`, a keyword is an
  ordinary member name: `m.type`, `x.if`, `v.int` read data members —
  including in line-start member continuation (S16.2.4v3). Subscripts are
  expression space, not name space: `a["type"]` is a string key and `last`
  keeps its S7.2.2 subscript meaning. [Design_Syntax §7.24]
- **S16.10.4** **A value name must resolve at compile time.** After applying
  the applicable lexical scopes, imports, builtins and implicit-current-item
  rule (S10.1.7v4), a value identifier with no binding is a compile error:
  E202 for a value read and E203 for a bare call target. Compilation fails
  even under `--static-warning`; a missing binding is not a type-inference
  finding. Function and type forward declarations retain their existing scopes
  (S11.4.12, S12.3.7). Member names and dynamic keys remain data reads under
  S7.1.1v3, and an implicit field that S10.1.7v4 permits is such a read.
  [Design_Syntax §7.32; USER 2026-11-03]

---

## S17 System Library

Per-builtin semantics that the general rules above do not already fix. S1.11
governs how an under-determined case here is resolved.

### S17.1 String splitting

- **S17.1.1** **`split` follows ECMAScript `String.prototype.split`.** The
  delimiter may be a string or a pattern, and both spellings obey one rule set:
  a match consumes its span and opens a new segment; the segment before the
  first match and after the last are both emitted, so a leading or trailing
  delimiter yields an empty string at that end (`split(",a,b", ",")` is
  `["", "a", "b"]`, `split("a1b1", \(d))` is `["a", "b", ""]`); a subject with
  no match yields a one-element result holding the whole subject. In
  particular Lambda adopts ECMAScript's `e == p` rule: **a match whose end
  lands on the current segment's start contributes no segment and only
  advances the search** — this is what suppresses the leading and trailing
  empties of a zero-width delimiter (`split("ab", \(d*))` is `["a", "b"]`).
  A zero-width advance steps a whole codepoint, never a byte. An **empty
  subject** yields `[]` when the delimiter matches the empty string and
  `[""]` otherwise (`split("", ",")` is `[""]`, `split("", \(d*))` is `[]`).
  The Python-shaped whitespace form `split(str, null)` — runs of whitespace,
  outer whitespace stripped — has no ECMAScript analogue and is retained.
  Deliberation in the
  [C18 record](../vibe/Lambda_Semantics_Formal2.md). [S1.11, LR09-8]

### S17.2 The system-function namespace

- **S17.2.1** **System functions live at `lambda.sys.*`, and the prelude
  imports them unqualified.** `len`, `sum`, `print` and their siblings are
  members of one built-in module; an implicit prelude import makes them
  available with no qualification, so ordinary code is unchanged. The
  qualified spelling addresses the same registry row — there is one owner of
  the builtin name list, not a parallel table. [D9.3.4]
- **S17.2.2** **`lambda.sys.f` is the escape from a shadow.** Where a module
  shadows a system function under S12.3.7, the qualified spelling still
  reaches the builtin: `let sum = 5` leaves `lambda.sys.sum(xs)` working.
  It needs no new syntax — it is an ordinary member access
  on an imported module (S12.3.3v2). The **`lambda` namespace root is
  reserved**: it may not name a binding (S16.10.1v2), so the escape can
  never itself be captured — unlike Python's shadowable `builtins`.
  Qualification is unnecessary for the reserved core (`int`, `string`,
  `type`), which S16.10.1v2 already makes un-shadowable. [S12.3.7, D9.3.4]

### S17.3 Process information

- **S17.3.1v2*** **`~proc.argv` and `sys.proc.self.argv` read the same argument vector.**
  The `argv` member of the current process (S2.4.8)
  returns an array of the live command-line strings after Lambda's startup
  option filtering, beginning with the executable name; a subcommand and
  script path remain in their command-line positions when present.
  [Lambda_IO_Sysinfo §2; IL2-I25]

### S17.4 String search positions

- **S17.4.1** **A text search result uses its source's code-point index
  domain.** The `index` field of every `find` match in a string or symbol,
  whether from a literal or a pattern, is its zero-based start position, compatible
  with `index_of`, string subscripts, and `slice`: `find("éabc", "abc")[0].index`
  is `1`. UTF-8 byte offsets are internal only. [S2.5.8, S7.2.1, C15b.1]

### S17.5 Sized integer conversions

- **S17.5.1** **Sized integer conversions use the type names as callable
  constructors.** The spellings are `i8(x)`, `i16(x)`, `i32(x)`, `i64(x)`,
  `u8(x)`, `u16(x)`, `u32(x)`, and `u64(x)`. `i64(x)` is the sole signed
  full-width conversion spelling.
  [S2.1.1v4, Type_Int_Sized §1 decision 5, IL2-I11]

### S17.6 String replacement

- **S17.6.1** **`replace` steps through matches as ECMAScript
  `String.prototype.replaceAll` does, and inserts its replacement
  literally.** With a pattern, one left-to-right pass replaces every match: a
  match consumes its span, and after an empty match the search advances one
  code point, so an empty match right after a non-empty one is replaced too
  (`replace("aab", \("a"*), "-")` is `"--b-"`), and an empty subject holds
  one empty match (`replace("", \(d*), "-")` is `"-"`). The replacement is
  literal text: neither `$&` nor `\0` means the match, since patterns have no
  captures yet (SO32). The `limit`, `last` and `ignore_case` options choose
  among the same matches; they never change how matches are found or what
  replaces them. `find` reports the same matches, so every match `replace`
  replaces is one `find` returns. [S17.1.1, S17.4.1; SP21]

### S17.7 Letter case

- **S17.7.1** **Case-insensitive matching folds by Unicode simple case
  folding**: each code point folds to one code point, the same in every
  locale, as ECMAScript regular expressions fold under the `u` flag. So `ẞ`
  matches `ß` and the Kelvin sign matches `k`, while `ß` does not match `ss`
  and `İ` does not match `i`. One rule serves every path: under `ignore_case`
  a literal needle, a literal-only pattern and any other pattern fold alike.
  A match keeps its length in code points, and `find` reports it in its
  source's text and index (S17.4.1). Folding does not normalize: a
  precomposed `é` and `e` with a combining accent stay different. *Why: it is
  the folding regex engines implement; full folding (`ß` ↔ `ss`) changes
  lengths, which no regex engine supports and which would leave a match's
  span undefined.* [S17.4.1, S11.1.2v4; SP22]
- **S17.7.2** **`lower` and `upper` map by Unicode full case mapping**, the
  same in every locale, as ECMAScript's `toLowerCase` and `toUpperCase` do. A
  mapping may change the length (`upper("straße")` is `"STRASSE"`,
  `lower("İ")` is `"i̇"`), and a capital sigma lowercases to a final `ς` at the
  end of a word (`lower("ΣΑΣ")` is `"σας"`). The result keeps its source's
  kind: a symbol maps to a symbol. Mapping is not folding: case-insensitive
  matching follows S17.7.1, not `lower(a) == lower(b)`. [S17.7.1; SP23]

### S17.8 Option maps

- **S17.8.1*** **An option name a system function does not define is a
  compile-time error where the compiler can see it, and a run-time warning
  otherwise.** Where the options argument is a map literal, every field name
  written in it is checked against the function's options and an unknown one
  is an error. Where the options reach the call as a value — a variable, a
  spread, a map built from data — an unknown name is ignored: the call
  proceeds as if the field were absent, and a warning is issued. This is the
  convention for every system function that takes an options map; `start`,
  whose options are a compiler-recognized literal (S13.1.1v3), is its
  compile-time arm. *Why: a misspelt name in a literal is a bug the compiler
  can catch for free; a map that arrives as data may carry fields meant for
  someone else, and failing the call over them would make shared option maps
  unusable.* [S13.1.1v3; GRP28]

---

## Appendix A — Implementation Footnotes

Status of `*`-marked rulings as of 2026-08-24. Conformance plans:
[`Lambda_Impl_Error_Handling (done).md`](../vibe/impl/Lambda_Impl_Error_Handling%20(done).md),
[`Lambda_Impl_Error_Rework (done).md`](../vibe/impl/Lambda_Impl_Error_Rework%20(done).md),
[`Lambda_Impl_Int_Total (done).md`](../vibe/impl/Lambda_Impl_Int_Total%20(done).md),
[`Lambda_List_Fixes (done).md`](../vibe/impl/Lambda_List_Fixes%20(done).md).

| Ruling | Status |
|---|---|
| S10.1.2v7, S10.1.6v3, S14.3.5 | Per-line mapping and filtering of live stdout work on both macOS execution tiers. The deferred callback retains its lexical captures across procedure returns. [Shell piping](../vibe/Lambda_IO_Shell_Piping.md#mapping-and-filtering-stdout-by-line) |
| S14.3.6v2 | Revised 2026-11-25 to include outer arrays. Lists, arrays and shell value streams feed process stdin on both macOS execution tiers. Value-stream encoding is incremental. [Shell piping](../vibe/Lambda_IO_Shell_Piping.md#sending-lambda-items-to-stdin) |
| S14.3.4 | The macOS CLI reports any unexpected stage failure. The programmatic completion API for retrieving ordered stage statuses remains open. [Shell piping](../vibe/Lambda_IO_Shell_Piping.md#execution-and-completion) |
| S10.1.2v6, S10.1.4v2 | Ruled 2026-11-24. Live stdout and local path sinks work on both macOS execution tiers. Explicit `output` supports append and atomic replacement for live stdout. [Shell piping](../vibe/Lambda_IO_Shell_Piping.md#writing-stdout-to-a-file) |
| S2.4.8, S10.1.2v5, S10.1.6v2, S17.3.1v2 | The seven context roots and escaped references work on interpreter and JIT. Forced-GC fixtures and the Lambda baseline pass on the host. The no-sysinfo and non-host profiles need further qualification. [Path implementation plan §6](../vibe/impl/Lambda_Impl_Path_Node_Access.md#6-named-context-roots-word). |
| S2.4.1v3, S2.4.2v6, S2.4.3v4, S2.4.4v2, S2.4.5v6, S2.4.6v2, S2.4.7v2, S8.2.1v5, S10.6.1v3, S16.9.4v2 | Decided 2026-11-18. Concrete local file access, escaped provider references and node-relative path subscripts work on interpreter and MIR. The implementation plan tracks migration and qualification. Earlier path results below cover the previous semantics. [Implementation plan](../vibe/impl/Lambda_Impl_Path_Node_Access.md). |
| S4.2.5 | **Partially implemented; audited 2026-11-17.** Core scalar domain outcomes already remain numerical. Decimal rounding, NaN-aware reductions, sign, and checked vector input classification still need changes. All 66 focused observations agree between interpreter and JIT; these observations include the defects. [Audit](../vibe/impl/Lambda_Impl_Numerical_Query_Conventions.md). |
| S7.1.2v2, S7.10.7 | **Implemented 2026-11-17.** Runtime input rejection, nullable result relations, error-flow effects and fused find counts are migrated. Sixty focused interpreter/JIT/GC runs pass; valid empty results and error operands retain their contracts. [Qualification](../vibe/impl/Lambda_Impl_Numerical_Query_Conventions.md). |
| S3.1v2–S3.5, S7.5.3v2, S7.9.2v3 | **Implemented 2026-10-16 on interp, jit and auto.** Logical operators and `if` preserve the original encountered error and skip unselected operands/arms. `or` retains error types and acknowledges no hard channel. Item-returning operator helpers preserve diagnostic payloads; native scalar paths remain available when proven safe. Reference docs and intentional package/fixture recovery sites use explicit handlers. Collection-predicate and procedural-loop failure boundaries remain open (TE-22); sorting is retained. Record: [TE-22](../vibe/Lambda_Design_Type_Enforcement.md#te-22--errors-have-no-truth-value-decided-2026-10-16-user), [C2.4](../vibe/Lambda_Semantics_Formal.md#c24-errors-have-no-truth-value-2026-10-16--supersedes-the-error-part-of-c2). |
| S5.1.1v2–S5.1.2v2, S5.1.4v3–S5.1.5, S5.5.1v2, S5.6.1v2, S6.1.2v2, S10.2.2v2 | **Scalar and recursive comparison core implemented 2026-10-16.** Language equality/inequality, direct identity comparison and magnitude comparisons preserve error Items. Deep equality visits aliased content and captures, stops at decisive mismatches, and retains visited error possibilities in inference. Existing physical map traversal is transitional; canonical traversal, competing-error selection, collection consumers and element-wise error shapes remain SO50. Total sorting is unchanged. Record: [C8.8](../vibe/Lambda_Semantics_Formal2.md#c88-comparisons-preserve-errors-recursively-2026-10-16-user). |
| S11.5.5 | Offset decoding, inline fixed arrays and trailing counted arrays implemented on 2027-01-01. |
| S11.5.6, S11.5.7, S11.5.8 | Implemented on 2027-01-01 for buffer records, named parts and the labeled byte grammar subset. |
| S11.5.1v2, S11.5.2, S11.5.3v3, S11.5.4 | **Fixed-record/native P2 profile implemented 2026-10-15 on interpreter and MIR Direct.** Fixed byte layouts, nested records, lazy native references and counted native spans use separate `& {…}` metadata. Versioned bindings reject mismatches; native spans check count/extent contracts and implement the ratified empty/absent distinction. Byte spans return owned copies. Native projections reject writes and stale structural reads. Offset references, serialization and binary predicates remain outside the profile. [PDF P2 progress](../vibe/impl/Lambda_Impl_PDF_Output_Phase2.md#11-p2-native-reference-binding-progress-2026-10-15). |
| S11.1.2v4 | **Implemented 2026-10-09 on interp, jit and auto.** The production lexer recognizes quoted class escapes only inside the shared island; the type-pattern resolver checks every quoted fragment and resolved reference for one consistent domain, rejecting mixed and wildcard-only islands. Literal-only string and symbol islands retain ordinary literal-union identity. Lowering and canonical printing preserve quotes and domains, including named symbol literal unions; string search refuses symbol-domain operands. The reference grammar and executable corpus use the new surface. Fixtures `pattern_quoted_classes.ls` and `negative/semantic/pattern_*.ls` cover fragment repetition, one-pass ordinary escapes, references, ranges, complement, wildcards, contracts and value-run separation. Syntax gates: C 411/411, Tree-sitter 397/397. Design and validation: [String Pattern SP24](../vibe/Lambda_Design_String_Pattern.md#appendix-a--implementation-history). |
| S2.4.1v2, S2.4.2v5, S2.4.3v3–S2.4.4, S2.4.5v2, S10.4.1–S10.4.3, S10.5.1–S10.5.3 | Implemented for the current path/name scope on 2026-08-19, with the S2.4.3v3 spelling re-verified on 2026-08-28: maximal namespace-qualified element/attribute names, the undelimited relative-path element child `<svg \.rect>` (no `;`, no comma), logical `/.a`, relative `\.a`, absolute `file./.a`/`file.host.a`/`http.host.a`, root `./`, parent `.~~`, contextual `~~`, typed key operations, and interpreter/MIR Direct occurrence carriers. **S2.4.2v5 conformant as of 2026-09-21** (JIT and interpreter identical): the bare roots `/` and `\`, and `\` prints as the empty relative path; integer first keys `\.1` and `/.1`; index steps (`/[1]` ≡ `/.1`, `\[1]` ≡ `\.1`, `p[k]` ≡ `p.k`, numeric keys normalized through S8.2.1v4); key steps throughout a path literal (`\[1].name` is `\.1.name`, `\.a['name']` is `\.a.name`); integer steps after `.`, `\`, `./`, `~~` and `.*` (`\.1.2`, `file./.1`). `\.` alone and `.[` anywhere are E100. Broken path lines were checked against S16.1.1. That day's probe defect, `\.1.x` evaluating to `file./`, is fixed ([Type_Path §10.1](../vibe/Lambda_Type_Path.md)). Fixtures: `path_roots_steps.ls`, `path_line_continuation.ls`, `path_index_capture.ls`, `member_int_steps.ls`, `proc/return_relative_path.ls`, and four negative syntax fixtures. S16 harnesses: C parser 197/197, reference grammar 180/180. Lambda baseline 3632/3633; the one failure is an unrelated JS trace-parser test. Still deferred: the default resolver qualifies logical roots to local `file./`, and generalized immutable mount tables, remote transport, network hostname discovery, and S8.2.1v4 key normalization outside path subscripts are not built. |
| S4.8.1 | Float printer is not yet shortest-round-trip (`0.1 + 0.2` prints `0.3`). |
| S5.3.1 | `ArrayNum ==` is representation-sensitive in known cases — ruled a bug; also gates the data-processing engines (P0/FC8). |
| S5.4.3 | Element `==` defect (map-cast layout bug) — priority fix in the C8.5 bug list. |
| S1.4v2, S2.5.3v3, S7.4.6v3, S7.6.1v9, S9.1.3v2–S9.1.4v2, S9.1.7v2, S12.1.2v3–S12.1.3v2, S16.4.3v4, S16.6.5v2, S16.6.7v3–S16.6.9v2 | **Parent-fn local-state/capture extension qualified 2026-11-02: Lambda/input baseline 8520/8520; C/CST parsers 444/444 and 430/430.** Interp/jit/auto preserve fn call colour, functional collection, local control and creation-time snapshots. Indexed confinement follows aliases, aggregates, assignments, transitive captures and fixed-point known-call summaries (including variadic forwarding). Confined nested pns share actual precisely rooted parent homes in T0/MIR; pure capture boundaries, escaping ancestors, cycle backedges and unknown retention require snapshots. Captured writes of escaping fn-owned state are rejected. Function-equality observations and native sibling-home/GC tests verify sharing without invoking pn from fn. All 15 local-state fixtures match interpreter/JIT with zero fallback. The full sweep has the same nine base-controlled mismatches; the implementation record includes exact counts and broader-check failures. SO51, legacy pn-parent capture debt and unrelated error/handler changes retain separate status. [Implementation record](<../vibe/impl/Lambda_Impl_Function_Local_State (done).md>). **Follow-up:** comma-declared vars now use the ordinary mutable binding/home path; decomposed aliases carry escape flow, COW ownership and fresh loop homes. Mutable callable literals retain per-activation ownership, and empty statement blocks keep their existing result without list allocation. Final follow-up baseline **8533/8533**; all **222** release benchmark comparisons meet the predeclared 5% and 0.1 ms budget, with identical output. Qualification: [decomposition](<../vibe/impl/Lambda_Impl_Function_Local_Decomposition (done).md>), [benchmark migration](<../vibe/impl/Lambda_Impl_Function_Local_Benchmarks (done).md>). |
| S5.5.1 | Function self-equality defect open; normalized-AST hash awaits `compile()` (S15.3). |
| S8.3.1v3 (element arm) | **Conformant as of 2026-09-03 (USER ruling).** `fn_len`'s element arm and the JIT's `fn_len_e` both answer attribute count plus content-item count, so `len(<e a:1, b:2, "t">)` is 3 and equals what `for (x in e)` walks — attribute VALUES first, then content items. Structural and nominal elements no longer disagree, and `len_iter_law.ls` pins the law. The child axis it displaced is now spelled **`content(e)`** (2026-09-04, USER): a read-only ARRAY VIEW that shadow-copies the element's items pointer and length without copying the slots, so `len(content(e))` is the child count and `content(e)[i]` the child walk. See [LR09-9](../vibe/Lambda_Issue_Ledger.md) for the ruling, the rejected `e.content` / `size(e)` spellings, and the migration. Baseline 4090/4090, GC stress 93/93. |
| S8.2.3, S12.3.3v2 | **Conformant as of 2026-09-03**, with one deliberate substitution. `lambda_object_member` is the single resolver for both member lanes — the ANY lane (`fn_member`) and the static lane (`item_attr`), which previously diverged: a bare `obj.m` bound on one and read `null` on the other. It resolves the key domain, then the type's own methods, then the base chain; `lambda_object_find_method` is the one walk. A bare `fn` method now yields a receiver-captured closure on both tiers (T0 binds through the new `interp_bind_object_method` seam, since an un-JITted method has no `compiled_fn`), and `obj["m"]` resolves identically to `obj.m`. `len`, `in`, `at` and the projections were already key-domain-only and are unchanged. **Gap:** S12.3.3v2 rules a bare `pn` method reference a compile error; it is not rejected at all today. The rejection cannot live in the runtime member lane — MIR lowers a `pn` method *call* by lowering its callee through that same lane, so refusing there makes the call a silent no-op on the JIT tier. It needs an AST flag plus a validation point in build_ast, which alone can tell a bare reference from a sanctioned callee. Tracked as [LR02-18](../vibe/Lambda_Issue_Ledger.md). Fixtures: `test/lambda/object_method_value.ls`, `object_method_receiver.ls`, `proc/object_method_write.ls`; baseline 4082/4082. |
| S2.1.1v4, S2.1.3v2, S2.1.4, S2.1.5, S5.4.2v3, S6.2.2v3, S11.3.1v2 | **Conformant as of 2026-09-03; S2.1.3v2's inheritance clause since 2026-09-25.** A derived object type had taken its kind from its own content section, so `type U : B { extra: int }` under an element-kinded `B` built maps and `type V : P { string* }` under a map-kinded `P` built elements; a derived type now keeps its base's kind and inherits its content pattern unless it declares one (OB7), and content on a map-kinded base is a compile error (OB17). Nominal-ness is a property of the type descriptor, carried by a `TypeNominal` record allocated once per declaration and cached by an `is_nominal` base flag (D3.1.1, D3.1.1). A nominal value wears its DECLARED structural kind, so an attribute-only type yields maps and a type with a content pattern yields elements, and `is object` / `is map` read as the independent axes S2.1.1v4 rules. Nominal sameness is record identity rather than name equality, so two modules' `Point`s stay distinct while every shape grown from one declaration still answers `is T` — which is also what makes S2.1.4 part 3 work: an undeclared field grows the shape and the grown shape points at the same record. The object TypeId is gone from the enum entirely; `object` survives as a TYPE matched by pointer identity. Fixtures `test/lambda/object_nominal.ls` and `proc/object_open_instance.ls`; baseline 4085/4085, exact tier parity, stable under forced GC. Still open: schema-driven input producing objects (S2.1.3v2), and the S12.3.3v2 bare-`pn` rejection tracked as [LR02-18](../vibe/Lambda_Issue_Ledger.md). |
| S2.1.1v2, S5.4.2v2, S6.2.2v2, S8.1.2v2, S8.2.1v4, S8.3.1v3 (object arm) | **Shipped state under the superseded v2 rulings (2026-09-03).** `entity` is retired from all three keyword tables (C lexer `base_types`, `grammar.js` `_base_type_kw`, `is_type_keyword`) and the reference grammar is regenerated; `let entity = 1` is now legal, where it was `error[E201]`. Objects carry content (D3.1.1 — `Object` is an alias of `struct Element`) and conform across the whole surface: `len` is attributes + content, `in`/`at` walk attribute values then children, an IntKey subscript selects a child, equality is nominal type + unordered attributes + ordered content, ordering is type name then attributes then content, both clone paths copy content, and printing emits round-trippable `<T a: 1, "child">`. Three pre-existing defects were fixed on the way: `item_keys` had NO object arm, so `for (v in obj)` yielded nothing while `len(obj)` reported the field count; object equality compared attributes only, so two objects of DIFFERENT nominal types with matching fields compared equal; and ordering likewise ignored the type name. Fixture `test/lambda/object_content.ls`; baseline 4083/4083, exact tier parity. |
| S2.1.3 (v1, shipped state; superseded by S2.1.3v2) | **Partially implemented 2026-09-03.** Content patterns, the `<T attrs, content>` literal on both tiers, content-pattern inheritance, and tag-name output (markup formats emit `<TypeName …>` via the shared element handler; JSON keeps its `"@"` type key and gains the element `"_"` content key) all work. **Not implemented:** schema-driven input — `input(doc, schema: …)` and a document declaring its own schema still yield structural elements, never objects — and object construction from a schema is unverifiable end-to-end today ([LR13-9](../vibe/Lambda_Issue_Ledger.md#lr13-9)). The **content-arity check is no longer missing**: `validate_against_element_type` enforces `content_length` (`validator/validate.cpp`, both the fast verdict and the reporting path), and since the flip a content-bearing nominal type wears `LMD_TYPE_ELEMENT` and so dispatches into it. Validator tests now load, parse type annotations, and register direct-parser type declarators; the `validate` CLI reaches real validation for the shipped `schema_comprehensive.ls` + `test_data_valid.json` pair instead of failing root lookup. That pair currently reports its independent `element`-versus-`map` mismatch. LR13-3's root-*selection* policy remains open, and these targets still sit in `test-lambda-full`, not `test-lambda-baseline`. |
| S5.1.4v2, S9.1.5v2, S10.4.3v2, S10.5.3v2 | **Ruled 2026-09-03, not implemented.** No container carries a node identity and no `===` exists; the DOM package compares wrappers structurally (`test/lambda/proc/dom_api_core.ls`). The carrier, the id-preserving operation set, and the universal addressing scheme are open (SO39, DO25). |
| S6.1.1 | String ordering compares the full byte spans, including NUL (S2.5.9v2). The invalid-comparison paths need separate qualification. |
| S6.2.1 | `sort()` coerces to float (`sort(["b","a","c"])` → `[nan,nan,nan]`); total order not implemented in `sort`/`order by`. |
| S7.1.1v3, S7.1.3v3 (pre-unification qualification) | Core computed array/map/element reads now return `null` for invalid keys and writes return the hard `ItemError`/`T^` channel; typed-array and mask paths share the same checked key boundary. A broader access-site audit remains for specialized editor/host surfaces. Slice-offset rules (RF3D) landed with regression tests. |
| S7.2.2–S7.2.4 | `last` keyword, `limit last N`, and `{limit:}/{last:}` options not implemented; ArrayNum negative-index audit outstanding. |
| S7.3.1 | Strict null propagation + `skip_null` option pending. |
| S7.4.2v4, S11.4.2v3 | **Implemented and callers qualified 2026-11-03.** Both parsers reject typed carets; ordinary unions alone specify particular errors and `T^` retains its broad union meaning. Both tiers derive error/ABI metadata from the complete outcome. S11.4.6v4 normal conversion, array certification and record reification are qualified, including invocation-selected types. Gates: Lambda **6,456/6,456**, diagnostics **321/321**, focused tier/GC **288/288**, MIR emission **282/282**. [TE-13.3 status](../vibe/Lambda_Design_Type_Error_Handling.md#typed-caret-retirement). |
| S7.4.1v2–S7.4.2v4, S7.4.5v2–S7.4.6v3, S7.5.1v6, S7.5.3v3–S7.5.5, S7.6.1v9, S7.6.3v3, S7.6.5v4–S7.6.6v6, S7.1.3v3, S11.4.2v3, S12.1.4v4, S12.3.4v2 | **Core implemented and callers qualified 2026-11-03.** Raised and returned ordinary errors cross the same complete contract. Acknowledgement follows receiver admission through composition, joins, callbacks, handlers and callable pipes; overwritten outcomes require acknowledgement. Deferred return checks contribute an ordinary call outcome without weakening the declared target; tail forwarding preserves admission. Gates: Lambda **6,456/6,456**, diagnostics **321/321**, focused tier/GC **288/288**, MIR GC **352/352**. Mutation and system-fault boundaries remain separate. Fn-local explicit control is qualified separately above. [TE-13.2 status](../vibe/Lambda_Design_Type_Error_Handling.md#ordinary-error-unification). |
| S7.5.5v2 | **Implemented 2026-11-24.** An escaping store error participates in ordinary caller acknowledgement. A forward call whose unacknowledged result would be overwritten fails with E228 on interp/JIT/auto. Confirmed capture, handling, propagation and local containment. [LR12-27](<../vibe/Lambda_Issue_Ledger (fixed).md#lr12-27>). |
| S7.4.4 | **Partial, updated 2026-10-29 on interp, auto and jit.** Owned error values retain code, message, wrapped `.source` and source coordinates. Deferred boundary failures now retain their admission site ([LR10-15](<../vibe/Lambda_Issue_Ledger (fixed).md#lr10-15>)); legacy sentinels never read ambient `last_error` ([LR10-14](<../vibe/Lambda_Issue_Ledger (fixed).md#lr10-14>)). Integer conversion, formatted runtime producers and parse/format cleanup return owned diagnostics. Residue: opaque compatibility sentinels retain stable generic members rather than operation-specific metadata. Fixtures: `error_members.ls`, `ledger_error_payload.ls`, `ledger_boundary_location.ls`, `negative/runtime/ledger_parameter_site.ls`. |
| S7.5.6, S7.6.8–S7.6.9; S7.5.1v6, S7.6.1v9–S7.6.2v5, S7.6.5v4–S7.6.6v6; S10.1.7v4, S16.2.2v3, S16.2.6v2, S16.4.3v4 | **Partial, M1 implemented 2026-11-02.** Both parsers and execution tiers implement combined fallback and named/qualified filtered chains with conservative residual types. Selection, laziness, exact caret subjects, fresh chained errors, and GC are qualified. M2/M3 implement ordinary-error acknowledgement, including classification consumers; M8 caller qualification passes Lambda 6,456/6,456 (2026-11-03). Filtered system-fault policy remains open. [M1 qualification](<../vibe/impl/Lambda_Impl_Type_Error_Handling (done).md#m1-handler-outcomes>). |
| S7.6.1v9 | **M1 implemented 2026-11-02.** Procedure success/recovery values are preserved in bindings and block results; fresh recovery errors remain ordinary outcomes. The retired success arm is removed. Normal, suspending, nested, and forced-GC cases are qualified on interp/jit/auto. [M1 qualification](<../vibe/impl/Lambda_Impl_Type_Error_Handling (done).md#m1-handler-outcomes>). |
| S7.6.2v5, S7.6.6v6, S10.1.7v4, S16.4.3v4 | **M1 implemented 2026-11-02.** Both parsers reject the retired suffix, including across lines. AST/runtime success-arm state is removed, callers migrated, and named-filter/combined-fallback braces follow the introducer-line rule. Reference carets distinguish handler bodies from propagation. [M1 qualification](<../vibe/impl/Lambda_Impl_Type_Error_Handling (done).md#m1-handler-outcomes>). |
| S7.6.7v5 | **M1 implemented 2026-11-02.** Procedure handlers yield values in receiving and final-result positions before and after suspension. Explicit control targets and the existing procedure fault boundary are retained; focused tier/GC qualification and existing concurrency fixtures cover the change. [M1 qualification](<../vibe/impl/Lambda_Impl_Type_Error_Handling (done).md#m1-handler-outcomes>). |
| S7.7.1v3, S7.7.2v2, S7.7.4v2–S7.7.7v4, S11.4.1v5, S11.4.6v4, S11.4.7v3, S12.2.1v3, SI14v3 | **Core implemented and callers qualified 2026-11-03.** Deferred initializer/reassignment checks warn with E241, bind/store the admitted value or validation error, and continue. Effective outcomes survive writes, joins, aliases, captures and borrow publication; native lanes require discharged error/null and normal-kind proofs. Error unions apply ordinary normal admission. Known incompatibility remains strict; field/element stores keep their contract. Gates: Lambda **6,456/6,456**, focused tier/GC **288/288**, native admission **55/55**, MIR GC **352/352**. Public validation-expression spelling and dedicated typed-loop admission remain separate design follow-ups. [Implementation qualification](<../vibe/impl/Lambda_Impl_Type_Error_Handling (done).md>). **Qualification scope:** production T0/MIR Direct; experimental Lambda MIR MVP adaptation is deferred ([LR01-22](../vibe/Lambda_Issue_Ledger.md#lr01-22)). |
| S7.7.3–S7.7.4, S7.7.6 (prior containment qualification) | **Historical qualification, 2026-10-31. Initializer/reassignment skipping and retained-old-variable behavior are retired by S7.7.2v2/S7.7.4v2 and replaced by M2/M3 continued outcomes (above).** Deferred declaration/reassignment failures end the declaring block, including iteration-local and comma-separated bindings; parameter admission failures are call values; checked assignments/stores report their skipped tail and retained/partial state. Inferred record calls retain error values, including later caller effects. Fixtures `proc/ledger_containment.ls`, `ledger_parameter_result_site.ls`, prior `proc/defect_value_flow.ls`, and native diagnostic coverage. **Residue:** the complete static diagnostic tiers and `for x: T in e` surface are not complete; independent proof precision and join arithmetic remain [LR12-24](../vibe/Lambda_Issue_Ledger.md#lr12-24). Qualification: [containment follow-up](<../vibe/impl/Lambda_Impl_Ledger_Containment_Followup (done).md>). **2026-11-03 TCO follow-up:** the reachable rejected-argument join preserves its boxed call error; `negative/runtime/tco_argument_error_*.ls` retain their prior T0/MIR/auto and forced-GC qualification. The merge uses the shared admission join to retain reachable rejected-argument outcomes (S7.7.3/D8.2.6); current merge checks are recorded separately. |
| S7.8.1 | **TE-17 lane gating built 2026-09-27** on the D7.1.3 fact: a defect-capable call's value, and a member, element or arithmetic result of one, never enters a native lane, and a literal slot fed by one is boxed on both tiers. **2026-10-31:** checked `int[]` stores reject a mismatched value before publishing it and report retained partial state; inferred record calls and fields preserve error joins (`proc/ledger_containment.ls`, interp/auto/jit and forced/poisoned GC). Independent proof precision and join-arithmetic tuning remain [LR12-24](../vibe/Lambda_Issue_Ledger.md#lr12-24); this qualification does not audit every raw construction/setter API. |
| S7.10.5v2 (v1 residue) | RF5 audit: several vectorized ops return generic arrays where typed `ArrayNum` is required; a few error-channel violations open (`query`, `url_resolve`, invalid `push`/`splice`). |
| S7.1.1v3, S7.10.5v3 (numeric functions, unary operators) | **Conformant as of 2026-09-23 (USER ruling), both tiers.** A `null` argument makes a numeric function's result `null` -- `math.*`, `abs`/`round`/`floor`/`ceil`/`trunc`/`sign`, the scalar `min`/`max` pair, `clip` and `**` -- and so does the unary `-`/`+`; every one of them had returned `error`. The JIT's native libm, rounding and unary lowerings now test the argument's lane null: they had computed on the sentinel's bits, giving NaN for a `float[]` read out of range and, for an `int[]` read, the routine applied to 0.0 (`math.sqrt` gave 0, `-a[i]` gave -inf). `a[i] / 2` on an `int[]` read is null, not 0; a nullable float result boxes as null wherever it escapes (it printed as NaN, typed `int`); and a failed reassignment into a declared `float` was reported naming the binding on both tiers (prior S7.7.4 behavior, superseded by S7.7.4v2). A `REAL_TO_FLOAT` sys-func result is typed `float` only when every argument is real (`math.pow(2, [1, 2])` had been typed `float` and unboxed as NaN). Fixtures: `proc/null_numeric_propagation.ls`, `negative/runtime/null_numeric_reassign_float.ls`. **Residue:** an untyped binding of a nullable float result (`let x = v[i] + 1.0`, or `var t = 0.0` reassigned `t + v[i]`) still loses the null on the JIT, because arithmetic inference drops D2.4.3's `?` and nothing marks the binding's lane nullable. |
| S7.11.4 | Exec recovery implemented on POSIX. **Blocking hazard H1**: batch mode overwrites the stack-overflow handler, so fault capture differs between batch and standalone runs. Windows SEH never exercised. |
| S8.2.1v4, S8.2.2v3, S9.1.6 | Core MIR Direct and AST-interpreter computed access now enforce fixed array/map/element key domains (the v4 object face is not built — see the S2.1.3v2 row), including exact integral float/decimal normalization, empty-string names, and no array-to-map promotion. VMap additionally admits its two canonical NameKey/IntKey classes and rejects fractional/poison keys. Specialized editor/host access sites still need the same audit. Empty-string map keys are semantically valid and round-trip through JSON; since 2026-09-30 every key walk (`for … in`/`at`, host VMap/VElmt keys) yields the empty name as `symbol.empty`, so `len` and iteration agree (`test/lambda/symbol_empty.ls`). `at` membership now conforms: `1 at [10,20,30]` is false, matching S8.2.2v3 (this row previously recorded it as still true). |
| S8.2.2v6 | **Core namespace integration implemented 2026-10-29; format scope remains partial.** Qualified source symbols, map/element fields, XML scope resolution, Input copies, iteration and editor rebuilds retain resolved namespace plus local name; aliases agree and global keys remain distinct. XML round trips preserve identity. Mark has no ruled namespace-URI encoding and its round trip remains a reproduced gap under [LR03-40](../vibe/Lambda_Issue_Ledger.md#lr03-40). Existing namespace-reflection and prefix-policy questions remain deferred. [Implementation and qualification](<../vibe/impl/Lambda_Impl_Ledger_Names_Presence_Followup (done).md>). |
| S8.1.3 | **Conformant as of 2026-08-24.** The paired `at` form bound both names to the key (a silent wrong answer); fixed in `build_ast`, one fix covering both tiers. Full record: [LR02-R9](../vibe/Lambda_Issue_Ledger.md). |
| S8.1.1v2, S8.1.2v3, S8.1.3v2, S8.2.2v6, S16.10.1v3 (the `of` axis) | **Ruled and implemented 2026-10-12, both tiers identical.** `of` is a third membership operator (`fn_of`) and for-binding axis in the C parser, the reference grammar and the procedural `for` statement; the loop walk reuses the `LOOP_KEY_INT` filter the typed index already had, and a contradicting index annotation is a compile error. The VMap arm of `at` was tightened to names only, matched by contents (`1 at map([1, "one"])` was true, `'a' at` it false). Fixture `of_axis.ls` (both tiers), negative `for_of_axis_conflict.ls`; S16 reference-grammar harness 397/397; whole-corpus compile scan unchanged (187 pre-existing failures, none new); Lambda baseline 6726/6731 with the five failures environmental (locale, unlinked corpora). **Residue:** a VMap's `IntKey` entries are walked by no axis — its `keys` vtable yields hash-strings (Type_Vmap, *Iteration*) — so `for (i of vmap)` is empty while `i of vmap` answers; the gap pre-dates `of` (`for (k, v in vmap)` shows the same strings). Record: [C22](../vibe/Lambda_Semantics_Formal2.md). **Follow-up 2026-10-12:** the MIR tier binds an `of` position natively, as fast as the `while` loop it replaces; nested sources honour their axis on the JIT tier ([LR07-R13](../vibe/Lambda_Issue_Ledger%20(fixed).md#lr07-r13)); package and benchmark workarounds were rewritten to `of`. |
| S8.3.2 | Streams (and hence stream `len`) not implemented. |
| S9.1.3, S9.1.4, S9.2.2–S9.2.4 | COW Stage 1 landed (`let`-finality real for Array/Map/Object/Element/VMap — **and, as of CW32v2 2026-08-29 on `nm-impl-work`, for plain ArrayNum**: binding aliases are O(1) mark-and-share, the eager bind clone is retired, marked roots' lane stores consult the shared bit once per store, and mask writes go through a preparing wrapper; fixture `cow_arraynum_alias.ls`, exact tier parity; mutable write-through views deliberately excluded — open/todo). Stage 2 pending: exclusivity checks (faces 1+3+4 landed, face 2 unreachable behind `E229`), capture-assignment compile errors, view-borrow confinement. The **module-`var` half of S9.2.4 needs no work** — it is vacuous by construction (S9.2.4v2); only the view-state half is outstanding. `var` params parse and mutate the caller's value today, but a *plain* param does so too — the snapshot half of S9.1.3 is **UNCONDITIONAL since the 2026-08-29 flip** (escape hatch retired; `is_proc_param` deleted) (CW29, COW doc §11.9; current tree): both tiers snapshot mutated plain params — flat, nested-path, and array writes all stay local (fixture `cow_param_snapshot.ls`); `var` is the sole write-through construct. Migration outcome: the 88-script sweep ceiling collapsed to **13 actual reliance sites** (7 ABI-pinning proc tests, 6 benchmarks — the SOM PRNG/out-param idiom), all migrated to `var` with goldens unchanged. **Mutated place-copy binds mark their value** (`var row = m.rows[i]` followed by a write through `row` is a true S9.1.2 snapshot on both tiers: the first write detaches), closing the get-modify aliasing half of C4.1; an UNMUTATED place copy stays a borrow — observationally identical to a copy (P6) — and expression-position reads still borrow, unobservable since no write occurs through an unnamed temporary. With CW32v2 landed, ArrayNum-through-plain-param snapshots too (probed both tiers); the residual write-through is only the declared typed-array *native-witness* path, whose raw pointer feeds a native body. |
| S9.2.3 | **Implemented on both tiers (CW30, 2026-08-29; on worktree branch `nm-impl-work`, pending merge).** The decision is compile-time and tier-shared (`AstLoopNode::snapshot_collection`, computed once at for-node completion): only a loop whose source roots at a mutable binding AND whose body may write that root pays — a head share-mark plus, in MIR, an independent rooted handle the loop walks (the call's result register, which is what dissolves the earlier register-aliasing blocker: the binding's register is free to take the detached replacement). Non-mutating loops emit nothing on either tier. Fixture: `test/lambda/proc/cow_snapshot_iteration.ls` (element write, push, map field, `var`-borrow-in-body, multi-level, clean loop) — identical output on JIT and T0; pre-change behavior was live iteration (`99` observed). |
| S9.2.4v2 (view-state half) | Not implemented — see the exclusivity row. |
| Exclusivity (S9.2 / CW §11.3) | **Two of four faces effectively hold.** Face 1 (two `var` args naming one variable) rejects via `E211`. Face 3 (path-prefix) rejects at the *conservative whole-base* granularity the design sanctions as its Stage-2 v1 — so `f(var t, var t.a)` is caught, and `f(var t.a, var t.b)` is caught too though the ruling would permit it. **Face 2 (receiver vs `var` arg) is unreachable**: a `pn` method with a `var` parameter cannot be dispatched at all (`E229`, "dynamic dispatch of a function with `var` parameters is deferred"), so the check would be dead code until that lands. The ratified path that lifts `E229` is CW33 (COW doc §11.10, 2026-08-29) — the `var`-param address ABI, under which this check becomes a slot-address compare in the callee prologue. **Face 4 closed at whole-base granularity (CW31, 2026-08-29; worktree branch `nm-impl-work`, pending merge)**: a `subview` binding records its ultimate base (`NameEntry::view_base`, chased through view-of-view), and the call-site check conflicts two `var` args sharing an effective root — overlapping subviews and view-vs-base both reject via `E211`; views of distinct bases pass. Disjoint tiles of one base also reject: the same sanctioned false positive as face 3, with the splitter ladder unchanged. Fixture: `test/lambda/negative/semantic/var_view_overlap.ls`. |
| S9.3.1 | **UNCONDITIONAL since 2026-08-29** — insertion capture is applied at the specified container insertion points on both tiers, and `LAMBDA_COW_CAPTURE` is no longer consulted. The implementation marks named values at capture sites; freshly produced containers are not marked because they have no second observer at that insertion point. Plain-parameter snapshots under **S9.1.3** are unconditional as well, with `var` remaining the sole write-through construct. Full implementation record: [LR12-R9](<../vibe/Lambda_Issue_Ledger (fixed).md#lr12-r9>). |
| S10.2.2v2, S10.2.3 | **Landed 2026-07-08; re-verified 2026-10-21.** `eq ne lt le gt ge` broadcast to bool masks and bare `< <= > >=` are scalar-only (`typed_array_mask.ls`, `phase6_elementwise_compare.ls`). Masks are consumed by `sum`, `a[mask]`, `any` and `all`; `and`/`or` stay scalar short-circuit (`m and n` is `n`); `lambda_condition_lint` warns on a mask or container in condition position. S10.2.3 is complete. **Residue:** element-wise error shapes (SO50, the comparison-core row above) keep S10.2.2v2 marked. |
| S11.1.1v3 (v2 core) | `T[]` and nested `T[][]` contracts are implemented at annotation and parameter boundaries, including scalar, sized-scalar, pointer, string, named-map, and nested lanes. Since 2026-09-23 (both tiers) ArrayNum views and N-D arrays also cross contracts with no exact packed lane (`number[]`, `float[][]`, `int?[]`, unions): admission presents their elements -- scalars, or leading-axis rows -- as a snapshot copy (S9.2.2), where it had rejected everything `is` accepted; and the JIT's `len` of an annotated N-D binding counts rows, not leaves. Fixture `proc/array_view_admission.ls`. **Counted axes enforced at typed boundaries since 2026-09-23 (both tiers):** once P5 made `T[n]` an array layer, the admission fast paths (lane, rank and certificate reuse) proved it from the leaf lane and rank alone, so `int[3]` admitted `[1, 2]` and `int[2][3]` any row count or row length. Admission now checks every counted axis first; a counted certificate re-checks the live lengths on every reuse (D4.3.3), since a push or splice changes them without a boundary, and the JIT no longer elides a counted contract's boundary on the strength of a binding's or record field's declared type. Fixtures `negative/runtime/array_count_*.ls`, `type_counted_rank.ls` §5. **Residue:** a record whose field is counted keeps its trusted shape across a push through that field, so a later record boundary admits the stale length (both tiers); whether such a push should itself raise (S7.8.1) is unruled. General structural array-pattern composition and the `is [T]` inline parse crash remain open. |
| S11.1.5v2 | **Colour half conformant as of 2026-09-18; the v2 signature syntax as of 2026-09-24.** `pn`/`pn (...)` parse in type position (C parser, type-pattern parser, Tree-sitter); `is fn`/`is pn`, `match` arms and parameter admission test the colour through one runtime rule, and the static boundary rejects a known wrong colour (E207) while deferring a `function`-typed source to the runtime check; system procedure references carry their signature on both tiers. Fixtures `test/lambda/proc/fn_pn_function_types.ls`, `negative/semantic/fn_pn_colour_mismatch.ls`, `negative/runtime/fn_pn_colour_mismatch.ls`. The v2 signature landed in the C statement parser, the type-pattern parser and Tree-sitter: `fn int` is rejected, `fn ()` and `fn (x: int)` parse with an `any` return, a signature may return a signature, and a line-start name after a return-less signature is E100 (S16.2.3v3). No corpus file used the retired shorthand. **Residue:** a binder over a function value still selects `function` (blocked on SO44); hosted (JS) function values read as `fn`; `function (...)` does not parse in type position in either front end; a declaration cannot spell a signature as its return type (`fn make() fn (y: int) int {…}` is rejected by both front ends — an alias works); a suffix on a function type is SO45. |
| S11.2.3 | Match exhaustiveness checking unverified in the implementation. |
| S11.4.3 | `any \ error` has no working surface spelling (the `!` exclusion operator is broken for general types); it exists as the unwritten default only. **2026-09-27, both tiers:** a system function's rejected error operand is always the call's value, in every call form (`len(m)`, `m \|> len`) and whatever the operand's type ([LR12-25](<../vibe/Lambda_Issue_Ledger (fixed).md#lr12-25>), [LR12-36](<../vibe/Lambda_Issue_Ledger (fixed).md#lr12-36>)). The test is compiled only where an operand's type admits error (explicit `any`, or a member or element read typed `any`, since an Item-lane container keeps errors, S7.8.2) or it may carry a defect; an unannotated parameter or return adds none. **2026-10-31:** both an existing error argument and a fresh failed user-parameter admission become the call's error value (S7.7.3), without exiting the caller; `ledger_parameter_result_site.ls` and `proc/ledger_containment.ls` cover direct/indirect and null-lane cases. |
| S11.4.5 | **Conformant (verified 2026-09-23, both tiers):** an ANY-held `3.0` crossing an `int` boundary is admitted as `3`, and `3.5` fails with E201. The type-directional reject this row used to record is gone. |
| S11.1.6v2, S11.4.5 (native nullable lanes) | **Conformant as of 2026-09-23, both tiers:** a `float?` or `float \| null` contract admits an int as `float` does, re-represented (`5` becomes `5.0`), and `int?` admits an exactly integral float (`2.0` becomes `2`). The JIT had failed MIR verification on `let x: float? = 5`, and T0 had kept the int. A union of several numeric arms still admits by membership (`5` stays an int in `int \| float \| null`). Fixture: `proc/nullable_float_lane_admission.ls`. **Residue:** the sized and wide optionals (`i8?` to `u32?`, `i64?`) still admit by membership on both tiers, so `let t: i32? = 5` is rejected where `let t: i32 = 5` is admitted. |
| S11.4.6v2 (base admission only; new initializer routing pending) | **Base admission conformant as of 2026-09-25, both tiers.** `fn_is`, the validator, `is` and match arms all admit a constrained type's base as `x is <base>` does. Both tiers had compared the base's TypeId, so a union, occurrence, array, `float`, `any` or `number` base refused every value and a map, element or nominal base took any container of its kind; the generic `fn_is` admitted anything for a union, occurrence or array base; and the validator refused every element of `Pos[]` ([LR03-22](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-22>), [LR13-11](<../vibe/Lambda_Issue_Ledger (fixed).md#lr13-11>)). Predicates run where the type is named statically: `is` and match arms, inline, by name, or through an alias chain, innermost predicate first ([LR03-23](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-23>)). Everywhere else the interim holds and only the base is enforced: a first-class type value, a constrained type nested in a union, container or field, a declaration boundary, and an object type's field and object-level constraints (SO9). Fixture `constrained_type_base.ls`. How a predicate evaluates is S11.4.11's row. An inline pattern island admits as a base since 2026-09-26, compiled where its type resolves ([LR03-26](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-26>), fixture `pattern_island_type.ls`, three tiers). |
| S11.4.10 | Ruled 2026-09-17 (user). The boundary check and error-value surfacing exist; the "valid while unchanged" half is not exploited: the typed lane re-verifies presence and layout on every access (D4.2.6, D4.2.5 footnotes). |
| S11.4.11 | **Conformant 2026-09-26 on both tiers.** The colour walk enters every constraint body, so a statically `pn` callee is E224 and a dynamic one is colour-guarded. Each `that` body is compiled as an `fn` of its own over its written scope, `that(~)`: the names it binds are its locals and the outer locals it reads are its captures. `is` and a match arm call it per layer, with the captures read where the type is named, so the whole body runs on every tier with no step budget, a body naming its own type recurses as an `fn` does, and an imported type's body runs in its declaring module, which exports the function to its importers (JIT) as T0 runs it there (AI17v3). The function's return contract admits an error, which fails the test, so a body whose value may be an error is not E208. The candidate starts a fresh context: `~~` is null and the root is the candidate. Before, T0 evaluated only an allow-list under a step budget ([LR03-24](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-24>)) and read an imported predicate's constants in the importer ([LR03-25](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-25>)); then both tiers expanded the body where `is` named the type, so a self-naming body crashed compilation ([LR03-28](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-28>)) and the JIT read an imported body's names in the importer ([LR03-27](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-27>)). Fixtures `constrained_type_predicate.ls` (pinned in `kTune27TierParity`), `constrained_type_recursive.ls` and `negative/semantic/predicate_calls_pn.ls`. Verified: `make test-lambda-baseline` 5967/5967; every golden 1008/1008 with the tier pinned to `jit` and to `interp`. Design record: TE-20. |
| S11.4.12v2 | **Fatal-cycle clarification implemented 2026-11-03:** E240 stays a compile error in strict and relaxed modes on every tier; valid structural recursive type values remain usable. Qualification: 102/102 focused tier/GC runs, including five invalid-cycle forms in both modes, and 8,732/8,732 Lambda/input baseline checks. [Tier-fix qualification](<../vibe/impl/Lambda_Impl_Ledger_Tier_Fixes (done).md>). **Original rule implemented 2026-10-21, apart from the residue below.** Top-level type aliases, named patterns and object types (binary layouts included) are bound before the resolve walk, beside top-level `fn`/`pn`, and their bodies still resolve in source order. A reference made from earlier in the module resolves a pending alias right there, in module scope, when the alias body has no `that` predicate, so annotations, object fields, union arms and match arms all see a completed type; patterns compile in dependency order the same way. A reference made while the alias is still resolving (recursion) holds its pre-bound wrapper, which carries the completed type: maps adopt the placeholder in place, unions and elements are published through the wrapper, and every other kind is published as its declaration completes or, for an alias of a later alias, once the walk ends. A post-walk pass reports E240 for a cycle that passes no field, attribute, content slot, array item or `that` body (function signatures count as non-structural), and refreshes layouts built against a placeholder. An unresolved type name is E204, in a type position and in a pattern. Fixtures: `type_forward_reference.ls`, `element_type_recursive.ls` (all three tiers), and `negative/semantic/{type_cycle_alias,type_cycle_occurrence,type_cycle_function,type_unknown_name,type_local_forward,string_pattern_cycle}.ls`. Four test files named no type and now fail E204, and were corrected: `fuzzy_crash_regression.ls` queried `?item` (now `?<item>`), `proc/cow_element_snapshot.ls` annotated `var doc: el` (now `element`), and the unrun validator schemas `schema_function.ls` and `schema_primitive.ls` named `void` and `char` (now `null` and `string`). The census's 13 root-first validator schemas and the shipped `eml_schema.ls`/`ics_schema.ls` now check what they declare; `lambda validate` rejects `{"a": "x"}` against `type Document = {a: Later}` before `type Later = int`. **Residue:** a reference to an alias whose body has a `that` predicate, from code placed before that alias, still sees the placeholder, so a parameter or object field typed with it is checked against an empty map (a false E207/E201); a `grammar` is not bound before the walk; an object base clause (`type B : A`) still needs `A` declared first. Design record: TE-23. |
| S1.10v2, S7.4.5v4, S11.1.5v4, S12.1.1v5, S12.1.3v6, S12.1.4v7, S12.1.6v3, S16.7.7v2 | **Implemented 2026-11-18.** Both execution tiers check procedure bounds, generative calls and callback admission, including omitted defaults and escaped captures. The script entry block and passive generative template bodies run through the normal entry points. The host input cache reuses HTTP(S) acquisitions by query-inclusive URL. Future cache scope and invalidation remain open (SO52). [Implementation record](<../vibe/impl/Lambda_Impl_Effects (done).md>) |
| S12.1.4v4 | **Largely conformant as of 2026-09-18**, with S12.1.1v2 enforced statically in every `fn` context (module top level included) and dynamically at colour-guarded call sites only: an `fn`-context dynamic call whose callee is not statically `fn` checks it before dispatch (JIT: `lambda_fn_colour_guard_args`/`_list`; T0: the same rule in `eval_call`), while static calls, `pn`-context calls and `lambda_dynamic_call` itself carry no colour work. `function` declarations parse in both front ends (C parser; Tree-sitter `fn_stam`/`fn_expr_stam`); bodies are checked as `fn`; a post-build pass resolves each `fn`-context call's colour, rejecting a statically `pn` one (E224) and marking the rest with `LAMBDA_COLOUR_GUARD_*` bits; run-time checks ride the parameter-error short-circuit on direct calls and a consumed `Context::fn_colour_guard` word on dynamic dispatch, identically on both tiers. Fixtures `test/lambda/proc/function_colour_poly.ls`, `negative/semantic/function_colour_static.ls`, `function_body_is_fn.ls`; local-state body admission is now covered by `test/lambda/fn_local_colour_poly.ls` (2026-11-02). **Residue:** (4) is conservative — a closure inside a `function` calling a captured polymorphic parameter is checked as plain `fn`, so it refuses a `pn` even when called from `pn` context; pipe-to-callable (`x \|> f`) and system-HOF callbacks (`map(f, xs)`) are not yet guarded; `function` object-type methods are not parsed. Since 2026-09-22, every system-function procedure is rejected statically in `fn` context. That covers built-in rows (`print`, `output`, `cmd`, `today`) and host-module `pn(...)` Jube signatures such as every DOM effect (D7.1.1) ([LR12-30](../vibe/Lambda_Issue_Ledger.md), fixed). |
| S2.5.3v3, S2.5.4v3, S12.1.2v3 | **Fn-local control and M1 handler integration, 2026-11-03.** Functional fallthrough collects normal values; procedural normal results replace earlier results, including null. No-result declarations, assignments and statement loops leave the accumulator unchanged. M1 handlers contribute their ordinary success/recovery result under S7.6.1v9. [Procedural design §2.4](../vibe/Lambda_Design_Procedural.md#24-return-and-block-results), [M1 qualification](<../vibe/impl/Lambda_Impl_Type_Error_Handling (done).md#m1-handler-outcomes>). |
| S9.1.3v3, S9.2.2v2 | Place-home publication and numeric-row/view snapshots implemented 2026-11-03 on both tiers; baseline 8,718/8,718. Scalar/nullable/import/error/GC and AUTO-promotion regressions: `vibe/impl/Lambda_Impl_Place_Borrow_Views (done).md`; LR12-10/LR12-14 archived. Broader borrowing checks keep their existing status. |
| S9.1.3v4, S9.2.1v2 | Bounded `var` parameters of host-module procedures are checked on every tier (2026-11-11): mutable root, exclusivity, place-copy analysis and bound conformance, plus a run-time kind check of each published value. `test/lambda/proc/native_var_proc.ls` and `NegativeScriptTest.SemanticError_NativeVarArguments` cover them. |
| S12.4.1v3, S12.4.2–S12.4.3 | Resource model R1–R5 designed, not implemented. |
| S12.4.4v4 | Scoped SQLite transactions, return admission and statement autocommit ruled 2026-11-03; not implemented. Document `open` early-exit parity is also incomplete. See `vibe/impl/Lambda_Impl_RDB_Write.md`. |
| S12.4.1v3, S14.3.1v3 (archive input) | Implemented 2026-10-08: ZIP32/ZIP64 input captures immutable bytes and the validated index; member decompression, CRC checking, and parsing occur only on content access. Filesystem Velmt/VArray views retain Input-owned snapshots, parse/error caches, and shared nested budgets. Phase 2 ZIP output is also implemented. Phase 3 native 7z/tar/RAR/RAR5 input is implemented (2026-10-15), with 29/29 native archive regressions and 24/24 new tier/forced-GC goldens verified. Working record: `vibe/Lambda_IO_Zip.md`; verification: `vibe/impl/Lambda_Impl_IO_Zip.md`. |
| S13.1.3v2 | Task mode and the ordinary `start(target, args, options)` call surface are implemented (2026-08-19). Thread mode supports named module procedures, copied data and direct reply addresses (2026-12-17). Process mode remains E501. O-D still gates shared graphs. |
| S13.4.1, S13.4.2 | Pairwise reductions decided, not implemented (sequenced before concurrency work); stream parallelism pending with streams. |
| S14.2, S14.3 | Group-by and joins (S14.1) are implemented; verbs, `over(...)`, DataFrame, and the whole stream/plan system are pending (phases P3–P8). |
| S15.3 | `compile()`, closed environments, and `quote` unimplemented; C9 grammar worklist open (general expression children). |
| S16.1–S16.6 (all) | **Conformant on the S16 harness as of 2026-08-24** (C 123/123, Tree-sitter 118/118). S16.2.4v3 was verified on 2026-09-21 in both front ends, with S16.1.1 checked by joining each broken path line: C 197/197, Tree-sitter 180/180. S16.2.3v3's signature case landed on 2026-09-24 in both front ends (C `error_signature_return_line_start`, Tree-sitter's zero-width `_fn_return` guard): C 302/302, Tree-sitter 285/285. The harness is a case sample, not a proof of total conformance, so the `*` marks stand. Residue: O3 (sibling Tree-sitter scanners), §7.17 (comment vs line-start guard, benign), and the O4 doc sweep — all in [Design_Syntax §4.5/§6](../vibe/Lambda_Design_Syntax.md) (2026-08-24 sweep). |
| S16.4.1v4 | **v2 core conformant as of 2026-08-22; the v3 computed-key head (one balanced `[…]` group before the colon) is implemented with S16.8.9v2.** Two inverse flips were fixed in `lambda/runtime/parser/lambda_parser.c`: `if_statement_body_is_map` bailed out on a `(` head (so the paren spelling rejected every map body in statement position), and `parse_for_expression` gated the map reading on `parenthesized` (so the *bare* `for` spelling rejected one the paren spelling accepted). Both spellings of `if` and `for` now agree; `while` correctly stays always-block per S16.4.3. |
| S16.4.2v2 | **Conformant; the v2 procedure-arrow clause since 2026-09-26** (S16.6.7v2's row): a procedure arrow's body parses as a `pn` body, so `pn () => {}` is the empty procedure. The v1 rule was **conformant as of 2026-08-22.** `control_body_brace_is_map` breaks the empty-brace tie in `if`/`for` bodies from `procedural_depth`; that depth now tracks the enclosing function's *effect kind* rather than a nesting count, so a `fn` inside a `pn` is fn context, and an arrow body is forced to fn context so `() => {}` mid-procedure is still the empty map. Verified across value, content, `if`, `for` (both spellings), arrow, and `pn` positions, plus fn-in-pn and arrow-in-pn nesting. |
| S16.6.6, S16.6.7v2 | S16.6.6 and the v1 declaration rule **conformant in both front ends as of 2026-08-24** (C 140/140, Tree-sitter 135/135, zero corpus movement). Enforcement mechanics and findings: [Design_Syntax §4.5](../vibe/Lambda_Design_Syntax.md) (2026-08-24 sweep) and §6 point 35. **S16.6.7v2 implemented 2026-09-26 in both front ends and on every tier.** The C parser's `parse_procedure_arrow` reduces an unnamed `AST_NODE_PROC`, so each tier treats it as a nested `pn`; the reference grammar's `proc_expr` is a closed tail. `fn` in value position is E100 naming the repair ([LR02-21](<../vibe/Lambda_Issue_Ledger (fixed).md#lr02-21>)'s `fn` half). S16 harnesses with the new cases: C 372/372, Tree-sitter 358/358. Fixture `proc/pn_arrow.ls` is pinned on interp, jit and auto: `function`, `pn (...)` and `start` targets, the run-time refusal in `fn` context, closures, a raised error, and promotion. `make test-lambda-baseline` 5949/5955 in the worktree; the six failures are test262 JS suites whose `ref/` data the worktree lacks, and the five `test_js_script_gtest` cases pass once it is linked. Captures behave as a named nested `pn`'s, including S9.1.4's pending capture-assignment error (its row). |
| S16.6.8v2, S16.6.9 | v2 (2026-09-26): a procedure arrow's braced body is exempt (S16.6.7v2's row). **Conformant as of 2026-08-24** (`E312` in `build_ast` per S16.6.5; C 152/152, Tree-sitter 135/135, baseline 3868/3868). Classifier subtleties (three-way recursive `ast_branch_kind`, NEUTRAL empty branch) and migration: [Design_Syntax §4.5](../vibe/Lambda_Design_Syntax.md) (2026-08-24 sweep) and §6 point 38 addendum. |
| S16.7.4, S16.7.6 | **Implemented 2026-10-06** (branch `worktree-repl-interp`). An entry echoes unless every top-level item is a declaration or a statement (`repl_fragment_declarations_only`, `lambda/runtime/runner.cpp`); `lambda run` without a script opens the procedural session, which marks the session scope `is_proc`, treats the module level as `pn` context in the call-colour walk, and runs its top level as a procedure body; it announces at start that entries carry out effects. S16.7.5 is conformant, and a duplicate `fn` now reports E209 once (declarations are identified by node, not start byte). Fixtures: `LambdaReplSessionTests` in `test/test_lambda_repl_gtest.cpp`. [Repl_Interp §3.4, §3.7](../vibe/Lambda_Design_Repl_Interp.md) |
| S16.8.4, S16.8.8, S16.9.2 | Not probed against the implementation; the `*` is precautionary, not a known defect. S16.9.4 was probed on 2026-09-21 on both tiers and in both front ends, and ships unmarked. S16.8.1–S16.8.3, S16.8.5–S16.8.7, S16.9.1, S16.9.3 were spot-checked conformant on 2026-08-22 and ship unmarked — including the S16.9.3 element boundary-comma biconditional in all four of its cases. |
| S16.9.5 | **Implemented 2026-10-29, including nominal constructors and required element attributes.** Optional presence is independent of nullable value membership in structural/nominal fields and patterns. Defaults, spreads, inheritance and methods preserve sparse nominal layouts; both element-validator modes require non-optional attributes. [Implementation and qualification](<../vibe/impl/Lambda_Impl_Ledger_Names_Presence_Followup (done).md>). |
| S12.3.7 | **Conformant as of 2026-08-27.** Module-local bindings win over same-named system functions, including non-callable shadows, and the compiler emits the required warning; explicit `lambda.sys.*` qualification remains the escape from that shadow under S17.2.2. Regression and implementation record: [LR02-15](<../vibe/Lambda_Issue_Ledger (fixed).md#lr02-15>). |
| S2.5.7v2, S7.10.1v3, S7.10.5v3 | **Implemented 2026-09-25 on both tiers.** Reverses the list half of P2 of the list fixes (row above): every function and pipe returns an array for a list input. `take((10, 20, 30), 1)` is `[10]` and `take(…, 0)` is `[]`; `sort`/`reverse`/`unique`/`take`/`drop`/`slice`/`[i to j]`/`zip`/`fill`, the vectorized sys funcs (`math.pow` included, though it shares `**`), `\|>` and `\|:` finish through `seq_finish_array`, which clears the spread bit. `+ - * /`, unary `-`/`+`, the mask comparisons and `++` keep P2's operand-kind rule (`seq_finish_kind`). The checker lost its list branches too: `pipe_collection_result_type` types a list source's pipe and filter as arrays, and `SYS_RESULT_SELECTION_OF_ARGUMENT`, added by P2 only to leave a list selection open, is gone (`unique`/`take`/`drop` are collection transforms again). `varg()`, `content(e)`, `split` and `find` already returned arrays. The P2 fixtures that pinned list results flipped to arrays: `list_kind_transform`, `list_collapse_void`, `pipe_that_kind`, `pipe_spread`, `query`. Verified: `make test-lambda-baseline` 5902/5904, both failures environmental (`proc_markup_mutation` run from a worktree; a JS stdout/stderr interleaving flake that passes standalone); every golden 968/969 with the tier pinned to `jit` and to `interp`; the corpus compile scan unchanged. **Residue** (closed 2026-09-26): the set operators `\| & !` had kept P2's rule (SO48); S10.1.1v2 retired them for containers in favour of `unique`, `intersect` and `except`, which return arrays. Design record: [Expr_Pipe §F.6](../vibe/Lambda_Expr_Pipe.md). |
| S10.1.2v4, S10.1.5v3, S10.1.6, S10.1.7v2, S10.3.1v3 | **Implemented 2026-09-25 on both tiers.** The lexer takes `\|:` by longest match beside `\|` and `\|>`; `grammar.js` gains a `\|:` row on the pipe tier beside `that`. `OPERATOR_FILTER` (`\|:`) and `OPERATOR_THAT` (the proviso) replace `OPERATOR_WHERE`. A `\|:` body with no free `~` is E238, by the same test `\|>` uses for its mode (`has_current_item_ref`). The proviso binds `~` as a constraint binds its candidate, with `~key` null, and is typed `T?`. The infix-`where` diagnostic names `\|:`. A called bare name is never an implicit field, so `xs that len(~) > 2` calls `len`; the old rule read it as `~.len` in every `that` body. Migration: all 133 `that`-filter sites in 27 files (fixtures and the `chart`, `openapi` and `latex` packages) became `\|:` with byte-identical output on both tiers, except `that_implicit_name.ls`, rewritten for the proviso. Fixtures `pipe_filter.ls`, `that_proviso.ls`; negatives `filter_body_no_current.ls` (E238), `where_filter_retired.ls`, `pipe_filter_glued_case.ls`. A list source gives an array through both pipes, `(1, 2, 3) \|: ~ > 2` being `[3]` (the S2.5.7v2 row). Implicit fields follow S10.1.7v2. S10.1.7 was ruled 2026-09-25 and revised the same day as S10.1.7v2, which added match arms, handler value arms and type constraints and closed SO49 and [LR02-28](<../vibe/Lambda_Issue_Ledger (fixed).md#lr02-28>). The resolver's `in_that_clause` is on in every body that binds `~` to one subject: the proviso, an object-level or type constraint, a match arm, a handler's value arm. It is off in a `\|>` or `\|:` body, a match pattern, and a write target (`x = …`, `put`/`del`). Each body restores the outer setting when it ends, as `~` itself is restored. An `import math` constant, and a module or namespace prefix spelled as a member's object (`m.sqrt(x)`), resolve before the implicit read. `has_current_item_ref` now stops at a nested `\|>`/`\|:`/`that` body and at match arms, as it already did at a handler's value arm, so a `~` that a nested body binds never makes an enclosing `\|>` a mapping. This reverses [LR02-5](<../vibe/Lambda_Issue_Ledger (fixed).md#lr02-5>), which mapped `xs \|> match (1) { case int: (~) * 10 }`. Fixtures: `implicit_current_item.ls` (each body, nesting and restore, pipes, resolution order), `that_implicit_name.ls` §7 (before the fix, `user that len(items \|> price) == 2` read `price` as `~.price` of each item), and `match_arm_current_item.ls`. Verified on the merge with master: `make test-lambda-baseline` 5924/5925, the one failure environmental; every golden 978/979 with the tier pinned to `jit` and to `interp`. The corpus AST scan (2,025 files) changed no file outside those fixtures except `object_constraint_fail.ls`, whose field constraint now reads `~.value` but is never evaluated (S11.4.6). **Completed 2026-10-28:** a provably non-callable `~`-free body is E312; an unknown target has the same rich E212 on both tiers ([LR02-29](<../vibe/Lambda_Issue_Ledger (fixed).md#lr02-29>)). Proviso, `or`, `if` and `match` bindings now preserve COW in both mutation directions ([LR12-35](<../vibe/Lambda_Issue_Ledger (fixed).md#lr12-35>)). Fixtures and qualification: [ruled ledger fixes](<../vibe/impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>). Design record: [Expr_Pipe §F](../vibe/Lambda_Expr_Pipe.md). |
| S2.3.1v2, S16.8.9v2 | **Implemented and verified 2026-11-04.** Static-name validation runs before namespace lowering and literal relinking, including element/object attributes. Computed keys and spreads reuse the shared runtime setter for unique fields and type-changing replacement. Interpreter/AUTO/JIT and forced-GC checks pass; `make test-lambda-baseline` passes 8,756/8,756 (6,644 runtime + 2,112 input), with local loopback/media permissions. Evidence: [Impl_Duplicate_Keys](../vibe/impl/Lambda_Impl_Duplicate_Keys.md). |
| S17.2.1, S17.2.2 | **Conformant as of 2026-09-08.** `lambda.sys.*` resolves to the existing system-function registry, including the S12.3.7 shadow escape; `lambda.math`/`lambda.io` share the built-in module rows with their bare aliases; the shipped package tree uses the canonical `lambda.*` paths with math typesetting under `lambda.doc.math`; and `lambda` is rejected as a binding name by the direct lexer reservation check. Regression: `test/lambda/lambda_namespace.ls` plus `test/lambda/negative/semantic/lambda_namespace_root.ls`; focused probes passed on qualified built-ins and the document package. |
| S16.9.8 | **Implemented 2026-09-29 in both front ends.** The C parser and the reference grammar accept a leading `~~` run and reject `/`-rooted imports, `~~` after `.` or a name, and a module-less `~~`; the resolver maps each leading `~~` to `../` and returns no path for a bare root other than `lambda`, so `resolve_import` raises E216 after the built-in (`math`, `io`) and registered-module lookups. The pre-D9.3.4 home rewrite that sent `import test.benchmark.x` to `<home>/benchmark/x.ls` is gone. Regressions: the S16.9.8 cases in `test/ts_s16_conformance.sh` / `test/c_s16_conformance.sh`, and the benchmark helpers imported as `~~.richards2_core` and `~~.~~.benchmark.hyphen_*`. |
| S16.10.1v3–S16.10.3 | **Conformant in both front ends as of 2026-09-24**, with the C value-name residue fixed 2026-10-29 (C 442/442, reference 428/428). The C parser has enforced S16.10.1v2 since 2026-08-27: E201 at every binding site for the whole K.1 set and the reserved root `lambda`, a parse error for a keyword import alias, and keyword tags, attributes, keys and member steps. The reference grammar reserves the K.1 words (tree-sitter `reserved`, CLI 0.25.10), so a barred word is a syntax error in binding and value positions and a data name through `_keyword_name`; `lambda` is an identifier there, barred by E201 only. S16 harnesses with the new S16.10 cases: C 343/343, reference grammar 330/330. Corpus differential (1934 files): the grammar newly rejects only negative tests, five of which C rejects too; the other two relied on the unnamed `fn`, which S16.6.7v2 ruled out and both front ends now reject (they were migrated to arrows, 2026-09-26). Reserved value names are rejected; the legal `apply(...)` path and keyword data names are preserved ([LR02-21](<../vibe/Lambda_Issue_Ledger (fixed).md#lr02-21>)). `fn` is E100 since 2026-09-26. Unruled edges: named-argument names, `not` and the named values ([LR02-23](../vibe/Lambda_Issue_Ledger.md)). History: [LR02-14](<../vibe/Lambda_Issue_Ledger (fixed).md>). |
| S16.10.4 | **Ruled and implemented 2026-11-03.** Unbound value reads and bare calls report E202/E203 after name resolution, including in relaxed mode. Baseline: 8,704/8,712 in the sandbox; the eight denied listener cases passed with loopback access. [LR02-35](<../vibe/Lambda_Issue_Ledger (fixed).md#lr02-35>). |
| S4.1.6 | **Implemented 2026-11-03.** Numeric fractions truncate before int53 saturation; numeric poison converts to int poison; fully validated signed decimal integer text saturates without a decimal fallback. Success always has type int; nullable inputs retain the checked error path. Qualification: 102/102 focused tier/GC runs and 8,732/8,732 Lambda/input baseline checks. [Tier-fix qualification](<../vibe/impl/Lambda_Impl_Ledger_Tier_Fixes (done).md>). |
| int v5 (S4.1) | Substantially landed (lane, encoding, saturation, printing, goldens). The prior `INT64_ERROR` collision is resolved in [LR03-R4](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-r4>). Residue: ELEM_INT SIMD kernels partly gated; nullable lane (`INT_LANE_NULL`) partial; `IntLane`/ValueRep typing of the four i64 meanings pending (known silent bug class). |
| S2.5.1v2, S2.5.2v2, S2.5.4v2, S2.5.5v2, S2.5.6, S2.5.7, S8.3.3v3 | **Conformant since P5 of the list fixes (2026-09-23, both tiers)**; the query results S2.5.5v2 waited on were ruled the same day (S8.2.4, next row). Official `make test-lambda-baseline` at close-out: 5828 passed, the one failure being an unrelated upstream URL golden; `make test-radiant-baseline` 3682 passed. **P1–P3 landed 2026-09-22/23.** One kind bit (`is_spreadable`; `is_content` is now LambdaJS's `is_js_arguments`); spreading is decided by the value, never by syntax; list producers finish by position — in item position they splice even nothing, elsewhere they collapse (empty → `null`, one item → the item), for-expressions included whatever their clauses; `(…)` lists and functional blocks no longer normalize (only content and the script root do); `()` parses as `null`; `type()` names `list` and `is list` tests the bit; a bound list spreads in an array literal. A let-group keeps every item besides its declarations (`(let x = 1, x, 2)` had kept only `2`), and a group or block of declarations alone is `null` (`(let x = 5)` had been `5`; `[{ let x = 5 }, 9]` was `[0, 9]` on the interpreter). Positional structures store a list as one item (D3.3.1): a for-expression passed as one argument stays one argument, and a list-valued `order by` or `group by` key is one key (both had been split — `order by (x, 0)` did not sort). The library (`lmd/package`) was migrated to `[for …]` wherever a for-result is data ([Lambda_List_Fixes §8](<../vibe/impl/Lambda_List_Fixes (done).md>)). P2: every sequence operation keeps its input's kind (S2.5.7, S7.10.1v2, S7.10.5v2) — `sort`/`reverse`/`unique`/`take`/`drop`/`slice`/`[i to j]`, element-wise arithmetic, masks, and unary functions return a list for a list and an array for an array or range, and a list result collapses at one item or none (`take((10, 20, 30), 1)` is `10`); `zip` and the set operators are lists only for two lists; `fill` follows its item (`fill(2, (1, 2))` is `(1, 2, 1, 2)`); `split` and `find` build arrays; the mapping pipe and `that` follow S10.1.2v2/S10.1.5v2 for list, array, range, map, element, scalar, and null sources (`5 that ~ > 3` is `5`, an array filtered to nothing is `[]`); `order by`, `limit`, and `offset` keep a for-expression a list (S2.5.2v2); an annotation admits a list without changing its kind (S11.1.6v2). The checker types a selection, filter, or pipe whose source may be a list as open, because the result may be an item or `null`. P3: a map field, an attribute, or an object field stores a list as its array image, in literals and in writes, while the source list keeps its kind (`let l = (1, 2); {f: l}.f` is `[1, 2]` and `[l, 9]` still has three items); an insertion splices a list — `a[i] = (8, 9)` replaces one item with two and `push(a, (5, 6))` appends two, typed arrays included (each item is admitted). P4: text walks as a sequence and `++` follows its table, and `*` builds the list of its operand's items instead of marking it (rows below). P5: the occurrence and array families are split, and an annotation of either admits a list without changing its kind. Query results (`e[T]`, `e?T`) had returned a list-bitted container at any length; S8.2.4 now makes them a run, which closes the last S2.5.5v2 gap (an array reading, S8.2.4v2, was ruled 2026-09-25 and reverted 2026-09-26 by S8.2.4v3, which keeps the run). S2.5.4v2 (2026-09-24): the C parser had parsed `let` as a prefix expression anywhere (`[let x = 1, x]`, `f(let x = 1)`); it now takes one only as a list item (E100 elsewhere, `negative/syntax/let_outside_list.ls`), and the reference grammar keeps `let` a keyword in every expression position. |
| S8.3.3v3 | **Ruled and implemented 2026-09-23 (both tiers).** `count` had been defined and never built; it is now a system function with `len`'s raw-int ABI, so an error operand is rejected at the same `any \ error` boundary and escalates identically. The ruling changed its meaning at one point only: `count(null)` is 0, the size of the empty run, where v2 counted a written `null` as one item — which is why the literal law now reads `Σ count(xᵢ or 1)`. `count` answers what neither `len` idiom can: `len([q])` miscounts no match as 1 and `len([*q])` counts a lone array match by its contents. Fixture `test/lambda/count_run.ls`, all three tiers and forced GC. Argument: [Design_Syntax §7.27](../vibe/Lambda_Design_Syntax.md). |
| S8.2.4v3 | **Ruled 2026-09-26 (USER); implemented 2026-09-26 on both tiers.** It reverts the array reading S8.2.4v2 of 2026-09-25, which was never built; the run itself had been conformant since 2026-09-23 (`fn_query`/`fn_child_query` finish through the list collapse and the checker types the result open). New in this ruling and now built: a list is stepped set-at-a-time — `child_query_collect` applies the step to each item, so a scalar item contributes nothing (`(1, "a", 2)[int]` had filtered to `(1, 2)`), while chains through element items already worked (`html[table][tr][td]` at two tables) — and `query_collect` applies `?`/`.?` to each item of a list instead of testing the items themselves; a `null` value never matches (`[1, null, 2]?(int | null)` had yielded three matches, the null hidden in printed output); `?` walks a range's values (`(1 to 3)?int` had found none); an index array is a gather and a bool array a mask over any sequence (`fn_index_select`: arrays, typed arrays, ranges, elements; `a[[1, 3, 5]]` had raised `the index array must be boolean`). Items nested in one another are not deduplicated: with no value identity (SI13), `html?<div>?<div>` reaches a doubly nested div once per enclosing one. The subscript defects found alongside are fixed with it: [LR07-32..36](<../vibe/Lambda_Issue_Ledger (fixed).md#lr07-32>). Fixtures `test/lambda/subscript_selection.ls` and `test/lambda/proc/subscript_last_scope.ls`, on all three tiers (`kTune27TierParity`) and in the forced-GC sweep; `query_kind.ls` now pins `type((1, "a", 2)[int])` as `null`. `make test-lambda-baseline` 5929/5929; `make test-radiant-baseline` 3692 passed, its one failure a Layout Page Suite runner error under the full parallel run that passed on two isolated reruns (51/51 measured, snapshot check clean). **Virtual carriers since later on 2026-09-26 (both tiers):** a type query walks a VArray, Velmt or VMap through `for`'s iteration helpers (`query_walk_virtual`: attribute values then children, a map's values, an array's items, D9.5.5), and a type key on a VMap is a query where `fn_index` had taken it as a map key and read `null`; the fixture's VMap section pins it, while VArray and Velmt, which need a host, have no fixture of their own. That walk allocates mid-query, and the forced-GC sweep caught `fn_query`/`fn_child_query` holding their result array unrooted, so both now root it with their operands (the older arms had simply never allocated between pushes). **Residue:** a gather over text is unruled and reads `null`. The inline `(int | null)` key, which had been a set union, is a type since S10.1.1v2 ([LR07-37](<../vibe/Lambda_Issue_Ledger (fixed).md#lr07-37>), fixed 2026-09-26). v1 (2026-09-23) closed [LR05-13](<../vibe/Lambda_Issue_Ledger (fixed).md#lr05-13>). Ruling record: [Expr_Query §4.1](../vibe/Lambda_Expr_Query.md). |
| S10.1.1v4 | **Ruled and implemented 2026-09-26 (USER; both tiers)**, replacing a same-day version that kept container set operations and collapsed decided type operations to values. `fn_union`/`fn_intersect`/`fn_exclude` (`lambda-eval.cpp`) always build a `TypeBinary` over their operands — a type operand as itself, a scalar as its literal type (`type_op_literal_type`, allocated in the runtime pool, since a type value is not GC-managed and outlives the value it was made from) — wrapped as a type value that `is`, the validator and the type query accept as they accept a type from syntax. The value set functions are `unique` and `intersect` (two operands or more) and `except` (two) in `lambda-vector.cpp`, built on `++` and unary `unique` so text keeps its kind and N-D arrays walk rows; the registry rows stop at four operands, and a longer call nests its first four at build time (`fold_set_function_operands`), which both functions allow because they fold in first-operand order. Before this, `1 \| 2`, `1 \| 1` and `int \| null` were all `[]` on both tiers — the set operation walked a scalar's content, which is empty (S8.3.1v3) — which is what made `e[(int \| null)]` select nothing ([LR07-37](<../vibe/Lambda_Issue_Ledger (fixed).md#lr07-37>)); `[1] \| 2` was `[1]` for the same reason. Migration: `element_content_axes.ls` (`e \| f` → `unique(content(e), content(f))` and likewise), `test/std/core/operators/set_operators.ls` (to the functions, expected output unchanged), `list_kind_transform.ls` (the old list-kind line of `L \| (2, 5)` now pins the functions' array result) and `type_syntax_edges.ls` (E1 now pins the query boundary with a scalar match); no library code used the operators on containers. Fixture `test/lambda/type_set_operators_expr.ls`, on all three tiers (`kTune27TierParity`). **Completed later on 2026-09-26 (both tiers):** a container operand reads as its literal type — `type_op_operand_type` builds the pattern the value's literal spells (a bracket pattern of per-slot literal values or nested types, a map or element shape of per-field literal types, an element's children as its content section, a range value's range type), copied into the runtime pool so the type holds nothing of the GC heap — and bool (the value-carrying singletons of [LR03-31](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-31>)), datetime and binary scalars have literal types too. A union arm built from a type value in an expression is bare, and the validator refused every bare scalar kind but seven, so `int \| datetime` in an expression admitted no datetime (nor `date \| 1` a date, `decimal \| 1` a decimal) where `type T = int \| datetime` did: every scalar kind now validates as its wrapped form does (`validate_against_base_payload`), which also stopped the validator reading a sized type's size as a type kind (`5i16 is (i16 \| string)` was false) and made `date` and `time` test precision as `is` does ([LR13-12](<../vibe/Lambda_Issue_Ledger (fixed).md#lr13-12>)). Fixture `type_set_operators_expr.ls` gained a section for each; baseline 5954/5954 with the forced-GC sweep. **Residue:** a decimal operand has no runtime literal type — its libmpdec coefficient needs an owner that a runtime type value does not have — and a nominal object's literal pattern is unruled; both are operand errors. Type-position decimal, datetime, binary, suffixed and signed literal patterns use the shared value decoders since 2026-10-28 ([LR02-30](<../vibe/Lambda_Issue_Ledger (fixed).md#lr02-30>)); this does not supply the runtime decimal operand owner described above. An element is not walked by the set functions, as by unary `unique` — its children are `content(e)`. The static type of a type operation in an expression is `any`; the builder promotes only two explicit types (`int \| string`). **Residue found 2026-09-27:** the C expression parser gives `\|`, `&`, `!` and `to` one binding power, where type position and the reference grammar rank `to` above `&` above `!` above `\|`, so `let x = "a" \| "b" & "c"` is `none` while `type T = "a" \| "b" & "c"` admits `"a"`; and `&` inside a string-pattern island did not compile (RE2 cannot intersect) and failed without a diagnostic, though `&` between whole islands works. The v3 clause (2026-09-27, SP18, SP20) settles the island side: inside an island `!` was already only a prefix in both front ends, and the reference grammar's island `!` operator was removed to agree; island `&` is now a parse error in both front ends (E103 in the C parser, naming `\(A) & \(B)`), and the regex lowering's lookahead is gone ([Lambda_Design_String_Pattern.md §5.5, A.2](../vibe/Lambda_Design_String_Pattern.md#55-the-same-operators-in-value-expressions)). Argument: [Formal2 C6.4](../vibe/Lambda_Semantics_Formal2.md). |
| S10.1.1v5 | **Ruled by the user 2026-11-03; the production C parser now assigns the distinct precedence tiers. Qualification is pending.** The parser and type patterns use left-associative `to` > `&` > `!` > `|`; see [LR02-37](../vibe/Lambda_Issue_Ledger.md#lr02-37). |
| S2.5.8, S7.10.1v2, S7.10.5v2, S8.4.1v2, S10.1.2v2, S10.1.5v2, S10.6.1 | **Ruled 2026-09-21/22; conformant since P4 of the list fixes (2026-09-23, both tiers)**, except `keys`/`values`/`names`, which are not built in (S8.4.1v2 — deliberate). Kind preservation for pipes, `that` and vectorized functions landed in P2 (row above). P4 text: a string or symbol is walked by code point and a binary by byte, so `reverse("abc")` is `"cba"`, `sort("cba")` is `"abc"`, `unique("aab")` is `"ab"`, `reverse(b'\x0102')` is `b'\x0201'`, and `"abc" that ~ != "b"` is `"ac"`; a filter over text always rebuilds that kind and a mapping rebuilds it only when every result item belongs to it (`"abc" |> upper(~)` is `"ABC"`, `"abc" |> ord(~)` is `[97, 98, 99]`), an empty result being `""`. `in` is code-point membership (`"a" in "cat"` true, `"at" in "cat"` false) and `contains` keeps the substring test. An out-of-range text subscript is `null`, not `""` (S7.2.1). `++` follows its table: a sequence operand decides the result before any text arm, so `[1] ++ "ab"` is `[1, "ab"]`, `[1, 2] ++ 3` is `[1, 2, 3]`, `3 ++ [1, 2]` is `[3, 1, 2]`, kind by S2.5.7; `null` is the identity; map merging now follows S10.6.1v2. [LR05-9](../vibe/Lambda_Issue_Ledger.md) closed with it: the packed-array shortcut copied the right operand's payload under the left element type (`[1, 2] ++ [3.5]` was `[1, 2, inf]`), and a mixed pair now takes the generic item path. Migration: nine procedural fixtures used `"label=" ++ container` as string interpolation and now call `string(…)`. |
| S11.1.7 | **Ruled and implemented 2026-09-26 (USER; both tiers); partial for the literal decisions listed in the residue.** Container literals decide since the clarification of the same day (USER: "literal operands decide" includes containers, and the `int & string` sentence was implementation status, not a ruling), spec 47.2.0. `TYPE_NONE` is a compact meta type beside `number` and `integer` — the `LMD_TYPE_TYPE` tag, told apart by pointer identity — with the singleton type value `LIT_TYPE_NONE`; the word is in the three keyword tables (C lexer `base_types`, `grammar.js` `_base_type_kw`, the builder's `BASE_TYPE_NAMES`). The reduction is one function, `lambda_type_operation_reduced` (`type_contract.cpp`), that asks three-valued whether one operand admits all, none or only some of a literal operand's values: a scalar literal's (every value `==` to it, S11.2.1), a range's (by its bounds), or a container pattern's (part by part — slots, fields, tag and content — against a pattern of its own kind, by kind alone against any other type). A predicate, a string pattern or a run answers *unknown* and never reduces; so does whatever `is` could answer otherwise. The runtime type operators return its result — `none`, or the surviving operand — and the builder's three binary-type constructors give a reduced node its result as the type value, a survivor in a type_list slot of its own, which the JIT emits by that slot. The static boundary rejects a known source crossing into `none` (E201 at a declaration, E208 at a return) and defers an unknown one, and any `none` source. Fixed on the way, both older than `none`: `==` on type values compared the payload tag alone, so `number == integer` was `true` (and `none == type` would have been) — the compact meta types now compare by identity; and `is` tested a bare numeric literal type by its tag, so `2 is (none \| 1)` answered `true`. Migration: eight bindings named `none` in six fixtures. Fixtures `test/lambda/type_none.ls` (three tiers, `kTune27TierParity`), `negative/semantic/none_type_rejections.ls`, `negative/semantic/none_binding_barred.ls`; baseline 5947/5947, S16 harnesses C 354/354 and reference grammar 341/341. **Residue:** the implementation reduces only what literal operands decide, so `int & string` stays as written and nothing warns of it (the informative remark), and `<:` with an unreduced intersection as the candidate is incomplete (`(int & string) <: bool` is `false`). Some literal decisions answer *unknown*: a numeric literal against a numeric kind other than `number`, unless the kind is an integer kind and the literal has a fraction (`1.5 & int` is `none`, `1 ! float` stays); a datetime literal against `date` or `time`; a pattern with a run; the empty bracket pattern `[]` beyond its kind (its validator now enforces zero length, fixed 2026-10-28 in [LR13-14](<../vibe/Lambda_Issue_Ledger (fixed).md#lr13-14>)); and an element's attributes, since the validator never requires one (`<p> is <p a: 1>` is `true`, so `<p a: 1> & <p a: 2>` admits `<p>`), an unruled point. A range that union arms cover only together reduces since 2026-09-26 (`(1 to 3) ! (1 \| 2 \| 3)` is `none`, [LR03-21](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-21>)). Also: type equality compares normalized forms beyond the compact meta types since 2026-09-26 (S5.5.2, [LR03-29](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-29>), fixture `type_repr_equality.ls`); container patterns and function types still compare by kind ([LR03-33](../vibe/Lambda_Issue_Ledger.md#lr03-33)); `!none` (`any ! none`) reduces to `any` in every position — in a type position it always did, and the builder's value-position negation now reduces as well. Found on the way and fixed the same day: [LR03-30](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-30>), a one-literal alias (`type T = 1`) that was not a type value and a symbol alias that admitted nothing. Its fix also returns the shared `type` from `type(x)` of a type value, since the identity comparison above had made `type(int) == type` false (fixture `test/lambda/type_literal_alias.ls`, three tiers); a bool literal type carried no value and admitted both bools ([LR03-31](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-31>), fixed the same day, with [LR07-38](<../vibe/Lambda_Issue_Ledger (fixed).md#lr07-38>): the JIT skipped a one-value numeric literal contract). The container clarification's pass fixed [LR03-32](<../vibe/Lambda_Issue_Ledger (fixed).md#lr03-32>) — the reduction asked only a numeric literal's own value, so `1 ! int` and `(1 \| 2) ! int` were `none` though `1.0 is 1`, and `t'2025-01-01' ! date` was `none` across precisions — and [LR13-13](<../vibe/Lambda_Issue_Ledger (fixed).md#lr13-13>), a literal union member that tested the TypeId before the value, so `1.0 is (1 \| 2)` was `false`; it found [LR13-15](<../vibe/Lambda_Issue_Ledger (fixed).md#lr13-15>), the present-null admission defect fixed 2026-10-28 without changing field-absence rules. Fixtures: `type_none.ls` (container and literal sections, three tiers) and `type_literal_admission.ls`; baseline 5954/5954 (the forced-GC sweep included) and validator suites 154/154. Argument and prior art: [Formal2 C6.5](../vibe/Lambda_Semantics_Formal2.md). |
| S11.1.1v3, S11.1.2v3, S11.1.6v3, S16.8.6v3 | **Ruled 2026-09-22; conformant since P5 of the list fixes (2026-09-23, both tiers).** The two families are split by bracket: `T{n}`, `T{n,m}`, `T{n+}` count a run and `T[]`, `T[n]` describe an array, in the C parser, the reference grammar and the pattern islands (`\(d{3})`). As a boundary type an occurrence admits what a run is (S2.5.5v2): `null` for zero, a bare `T` for one, a sequence of two or more for more, so `null is int*` is true while `[5] is int*` and `[] is int*` are false and `{f: int*}` admits `{f: null}` and `{f: [5, 6]}` but not `{f: [5]}`. A run whose operand is itself a container takes that container as its one item, which is how `int[]?` still holds `[]`. In a sequence-pattern slot an occurrence is a run of the sequence's items and zero is void, matched by backtracking over the counts a run can take: `[1, int*, 2]` matches `[1, 2]` and `[1, 5, 6, 2]`, never `[1, null, 2]` or `[1, [5, 6], 2]`. The array family admits only arrays, so `5 is int[]` is now false, and a counted array checks its length (`int[0]` is `[]`). `<:` relates the families: `int <: int*`, `int? <: int*` and `int[2] <: int*` hold while `int[] <: int*` and `int* <: int[]` do not, and `list <: array` and `range <: array` hold where `array <: list` does not (S2.5.1v2). `T[n+]` and `T[n, m]` are rejected with a diagnostic naming their replacement (`test/lambda/negative/semantic/occurrence_retired_*.ls`). Two spelling notes: the open count is `T{n+}` (2026-09-23, USER) — regex's `T{n,}` is rejected with a diagnostic naming it, since an exact `T{n}` would be a silently different type — and a `{` count binds tight (`int{2}`, never `int {2}`), since a spaced brace opens a body or a block, and a **return** type never takes one at all — there the body wins, so a counted return type goes through a type alias. Migration: every retired spelling in the tree (`type_pattern.ls` 18 sites, `type_occurrence.ls`, five island fixtures) and the user docs. **The v3 element-content clause is conformant since 2026-09-25 (both tiers):** an element pattern's content section resolves to `TypeElmt::content_list`, and `validate_against_element_type` — the path `is` and the validator share — matches the children against it with the bracket-pattern matcher, where it had compared counts ([LR13-10](<../vibe/Lambda_Issue_Ledger (fixed).md#lr13-10>)). The same change stopped a structural slot — `<p>`, `{y: int}`, `[int, int]`, `int[]`, a function signature — from reducing to a TypeId test, which had let `[<li>]` match `[<p>]` in bracket patterns too. Fixture `test/lambda/element_content_pattern.ls`; baseline 5869/5869. **Residue in the pattern islands (found 2026-09-27) is fixed the same day, on all three tiers:** a count inside an island takes exactly the type-position spellings, checked by one shared scanner, where its text had reached the regex unchecked (`\(d{2,})` had regex's meaning, `\(d{,5})` and `\(d{a})` matched literal text), plus the regex engine's bounds (`n ≤ m`, at most 1000); `...` matches newlines (S16.8.6v3's `...` ≡ `any*`), where it had stopped at one; a pattern's failures are compile-time diagnostics, where a name it could not use or a pattern RE2 refused had been logged while the pattern silently matched nothing or only `""` (an unknown or later-defined name is E204, a name that is no pattern E200, RE2's refusal E200; S11.4.12 since makes a later-defined top-level pattern name legal and a cycle among patterns E240, implemented 2026-10-21); a pattern annotates a `let` or a parameter, where the static check had read it as the type of type values (E201, E207; a pattern contract now proves its tag's domain and defers membership, as a range contract does); and a pattern value prints as its canonical source, where printing one crashed ([Lambda_Design_String_Pattern.md A.2](../vibe/Lambda_Design_String_Pattern.md#a2-the-2026-09-27-audit-defects)). Fixtures `pattern_annotation.ls`, `pattern_replace.ls` (S17.6.1), eight `negative/semantic/string_pattern_*.ls`, and count cases in both S16 harnesses. **S11.1.2v3's single-character `!` is implemented since 2026-09-27, on all three tiers:** the resolver rejects an operand that is not a single-character set (E200), where the regex compiler had silently left out a negation of anything but `d`, `w`, `s` or `a`; a set compiles to one RE2 class over code points. The same change made a range's bounds code points checked to be single characters (S11.1.3), where the regex had taken each bound's first byte, and let an island name a literal union (S11.1.2v3's literal-only identity) or a character range type (S11.1.3; `\(Lower+)` with `type Lower = "a" to "z"` had matched only the empty string). Fixtures `pattern_negation.ls`, `negative/semantic/string_pattern_negation_non_set.ls`, `negative/semantic/string_pattern_range_bound.ls`. **S11.1.2v3's tiers and its `\|`-only binary tier are conformant since 2026-09-27 in both front ends (SP19, SP20):** the reference grammar now reads `\(!d+)` as `(!d)+`, as the C parser already did, where it had rejected the form; and both reject an island `&`, which the C parser had taken onto one tier with `\|` and lowered to a lookahead RE2 rejects. Fixtures `pattern_precedence.ls` (all three tiers), `negative/semantic/string_pattern_intersection.ls`, and an island section in both S16 harnesses. [Impl_Element_Type_Sharing P0](../vibe/impl/Lambda_Impl_Element_Type_Sharing.md) |
| S10.6.1v2 | **Implemented 2026-11-17.** Ordered shallow map merging and map/null identity passed 16/16 focused tier/GC runs and 4/4 golden-harness tests. Aggregate gates could not build within the sandbox. [Qualification](../vibe/impl/Lambda_Impl_Map_Concat.md). |
| S12.3.5v2 | **Ruled 2026-09-22; conformant since P4 of the list fixes (2026-09-23, both tiers).** `*x` builds the list of x's items instead of marking x, so spreading never modifies its operand and the JIT no longer rewrites a pooled literal (`fn g() => [1, "y"]` returned a list on every later call — the tier divergence is pinned on all three tiers by `test/lambda/spread_star.ls`). A range is materialized (`[*(1 to 3), 9]` is `[1, 2, 3, 9]`), `*null` splices nothing, and a non-sequence — text included — is one item, so `[*xs]` packages any value as an array. Because it is a value, `*x` also finishes by position (S2.5.5v2): `let b = *[2, 3]` is the list `(2, 3)`. |
| S2.2.3, S2.6.1v2, S2.6.2, S2.6.4, S2.6.5 | **Ruled 2026-09-21; conformant since P3 of the list fixes (2026-09-23, both tiers)**. The LaTeX parser deviation closed on 2026-10-02 (S2.6.1v2): consecutive command string arguments are array children. S2.6.3 conforms: lists spread recursively with their spliced nulls and `""` dropped, for-expression results spread, arrays and ranges stay one item, script top level and element literals agree; strings merge at construction and never with a binary. Closed by P3: (1) a lone `""` is dropped (`<e "">` has no children, and a bare `""` at the top level prints nothing); (2) adjacent binaries merge (`<e b'\x01' b'\x02'>` has one child); (3) content writes normalize — `e[1] = "m"` on `<e "x" 1 "y">` leaves one child `"xmy"`, `e[1] = null` removes the child and merges its neighbours, `e[0] = ""` removes it, `e[0] = (3, 4)` splices, and `push` on an element appends content. String merging no longer waits for an input context (D3.3.1). Parser-owned element construction now uses the content append; collection append helpers also normalize element destinations (D3.3.1), which merged the string members and dropped the null members of v1 group elements (S14.1.1, revised by S14.1.1v2). MarkEditor insert, batch insert, replace and delete now rebuild through the owner-aware content append in both edit modes, with 54/54 editor and 112/112 DOM node/range tests passing. Verified 2026-10-02: Lambda baseline 6151/6151, including MathLive 921/921; MarkBuilder/deep-copy 121/121. Argument: [Design_Syntax §7.27](../vibe/Lambda_Design_Syntax.md). |
| S14.1.1v2, S14.1.2v2, S14.1.3 | **Ruled and implemented 2026-10-20 (USER; both tiers).** `fn_group_by_keys` returns one record per group, `[members, key_1, …, key_n]`, with the members a plain array filled by the verbatim append; T0 (`interp_for_emit_groups`) and MIR (`mir_emit_group_stage`) bind each key's post-group `NameEntry` and the `into` array, so the v1 group element and its aliases array are gone. The resolver reports a key with no inferable name and the clause-placement rules as E239 (`ERR_FOR_CLAUSE`), and colliding key names as E209. The S14.1.3 non-equi `on` check, which had only logged, is now E239 too. In the same change, `order by` honours every key with its own direction and sorts a multi-item body as one row (`fn_order_rows`; it had used only the first key, and a multi-item body left the stream unsorted). The new placement errors exposed three chart-package `for` headers whose second `where` had silently replaced the first; each now applies both conditions. Fixtures `for_group_test.ls`, `for_join_group_test.ls`, `for_clauses_test.ls` (tests 46–47); negatives `for_group_key_name.ls`, `for_group_key_collision.ls`, `for_join_non_equi.ls`, `for_clause_placement.ls`. Design record: [Expr_For_Clauses](../vibe/Lambda_Expr_For_Clauses.md). |
| S17.8.1 | **Ruled 2026-10-04 (USER); partially implemented.** `io.grep` conforms on both arms (2026-10-04): the AST builder checks a literal options map against the registry table `sys_func_option_names` (`lambda/runtime/sys_func_registry.c`), and the function warns about an unknown name in an options value; registering another function's option names extends the compile-time arm to it. `start` already conforms to the compile-time arm: an unknown name in its options literal is an error. `find` and `replace` look up `limit`, `last` and `ignore_case` and ignore any other name silently in both cases — no error for a literal, no warning for a value. Other system functions with an options map (`input`, `output`, `fetch`, `cmd`) are not yet audited. Existing implementations are to be migrated. [Lib_Grep.md Appendix C](../vibe/lib/Lib_Grep.md#appendix-c-unknown-option-names-current-state) |
| S2.4.6, S8.2.5, S8.2.6 | **Implemented 2026-10-20 on interp and jit.** `.*`/`.**` lower to `fn_step_items`/`fn_step_closure`, which reuse the `[T]`/`.?T` walks with a wildcard key. A name step on a list maps per item inside `fn_member`, and `.~~`/`./` without a `~` cursor go through `fn_navigate_value`, which also lets the JIT select a dynamically typed path as the interpreter did. `#` on a wildcard path splits at the first wildcard: over a directory it enumerates and continues per match, deduplicating paths by canonical spelling; anywhere else it forces the prefix and enumerates the parsed value. `**` enumeration now heads with its base, has no depth cap, and lists but does not enter symlinked directories; `path.ls` goldens gained the base line. Fixtures: `wildcard_steps.ls`, `run_stepping.ls`, `path_wildcard_force.ls` (tree `test/input/wild_tree`). Design: [Expr_Query §4.4](../vibe/Lambda_Expr_Query.md#44-wildcard-steps-and-run-stepping-ruled-2026-10-20-user-s825-s826), [Type_Path §6.4](../vibe/Lambda_Type_Path.md#64-wildcard-steps-and-forcing-pth81pth84-s246-s825-s826). |
| S2.4.7 | **Implemented 2026-10-20 on interp and jit.** `fn_query` on a path returns a new path step (kind `LPATH_SEG_QUERY`, `.?` flagged) holding the type pinned into the runtime pool; the path prints it through a runtime type printer, so equality and hashing compare the type's canonical spelling. `#` treats the step like a wildcard: over a directory it enumerates the closure of `**` (base kept for `.?T`) filtered by `fn_is`, over anything else it forces the prefix and queries the value. `.*`/`.**` on a path held in a variable now extend the path instead of walking the reference as a value. `for`, `len` and printing reach such paths through an enumeration hook the runtime registers with the path layer, so a query path, or a wildcard with steps after it, iterates exactly what `#` yields. Fixture: `path_query_force.ls`. Design: [Type_Path §6.4](../vibe/Lambda_Type_Path.md#64-wildcard-steps-and-forcing-pth81pth84-s246-s825-s826). |

**S2.6.6v2 — MVP with dictionaries, 2026-10-02.** Raw strings/binaries, null/empty dropping,
list spreading, computed selectors, empty files, and byte output are implemented
on both tiers. Physical maps, spreads, nested dictionaries/arrays (including
typed slabs), and scalar object encodings are implemented. Decimal values,
virtual sources, direct array/scalar contributions, and retained-content
behavior remain SO48. Fixtures: `proc/proc_pdf_file.ls`, `proc/proc_pdf_maps.ls`,
`pdf/pdf_file_mvp.ls`. [Implementation record](../vibe/impl/Lambda_Impl_PDF_Output_MVP.md).

**S2.6.6v3 — functional generation, 2026-10-15.** Pure source/layout/render
APIs, script-free private snapshots, completed-file composition, owned
`binary(file)` snapshots, checked output demand and expression rollback are
implemented on interpreter and MIR. General call shapes may materialize;
retained children and production-export qualification remain open. Focused
evidence: [phase 2 §13](../vibe/impl/Lambda_Impl_PDF_Output_Phase2.md#13-functional-generation-and-p3p5-continuation--2026-10-15).

## Appendix B — Open Design Issues

Numbered `SO#` (semantics-open) for stable reference; each links to its
record. (The prefix is the spec's own — distinct from the historic review
findings B1–B13 cited as `[B#]`, and from the `OI-#` ledger in
`vibe/Lambda_Issue_Ledger.md` §15.)

**Numerics**
- **SO1** Sized-lane `div`/`%`: [Number_Model §3.3.2](../vibe/Lambda_Semantics_Number_Model.md) says sized×sized `div` stays in the machine lane; this spec (S4.5.3, per Int_Type §2.2) says it leaves the lane — `3i8 div 0i8` needs an explicit call, and Number_Model needs a supersession note.
- **SO2** Int v5 §5 details: poison-algebra table ratification; finiteness-proof dataflow home; formal ruling on the 56-bit packing (de facto shipped) and the freed encoding octant; migration gates. [Int_Type §5]
- **SO3** The `int?` fourth lane value (`INT_LANE_NULL`) is undocumented in the Int_Type sentinel table; the `int | null` ABI for `index_of`/`ord` needs restating under the nullable lane.
- **SO4** Bitwise semantics were ruled (S4.1.2), but the interaction with the retired sparse band in old goldens needs a sweep.

**Errors and enforcement**
- **SO50** Error-preserving comparison follow-ups: canonical field traversal
  for key-unordered maps, selection among multiple distinct errors, error
  result boundaries for grouping/dedup/search, and whole-result versus
  per-lane errors in `eq/ne/lt/le/gt/ge`. Scalar propagation, recursive
  equality with decisive-mismatch short-circuiting, and retained total sort
  order are settled by S5.1.1v2–S5.1.5 and S6.2. [C8.8]
- **SO5** TE-17 transitivity: does discharging `(int | error)[]` re-narrow in place, or only by copy? Copy is the safe default. [TE-17 §Open]
- **SO6** Lazy/streaming `for` bodies vs typed-lane destinations (boxed-until-proven presumed, undecided); where containment materializes under deferred evaluation.
- **SO7** TE-5 R5 sticky `any`; validator schema-`any` uniformity.
- **SO8** Should `is` become value-aware? Deliberately undecided (S11.3.1v2 records the intentional asymmetry).
- **SO9** A surface spelling for `any \ error` (the `!` exclusion operator route is broken — measured 2026-08-24, `&` and `!` evaluate correctly in `is`/`match` pattern position but are rejected in `let`/parameter annotation position; LR02-9 in [`vibe/Lambda_Issue_Ledger.md`](../vibe/Lambda_Issue_Ledger.md)); closed named-map opt-in; constrained-type predicate enforcement; checked-cast surface (`as`/`as?`); generics; flow-sensitive narrowing — all out of scope or unowned.
- **SO10** A deep "does this data contain an error anywhere?" check (`valid(item)`-shaped) — real question, future design (S7.9.3).

**Values, COW, resources**
- **SO13** COW granularity on large documents: node representation for spine-copying, refcount discipline for unique-path in-place update, and the gating benchmark. [C4.3]
- **SO14** Nested-mutation ergonomics (`t.nodes[i].value`): path-shaped `var` borrows, `_modify`-style accessors, or guaranteed get-modify-put. **Owner document as of 2026-08-28: [`vibe/Lambda_Design_Nested_Mutation.md`](../vibe/Lambda_Design_Nested_Mutation.md)** (CW22–CW28, PROPOSED). It rules that a place is a borrow and never a value (S9.2.2 generalized from slices to paths), that `var b = <place>` keeps copying, and that a mutated place copy becomes a compile error — the last being what gates the S9.3.1 default flip. On ratification these become S9.4 and this entry is struck. [C4.4]
- **SO15** Exclusivity granularity endpoint (whole-base vs blessed splitters vs dynamic bookkeeping).
- **SO16** Close-error routing (double fault): proposed — normal-exit close failure becomes the `pn`'s error; on error exit the original wins, close error attached suppressed. To confirm. [Features §3.5.2]
- **SO17** Resource-carrying-type containment rules (when a wrapping value is itself resource-typed). [R3]
- **SO18** Snapshot iteration (C4.2d) — **implemented 2026-08-29 (CW30, worktree branch `nm-impl-work`, pending merge)**; see the S9.2.3 conformance row. Strike this entry when the branch merges.
- **SO19** Root and upward-parent navigation are resolved by S10.4.3v2,
  S10.5.3v2 / PTH10, PTH29: lineage lives in a navigation path, cursor, or
  zipper, never root/parent pointers on document values. Lateral-axis spellings
  and exact semantics remain open and must preserve that invariant.
- **SO39** Node identity (S5.1.4v2): which operations preserve an identity
  (a COW detach and an in-place `var` write are expected to; a constructor
  such as `{*: m}` or `<T *: o>` is expected not to), whether formatting can
  emit it, the concrete form of the universal id (document path + node id,
  across local and online documents), and whether `===` on two identity-less
  operands is `false` or a compile error. Deliberately unruled on
  2026-09-03; the carrier is DO25. [OB10]
- **SO42** Instance type alteration (S2.1.5): the surface spelling, which
  declared fields must be satisfiable from the instance, and what happens to
  extras on reconstruction. Ruled to exist as reconstruction; otherwise
  undesigned. [OB18]
- **SO43** Type alteration — changing a nominal type during evaluation, and
  so every instance of it — is explicitly NOT ruled; it would relax S2.1.4(2)
  and is a different matter from SO42. [OB18]
- **SO41** Cross-reference form for document graphs under S9.1.5v2: an
  identity or key stored as data and resolved through its document, foreign-key
  style — the resolution API, its authority (S10.5.2), and its interaction with
  the symbol/path model are undesigned. [OB10]

**Concurrency**
- **SO20** O-D covers cross-isolate lifetime for shared graph Items (promote-on-share recommended). Thread workers currently copy data between heaps. Sharing graph Items still requires this ruling.
- **SO21** `select` surface syntax; a first-class static `handle` type.
- **SO22** Deferred opt-ins: blocking send, true selective receive, `unordered` streams, CPU-bound cancellation safepoints, Kahan accuracy modes, `sync` JS export annotation.

**Data processing**
- **SO23** PD4 join column-collision suffixes; PD5 `over(...)` scope on the generic engine; PD6 the exact `~`-binding spec for verbs/`on:`/`over`; PD7 relational `join()` vs string `join()` naming; PD16 window-in-for-clause form (proposed, unconfirmed).
- **SO24** PD12 sub-items: `on error` resume semantics (abort vs skip-record), handler scoping over multiple forced streams, interaction with cleanup.
- **SO25** Deferred group-by vocabulary: `having`-style filter, post-group `let`, extended aggregates, full/right/semi/anti joins, as-of join, pivot/melt.

**Sys funcs and surface**
- **SO26** RF6 mutator convention: updated-owner vs unit; and `splice`'s public result (owner / unit / removed members).
- **SO52** Which additional operations map to each effect, and what cache scope and invalidation govern resource input? How do future annotations compose with nested callable contracts? [Design_Procedural §1.1]
- **SO27** Whether debug logging inside `fn` is a permitted non-observable effect — the purity boundary's one undefined edge; best pre-decided before users ask. [Features §3.6]
- **SO44** Binder depth on function values: whether a binder (S11.4.8v2)
  over a function value selects its full signature (`fn (int) int`) where
  known, or only its colour (`fn`/`pn`). The full signature is the literal
  S4.2.2 reading; it meets S11.1.4v2's pending function-type variance.
  [C20.2]
- **SO29** General file write/append syntax beyond the live stdout sink in S10.1.4v2 (C6a: `into`/`onto` candidates); string interpolation syntax (note the `$` collision with quote splices); a set type; `assert`/`expect` unification.
- **SO31** The `<file>` element shape (name/size/mime, content as child) — pin with file-I/O spec.
- **SO32** Match extensions: pipe-context shorthand, string-pattern capture binding in arms, range patterns.
- **SO33** A10 residue: the aspirational generics text, `as` assertion semantics, and open-vs-closed map matching in assignment position — document or delete.
- **SO34** `emit()` vs `send()` — two event vocabularies coexist; state the boundary explicitly.
- **SO47** Whether an empty literal needle matches at every code-point boundary. `replace("abc", "", "-")` is `"abc"` and `find("abc", "")` is `[]`, and `\("")` is the same value (SP7), where ECMAScript and Python give `"-a-b-c-"`, `split("abc", "")` already splits at every boundary (S17.1.1), and an empty-matching pattern such as `\("\d"*)` already replaces there (S17.6.1). [SP21; [Lambda_Design_String_Pattern.md SPO14](../vibe/Lambda_Design_String_Pattern.md#9-open-issues-spo1spo14)]

- **SO51** Local imperative control in comprehensions: mutation of a
  containing `fn` local across iterations, `break`/`continue`, nonlocal
  `return`, partial-result collection and ordering/parallelization.
  S12.1.2v3 admits `while` and preserves existing `for` meanings; it does
  not choose these comprehension extensions. [Design_Procedural §6](../vibe/Lambda_Design_Procedural.md#6-loops-early-exit-and-the-effect-bit-together)

**Surface syntax**
- **SO35** A dedicated formal syntax document: S16 parks the surface-syntax rulings here because syntax and semantics are argued together, and one source beats two. If the grammar surface outgrows a section, extract S16 into a formal syntax spec and leave pointers — not a second, competing statement. [Design_Syntax]
- **SO38** Whether `|:` over a **map** should keep the surviving keys
  (yielding a map) rather than dropping them (yielding an array of values, the
  current behaviour recorded in S10.1.6). The pipe has the same question, and
  the two should answer it together: `~key` binds the key in both, so the key is
  observable to the predicate but absent from the result. An S10 container-
  shape question. [S10.1.2v4, S10.1.6]
- **SO36** Whether a `pn` call may appear nested inside an expression
  (`(pn_func(), 123)`, `if (exists(path)) …`), or only as a bare statement /
  the whole RHS of a binding — the A-normal-form effect-sequencing
  discipline. Deliberately split off from S16.6.8v2/S16.6.9 and left open
  (S16.6.7v2 keeps a procedure arrow's body braced so as not to prejudge it); the
  argument and cost survey live in
  [Design_Syntax §6 O5](../vibe/Lambda_Design_Syntax.md). An S12
  effect-boundary question. S7.6.7v5 admits procedure-handler expressions
  specifically; it does not settle the general bare-call question. [S12.1]
- **SO45** Whether a function type takes a suffix directly: `fn?`,
  `fn (x: int)?`, `fn ()[]`. S11.1.5v2 makes the return type optional, so
  after a return-less signature the suffix could only bind to the function
  type — while in `fn () int?` the same `?` belongs to the return type.
  Until ruled, the C parser rejects every direct suffix (it had accepted
  only `fn[]`), and grouping spells it: `(fn (x: int))?`, `(fn)[]`. The
  reference grammar rejects those direct suffixes too, including the tight
  exact count since 2026-10-29 ([LR02-25](<../vibe/Lambda_Issue_Ledger (fixed).md#lr02-25>)). `function?` is
  unaffected, since `function` is a base type name. [S11.1.5v2,
  S11.1.6v2]
- **SO46** How an element pattern spells *content must be empty*. S11.1.6v3 leaves content unconstrained when a pattern has no content section; a present-but-empty content pattern would mean *no children*, but no spelling is ruled — `<div ()>` and `<div null>` are candidates. The former `<div;>` is not one: S16.9.3 leaves `;` no role inside `<…>`, so it is a syntax error. [Shape_Transitions §7]
- **SO48** PDF file content: remaining object kinds, decimal encoding, virtual
  source containers, direct array/scalar contributions, readable retained
  children, indexing/equality/copy/mutation, and a
  single-pass byte-position API. The raw-fragment/dictionary subset does not
  settle these contracts. [PDF Output §5.6](../vibe/Lambda_Design_PDF_Output.md#56-what-the-virtual-list-resolves-and-what-remains)

## Appendix C — Decision-Record Index

| Section | Records | Where argued |
|---|---|---|
| S1 principles | C1–C18 distilled; Features §3.6 | `Lambda_Semantics_Formal.md`, `Lambda_Semantics_Features.md` |
| S2 value domain | C1, C1.6a, C2, C8.6-R; Design_Syntax §7.23, §7.27–§7.28; PTH1v2, PTH2v3, PTH3–PTH29, PTH81–PTH84 (S2.4.6), PTH85 (S2.4.7); Lambda_Expr_Path §Named context roots (S2.4.8); OB1–OB3, OB7–OB9, OB13–OB18 | `Lambda_Semantics_Formal.md`, `Lambda_Type_Path.md`, `Lambda_Type_Object.md` |
| S2.5.9v2 | Embedded NUL, the `\u0000` escape, and XML format errors | `Lambda_Type_String.md` §1.5, §7.1, `input/Input_XML.md` §XML Formatter |
| S2.6.6v2 | PDF raw file and dictionary MVP | `Lambda_Design_PDF_Output.md` §2, §5 |
| S3 truthiness | C2, C17 | ibid.; `Lambda_Semantics_Formal2.md` |
| S4 numerics | C3, C13, C14b/c, C16, C17; int v5 | `Lambda_Semantics_Formal2.md`, `Lambda_Semantics_Int_Type.md`, `Lambda_Semantics_Number_Model.md` |
| S5 equality | C8, C8.5, C8.5a, C8.6, C8.6-R, C8.7–C8.8, C9-4; OB4, OB10, OB16, OB19 | `Lambda_Semantics_Formal2.md`, `Lambda_Expr_Eq.md` (rationale only), `Lambda_Type_Object.md` |
| S6 ordering | C11, C11.4, C11.5; C8.8 (errors; sort retained); OB13 | `Lambda_Semantics_Formal2.md`, `Lambda_Type_Object.md` |
| S7 absence/errors | C5, C5.3, C5.3b, C14, C14a, C15, C15a/b; TE-4, TE-9, TE-13, TE-13.1, TE-15–TE-18, TE-16.1–TE-16.4, TE-18.1–TE-18.2; RF1–RF6; ER-D1–PD13; REH-D1–REH-D14; RA1 (S7.6.7v5, S7.11.2v2) | `Lambda_Design_Type_Enforcement.md`, `Lambda_Design_Type_Error_Handling.md`, `Lambda_Design_Sys_Func.md`, `Lambda_Design_Exec_Recovery.md`, `Lambda_Design_Runtime_Error_Handling.md`, `Lambda_Design_Runtime_Async.md` |
| S7.4.1v2–S7.4.2v4, S7.4.5v2–S7.4.6v3; S7.5.1v6, S7.5.3v3–S7.5.5; S11.4.2v3; S12.1.4v4, S12.3.4v2 | TE-13.2–TE-13.4 | `Lambda_Design_Type_Error_Handling.md` |
| S7.5.6–S7.5.7, S7.6.8–S7.6.9; S7.5.1v6, S7.6.1v9–S7.6.2v5, S7.6.5v4–S7.6.6v6; S10.1.7v4, S16.2.2v3, S16.2.6v2, S16.4.3v4 | TE-16.3–TE-16.4 | `Lambda_Design_Type_Error_Handling.md`, `Lambda_Design_Syntax.md` |
| S7.5.1v6, S7.5.2v4 | TE-13.1 | `Lambda_Design_Type_Error_Handling.md` |
| SI14v3; S7.7.1v3, S7.7.2v2, S7.7.4v2–S7.7.7v4; S11.4.1v5, S11.4.6v4, S11.4.7v3; S12.2.1v3 | TE-18.1–TE-18.2 | `Lambda_Design_Type_Error_Handling.md` |
| S7.6.1v9, S7.6.2v5, S7.6.6v6, S10.1.7v4, S16.4.3v4 | TE-16.2 | `Lambda_Design_Type_Error_Handling.md`, `Lambda_Design_Syntax.md` |
| S2.5.3v3, S2.5.4v3, S12.1.2v3; S7.6.1v9, S7.6.7v5 | Design_Procedural §2.4; TE-16.1 | `Lambda_Design_Procedural.md`, `Lambda_Design_Type_Error_Handling.md` |
| S8 membership | C5.3a, C5.3b, C21 (S8.2.2v4), C22 (the `of` axis); §8.0–8.3 records; OB4–OB5; Expr_Query §4.1 (S8.2.4v3), §4.4 and §12 (S8.2.5–S8.2.6) | `Lambda_Semantics_Formal2.md`, `Lambda_Type_Object.md`, `Lambda_Expr_Query.md` |
| S9 mutability | C4, C4.2a/b/c/e, C4.3, C5.3b, C12; CW16–CW28; RG14; Sys_Func RF7 (S9.1.3v4, S9.2.1v2) | `Lambda_Semantics_Formal.md`, `Lambda_Semantics_Formal2.md`, `Lambda_Design_Runtime_COW.md`, `Lambda_Design_Nested_Mutation.md`, `Lambda_Design_Runtime_Globals.md`, `Lambda_Typed_Array.md` (S9.3.2), `Lambda_Design_Sys_Func.md` (RF7) |
| S1.4v2, S2.5.3v3, S7.4.6v3, S7.6.1v9; S9.1.3v2–S9.1.4v2, S9.1.7v2; S12.1.2v3–S12.1.3v2; S16.4.3v4, S16.6.5v2, S16.6.7v3–S16.6.9v2 | Local imperative fn; confined shared pn captures (USER, 2026-11-02) | `Lambda_Design_Procedural.md` §2, §4–§6; `Lambda_Design_Syntax.md` §7.31; `Lambda_Design_Type_Error_Handling.md` |
| S10 operators | C6, C6.2–C6.4, C10; Design_Syntax §7.27; PTH3, PTH5–PTH6, PTH9–PTH10, PTH25–PTH29; Expr_Pipe §F.1–§F.7 (`|:` filter stage, `that` proviso, result kind, implicit fields) | `Lambda_Semantics_Formal2.md`, `Lambda_Design_Syntax.md`, `Lambda_Type_Path.md`, `Lambda_Expr_Pipe.md`, `Lambda_Typed_Array.md` (S10.2.4) |
| S10.1.2v6, S10.1.4v2 | Symmetric file endpoints for shell pipelines | [Shell piping](../vibe/Lambda_IO_Shell_Piping.md#writing-stdout-to-a-file) |
| S11 types | C7, C8.5c, C20; TE-1–TE-20, TE-23 (S11.4.12); OB13; Type_Pattern §1.3; Design_Syntax §7.28; SP1–SP21, SP24 | ibid.; `Lambda_Design_Type_Enforcement.md`, `Lambda_Type_Object.md`, `Lambda_Type_Pattern.md`, `Lambda_Design_Syntax.md`, `Lambda_Design_String_Pattern.md` |
| S11.5 | Physical binary schemas and native references | `Lambda_Type_Binary_Schema.md` §10 |
| S12 effects/resources | Features §3.5–3.7; Design_Procedural; Function_Arg; C19, C20; OB5–OB6; IO ZIP §2, §5; Reactive_UI §2.7 | `Lambda_Semantics_Formal2.md`, `Lambda_Semantics_Features.md`, `Lambda_Design_Procedural.md`, `Lambda_Design_Function_Arg.md`, `Lambda_Type_Object.md`, `Lambda_IO_Zip.md`, `Lambda_Design_Reactive_UI.md` |
| S13 concurrency | K11–K32; K30g (S13.3.1v2) | `Lambda_Design_Concurrency.md`, `Lambda_Pkg_Archive.md` (AR-O10) |
| S14.3.6v2 | Lambda items to process stdin | [Shell piping](../vibe/Lambda_IO_Shell_Piping.md#sending-lambda-items-to-stdin) |
| S14.3.5 | Incremental UTF-8 line semantics for live process stdout | [Shell piping](../vibe/Lambda_IO_Shell_Piping.md#mapping-and-filtering-stdout-by-line) |
| S14.3.4 | External stage statuses and pipeline completion | [Shell piping](../vibe/Lambda_IO_Shell_Piping.md#execution-and-completion) |
| S14 data processing | PD9–PD16; FC1–FC11; IO ZIP §5 | `Lambda_Design_Data_Processing.md`, `Lambda_Expr_For_Clauses.md`, `Lambda_IO_Zip.md` |
| S15 metaprogramming | C9, C9a | `Lambda_Semantics_Formal2.md` |
| S16 surface syntax | Design_Syntax §3–§7 (39 decided points); RI1–RI3 | `Lambda_Design_Syntax.md`, `Lambda_Design_Repl_Interp.md` |
| S17 system library | C18, C15b.1; IL2-I11, IL2-I12, IL2-I25; SP21–SP23; GRP28 | `Lambda_Semantics_Formal2.md`, `Lambda_Type_Int_Sized.md`, `Lambda_IO_Sysinfo.md`, `Lambda_Design_String_Pattern.md`, `Lib_Grep.md` |

The decision records preserve the full deliberations — every alternative that
lost and the arguments that did not persuade. This specification is their
distillation: the record governs the history; this document governs the
language.
