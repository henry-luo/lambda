# Lambda Formal Spec Index

> **Generated** by `utils/formal_index.py` — do not edit. After editing either
> formal spec run `make formal-index`; `make check-formal-index` (part of
> `make lint`) fails while this file is stale. Not normative: the specs win.

One row per ruling (`S#`/`D#`), invariant (`SI#`/`DI#`) and open issue
(`SO#`/`DO#`), with the spec line where it starts. `*` marks a ruling that is
not or only partly implemented (see the spec's Appendix A). To read a ruling
in full — including lines too long for a viewer — run
`python3 utils/formal_index.py D9.4.6` (an ID or a section such as `S4.5`).

## Semantics — [`Lambda_Formal_Semantics.md`](Lambda_Formal_Semantics.md) v105.2.0 (2027-01-01)

| ID | Line | Title |
|---|---|---|
| **§S1** | 53 | *Core Principles* |
| S1.1 | 58 | Emptiness is not nothingness |
| S1.2 | 60 | Values versus containers |
| S1.3 | 62 | Exactness lives in the exact tier |
| S1.4v2* | 66 | Mutation is visible or it does not exist |
| S1.5 | 72 | Set-oriented: absence flows, failure is deliberate |
| S1.6 | 75 | Representation is invisible |
| S1.7 | 78 | One symbol, one concept |
| S1.8 | 81 | Strings are never code |
| S1.9 | 83 | Equality is the root relation |
| S1.10v2* | 86 | The effect doctrine |
| S1.11 | 99 | References, not authorities |
| SI1 | 111 | Boxing invisibility |
| SI2 | 113 | COW unobservability |
| SI3v2 | 117 | Inference evaluation-invariance |
| SI4 | 136 | Equality laws |
| SI5 | 140 | Order refinement |
| SI6 | 142 | Printer injectivity |
| SI7 | 145 | Int totality |
| SI8 | 149 | Poison symmetry |
| SI9v2 | 153 | Truthiness tag-decidability |
| SI10 | 156 | Literal strictness, data totality |
| SI11 | 160 | Total reads, checked writes |
| SI12 | 163 | The length law |
| SI13 | 166 | No aliasing |
| SI14v3 | 169 | A binding's static type is never a lie |
| SI15 | 181 | Schedule invisibility |
| **§S2** | 188 | *The Value Domain* |
| **§S2.1** | 190 | *Types* |
| S2.1.1v4 | 192 | Scalars: `null`, `bool`, `int`, `integer`, `i64`, `u64`, sized ints `i8 i16 i32 u8 u16 u32`, `f16 f32`, … |
| S2.1.2 | 208 | `number` is a declared union only; |
| S2.1.3v2* | 210 | An object type `type T { … }` declares a structure of exactly one structural kind |
| S2.1.4* | 223 | A nominal instance is sealed to its type and open in its fields |
| S2.1.5* | 235 | Instance type alteration is reconstruction |
| **§S2.2** | 242 | *Empty and solid values* |
| S2.2.1 | 244 | `""` is a genuine `string` with `len 0` |
| S2.2.2v2 | 246 | `symbol` and `binary` are **solid types**: every value has `len ≥ 1` |
| S2.2.3 | 253 | Element construction normalizes empty text: `<e "">` ≡ `<e>` |
| S2.2.4 | 256 | An empty file is a childless `<file>` element, not an empty binary: existence lives in the container, content … |
| **§S2.3** | 259 | *Ordered storage, unordered equality* |
| S2.3.1v2 | 261 | Maps store keys in source/insertion order while map **equality compares keys unordered** (§S5.4) |
| **§S2.4** | 273 | *Paths* |
| S2.4.1v3* | 275 | The path escape captures an address |
| S2.4.2v6* | 286 | Every hierarchical address is a typed root plus ordered operations |
| S2.4.3v4* | 308 | An absolute access expression denotes its target node |
| S2.4.4v2* | 332 | Each evaluation's immutable resolver deterministically maps logical `/` prefixes, namespaces, and provider … |
| S2.4.5v6* | 342 | A file authority occupies the hostname position |
| S2.4.6v2* | 360 | A wildcard enumerates the hierarchy it reaches |
| S2.4.7v2* | 370 | A query over directory entries tests their node kinds |
| S2.4.8* | 378 | A named context root selects a value in the evaluation |
| **§S2.5** | 401 | *Lists and blocks* |
| S2.5.1v2 | 403 | A list spreads; an array does not |
| S2.5.2v2 | 413 | A for-expression produces a list, whatever its clauses |
| S2.5.3v3* | 416 | A functional block `{…}` produces a list |
| S2.5.4v3 | 426 | Declarations produce no result, not a `null` result |
| S2.5.5v2 | 437 | A list has at least two items |
| S2.5.6 | 452 | A list is transient; where it lands decides |
| S2.5.7v4 | 463 | A list is built, never computed: functions and pipes return an array for any sequence input; operators keep … |
| S2.5.8 | 488 | Text is placed as one value and walked as a sequence |
| S2.5.9v2 | 498 | NUL is a string code point |
| **§S2.6** | 505 | *Content* |
| S2.6.1v2 | 507 | Element content and script top level share one content model |
| S2.6.2 | 519 | Absent and empty items are dropped |
| S2.6.3 | 523 | Lists spread into content; arrays do not (S2.5.1v2) |
| S2.6.4 | 529 | Adjacent strings merge, adjacent binaries merge, nothing else does |
| S2.6.5 | 537 | Content stays normalized under mutation |
| S2.6.6v3* | 544 | An explicitly PDF-formatted file selects a byte-output destination |
| **§S3** | 576 | *Truthiness* |
| S3.1v2 | 578 | The falsy set is exactly **`null` · `false` · `""`** |
| S3.2v2 | 583 | Truth classification is decidable from the type tag alone |
| S3.3v3 | 588 | Consequences to teach: truthy-0 keeps `or` a safe coalescing operator (no `??` needed); |
| S3.4 | 597 | Logical evaluation preserves an encountered error |
| S3.5 | 604 | An `if` expression evaluates its condition once |
| **§S4** | 613 | *Numerics* |
| **§S4.1** | 628 | *The `int` type (v5: int53, total)* |
| S4.1.1 | 633 | The `int` domain is **{n ∈ ℤ : \|n\| ≤ 2⁵³−1} plus the three closure points `inf`/`-inf`/`nan`**, carried … |
| S4.1.2 | 639 | `int` arithmetic is **closed and total**: `+ - * div % neg abs`, bitwise `& \| ^`, shifts, and `**` never … |
| S4.1.3 | 644 | Aggregates use **mathematical-value semantics**: the result is the true sum if in band, `±inf` by the true … |
| S4.1.4 | 649 | `int ∥ i64`: poison has no `i64` home; |
| S4.1.5 | 653 | Machine ints are Go-aligned: runtime overflow wraps two's-complement; |
| S4.1.6 | 656 | A successful `int(x)` result is always an `int` |
| **§S4.2** | 667 | *Poison* |
| S4.2.1 | 669 | `int` and `float` share **one poison identity**, spelled bare `inf` / `-inf` / `nan` |
| S4.2.2 | 673 | A value shared across domains **types as its narrowest**: `type(nan)` → `int`; |
| S4.2.3 | 676 | Same-signed infinities are **one value** across all poison-bearing domains (`inf == decimal.inf`); |
| S4.2.4 | 680 | Classification flows up: widening admits poison with no check (`nan` flows into a `float` or `integer` … |
| S4.2.5* | 684 | Numerical domain outcomes stay numerical |
| **§S4.3** | 698 | *Literals and ingestion* |
| S4.3.1 | 700 | Literal type is **lexical, never value-selected**: a numeric literal is `int` iff it has no decimal point and … |
| S4.3.2 | 703 | An unsuffixed int-form literal outside ±(2⁵³−1) is a **compile error** |
| S4.3.3 | 705 | The suffix names the type: `n` = `integer` always; |
| S4.3.4 | 708 | Data cannot be rejected |
| **§S4.4** | 712 | *Promotion lattice* |
| S4.4.1 | 714 | One subsumption principle: `T1 ⊑ T2` iff every T1 value embeds **exactly** into T2 |
| S4.4.2 | 719 | Meets are **type-directed, never magnitude-directed**: int×int→int; |
| S4.4.3 | 722 | Every **bounded** integer type (`i8`…`u32`, `int`, `i64`, `u64`) meets `float` in **`float`**; |
| S4.4.4 | 726 | Sized×sized selects the smallest containing machine lane and stays there for `+ - *`, bitwise, shifts (`i8 + … |
| **§S4.5** | 731 | *Division and modulo* |
| S4.5.1 | 733 | A **literal** zero divisor (`x div 0`, `x % 0`) is a compile error; |
| S4.5.2 | 736 | `/` is true division, domain-selected: `int / int → float`; |
| S4.5.3 | 739 | `div` and `%` **stay in their operand domain**: `int div int → int`; |
| S4.5.4 | 744 | `div` truncates toward zero; |
| S4.5.5 | 747 | Vectorized integer division is per-lane: the result stays an int-family array with `inf`/`nan` at offending … |
| **§S4.6** | 751 | *Decimal* |
| S4.6.1 | 753 | `decimal` is one source-level type with invisible storage tiers (decimal128 when it fits, unbounded above); |
| S4.6.2 | 756 | `+ - *` are exact and may grow storage; |
| **§S4.7** | 761 | *Float ↔ decimal* |
| S4.7.1 | 763 | A float denotes its shortest round-trip decimal |
| **§S4.8** | 770 | *Printing* |
| S4.8.1 | 772 | Floats print as their shortest round-trip decimal; |
| S4.8.2 | 776 | Finite `int` values print as integers at every magnitude |
| **§S4.9** | 781 | *Guest boundary* |
| S4.9.1 | 783 | Numeric FFI is **type-directed, never value-directed** |
| **§S5** | 792 | *Equality* |
| **§S5.1** | 794 | *Error-preserving deep value equality* |
| S5.1.1v2 | 796 | `==` is deep, structural, value-based equality |
| S5.1.2v2 | 802 | NaN is unequal; errors propagate |
| S5.1.3 | 807 | Structural recursion is depth-limited; |
| S5.1.4v3* | 810 | `==` is the only **value** equality and compares content alone |
| S5.1.5* | 822 | Container equality recursively compares content and short-circuits |
| **§S5.2** | 833 | *Numbers* |
| S5.2.1v2 | 835 | Numeric equality is exact mathematical-value equality across ranks: `1 == 1.0 == 1n == 1.0m == 1.00m`; |
| **§S5.3** | 841 | *Sequences* |
| S5.3.1 | 843 | `range`, `list`, and `array` are one sequence family: `(1 to 3) == [1,2,3]`, element-wise in order |
| **§S5.4** | 847 | *Maps, objects, elements* |
| S5.4.1 | 849 | Map equality is key-unordered (JSON/XML, the document standards); |
| S5.4.2v3* | 851 | A nominal value equals only a value of the **same nominal type**, whatever its structural kind; |
| S5.4.3 | 861 | Element equality = tag + namespace, attributes as an unordered map (XML InfoSet), children ordered (document … |
| **§S5.5** | 864 | *Functions and types* |
| S5.5.1v2* | 866 | Function equality is **intensional**: same definition site + deep-equal captures |
| S5.5.2 | 873 | Type equality is **representational** |
| **§S5.6** | 877 | *Dedup, grouping, hashing* |
| S5.6.1v2* | 879 | `unique`, set semantics, and grouping use `==`: nulls group together and each `nan` stands alone |
| S5.6.2 | 884 | `a == b ⟹ hash(a) == hash(b)` wherever values are hashed: maps hash in canonically sorted key order; |
| **§S6** | 890 | *Ordering and Sort* |
| **§S6.1** | 892 | *Two relations, by design* |
| S6.1.1 | 896 | The comparison operators `< <= > >=` answer magnitude questions only |
| S6.1.2v2 | 902 | An error operand to `< <= > >=` propagates unchanged, including against null or nan |
| **§S6.2** | 907 | *The Lambda total order* |
| S6.2.1 | 909 | `sort` and `order by` use the separate total order:* > **null < false < true < number (by value) < datetime < … |
| S6.2.2v3 | 917 | The total order **totally refines `==`** |
| S6.2.3 | 925 | Sort is stable; |
| **§S7** | 930 | *Absence and Errors* |
| **§S7.1** | 934 | *Reads are total; writes are checked* |
| S7.1.1v3* | 936 | Every invalid member/index **read yields `null`** |
| S7.1.2v2 | 944 | Slices **clamp** to bounds and return an empty collection (or `""` for string results |
| S7.1.3v3* | 952 | Every invalid member/index **write fails with a language error**, subject to S7.4.1v2/S7.5 |
| **§S7.2** | 961 | *Indexing and `last`* |
| S7.2.1 | 963 | Indexing is 0-based; |
| S7.2.2 | 967 | Reaching from the end is the reserved word **`last`** = `len(container) − 1` of the innermost enclosing … |
| S7.2.3 | 972 | The two-homes rule |
| S7.2.4 | 976 | Functions never take the `last` keyword and never accept signed counts |
| **§S7.3** | 982 | *Aggregation* |
| S7.3.1 | 984 | A `null` input makes the aggregate `null` |
| S7.3.2 | 988 | Monoid identities: `sum([])` = 0, `prod([])` = 1; |
| **§S7.4** | 992 | *Ordinary errors and system faults* |
| S7.4.1v2 | 997 | Ordinary errors are values with uniform acknowledgement |
| S7.4.2v4 | 1003 | `T^` is shorthand for `T \| error` in every type position, including function returns |
| S7.4.3 | 1016 | System faults |
| S7.4.4 | 1020 | An error value is a first-class value carrying `code`, `message`, and source location; |
| S7.4.5v4* | 1027 | System `fn` failures and effectful-reader failures obey the same ordinary-error discipline |
| S7.4.6v3* | 1039 | `raise v` completes the enclosing callable early with an error |
| **§S7.5** | 1047 | *Acknowledgment* |
| S7.5.1v6 | 1049 | Acknowledgement follows possible ordinary-error outcomes |
| S7.5.2v4 | 1061 | Binding acknowledgement follows type admission |
| S7.5.3v3 | 1081 | `a or b` defaults only `null`, `false`, and `""`; |
| S7.5.4 | 1088 | Acknowledgement composes through error-preserving operations |
| S7.5.5v2 | 1096 | An unacknowledged fallible result may not be silently overwritten in a procedural sequence |
| S7.5.6 | 1109 | Explicit error classification acknowledges the tested outcome |
| S7.5.7 | 1117 | No `empty` keyword or predefined error-or-null shorthand |
| **§S7.6** | 1125 | *Discharge: handlers and postfix `^`* |
| S7.6.1v9* | 1127 | `e ^ { … ^ … }` is the unfiltered postfix error handler and is origin-independent |
| S7.6.2v5 | 1157 | The unfiltered and filtered handlers are left-associative postfix-primary forms `primary ^ { body }` and … |
| S7.6.3v3* | 1170 | Postfix `e^` propagates |
| S7.6.4 | 1181 | `?` is not propagation |
| S7.6.5v4* | 1184 | Retired split bindings `let a^err = e` and prefix error tests `^err` / `if (^err)` remain unavailable; |
| S7.6.6v6* | 1192 | Division of labor: `or` defaults ordinary falsy values and preserves errors; |
| S7.6.7v5* | 1200 | Procedure handlers produce values under the same rules as function handlers |
| S7.6.8 | 1209 | `e or^ { h }` combines ordinary-error recovery and falsy defaulting |
| S7.6.9 | 1219 | `e ^ErrorType { h }` handles matching ordinary errors |
| **§S7.7** | 1234 | *Validation outcomes and boundary behavior* |
| S7.7.1v3* | 1239 | Binding validation is an expression-level operation |
| S7.7.2v2 | 1247 | A deferred initializer binds its validation outcome |
| S7.7.3* | 1257 | A declared parameter guards at the **call site**: on failure the function is not entered and **the call … |
| S7.7.4v2 | 1261 | Whole-variable reassignment uses the initializer admission rules unchanged |
| S7.7.5v3 | 1272 | Initializer or whole-variable reassignment failure inside a loop does not skip its body or abandon the loop |
| S7.7.6v2* | 1279 | Element/field stores keep their separate failure contract |
| S7.7.7v4 | 1288 | Validation errors can be handled as ordinary values |
| **§S7.8** | 1296 | *Containers and errors* |
| S7.8.1* | 1298 | Acceptance is read from the **destination contract**, never from syntactic position |
| S7.8.2 | 1308 | Both spellings are visible in source: `[ f(x) ^ { 0 } for x in xs ]` → `int[]`, lane preserved; |
| **§S7.9** | 1315 | *What an error participates in* |
| S7.9.1 | 1320 | Type family participates |
| S7.9.2v3 | 1322 | Logical evaluation and comparisons propagate |
| S7.9.3 | 1329 | Value family propagates |
| S7.9.4 | 1335 | Containment is not participation |
| **§S7.10** | 1340 | *The sys-func return contract* |
| S7.10.1v3 | 1345 | Result shape is fixed by the contract, never by cardinality, for array, list, and text inputs: zero-to-many → … |
| S7.10.2v2 | 1351 | Admission is an explicit per-function contract: an **admissive** case has a meaningful no-answer reading and … |
| S7.10.3 | 1360 | No in-band sentinels, ever |
| S7.10.4 | 1366 | Error operands are rejected at the call boundary (parameters are `any \ error`), keeping "error operand" … |
| S7.10.5v3* | 1368 | Vectorized sys funcs are sequence-in, array-out (S2.5.7v4): array or list in → array out, one lane never … |
| S7.10.6 | 1374 | A mutator family picks one public convention (updated owner, or unit) and holds it; |
| S7.10.7 | 1377 | Query system functions are total on non-error inputs |
| **§S7.11** | 1386 | *System faults and recovery* |
| S7.11.1v2 | 1388 | Fault reasons are a closed, typed native set: stack overflow, side-stack exhaustion, out-of-memory, and … |
| S7.11.2v2 | 1394 | Faults pass transparently through `fn` frames; |
| S7.11.3 | 1401 | Transaction barriers (module init, hosted-guest entry) take priority over inner handlers: no handler may … |
| S7.11.4 | 1406 | Production containment is fail-stop: recoverable faults use recovery frames; |
| **§S8** | 1414 | *Membership and Iteration* |
| **§S8.1** | 1416 | *The `in`/`at`/`of` axis* |
| S8.1.1v2 | 1418 | Three axes, one key class each |
| S8.1.2v3 | 1433 | On elements and objects, `in` ranges over attribute values then children; |
| S8.1.3v2 | 1439 | Axis and arity are independent |
| **§S8.2** | 1458 | *The key space* |
| S8.2.1v5* | 1460 | A relative path subscript navigates from its receiver |
| S8.2.2v6* | 1489 | One name space, keyed by namespace and normalized spelling |
| S8.2.3* | 1524 | Methods are members of the type, never of the value |
| S8.2.4v3* | 1535 | Two subscript worlds: a type key answers as XPath, a positional selection as NumPy |
| S8.2.5 | 1537 | The item step `.*` and its closure |
| S8.2.6 | 1554 | A run is stepped set-at-a-time by every key kind except positional |
| **§S8.3** | 1576 | *`len`* |
| S8.3.1v3 | 1578 | The law: **`len(x)` is the number of iterations `for (i in x)` performs.** Consequences, not separate rules: … |
| S8.3.2* | 1591 | Lazy sequences: a forceable stream's `len` forces and returns the actual size; |
| S8.3.3v3 | 1596 | Two lengths: `len` measures content; |
| **§S8.4** | 1607 | *Projections* |
| S8.4.1v2 | 1609 | `keys(c)` ≡ `[for (k, v in c) k]`; |
| **§S9** | 1618 | *Mutability: Mutable Value Semantics* |
| **§S9.1** | 1620 | *The model* |
| S9.1.1 | 1627 | `let` is final: nothing reachable through a `let` binding ever changes |
| S9.1.2 | 1632 | Binding, assignment, and construction copy, observably, for every container kind |
| S9.1.3v4* | 1635 | `var` parameters (`pn f(var a: T)`) are explicit inout borrows; |
| S9.1.4v2* | 1650 | Capture permissions follow the callable's colour |
| S9.1.5v2 | 1664 | No reference cells; |
| S9.1.6* | 1670 | Member/index assignment may update or add only a member admitted by the container's existing key domain; |
| S9.1.7v2* | 1679 | No module-level mutable binding |
| **§S9.2** | 1691 | *Covariance, borrows, and views* |
| S9.2.1v2 | 1693 | *Covariance where values copy, invariance where they're borrowed*: `int[] <: any[]` holds for `is`, reads, … |
| S9.2.2v2* | 1699 | Read views are first-class values with snapshot semantics (a zero-copy slice observably behaves as a copy … |
| S9.2.3* | 1707 | Iterating a `var` container walks the entry-time value: the loop share-marks at the head, and the first … |
| S9.2.4v2* | 1711 | A **view-state** `var` may not be passed as a `var` argument (no call-site check can see the callee's … |
| **§S9.3** | 1719 | *Construction captures values* |
| S9.3.1* | 1721 | Placing a value into a container captures it **by value** at every constructor and insertion point |
| S9.3.2 | 1727 | Construction preserves each element's type and precision |
| **§S10** | 1745 | *Operators* |
| **§S10.1** | 1747 | *Union, pipe, and filter* |
| S10.1.1v5* | 1749 | `\|`, `&` and `!` are the type operators |
| S10.1.2v7* | 1750 | The pipe is dual-mode on a parse-time syntactic test: a body with a **free current-item or key reference** is … |
| S10.1.3 | 1764 | `~` is lexically scoped to the RHS of its pipe; |
| S10.1.4v2* | 1768 | In a procedural context, a whole-value pipe from live process stdout to a local file path writes the exact … |
| S10.1.5v3 | 1773 | `that` is the single-value proviso |
| S10.1.6v3* | 1789 | `\|:` is the filter stage of the pipe family |
| S10.1.7v4* | 1813 | A body about one subject may leave `~` implicit; the pipe family always spells it |
| **§S10.2** | 1849 | *Vectorization* |
| S10.2.1 | 1851 | Arithmetic `+ - * /` is vectorized (element-wise with broadcasting) |
| S10.2.2v2* | 1856 | Bare comparisons `< <= > >=` are **scalar-only**, never element-wise (a mask is a container, containers are … |
| S10.2.3 | 1864 | Mask consumption is explicit and non-magical: `sum(mask)` counts true lanes; |
| S10.2.4 | 1868 | Element-wise arithmetic promotes exactly as scalar arithmetic does: each result element has the type the … |
| **§S10.3** | 1883 | *Keyword operators* |
| S10.3.1v3 | 1885 | `and or not is in to div that at eq ne lt le gt ge` |
| **§S10.4** | 1894 | *Parent navigation* |
| S10.4.1* | 1896 | Postfix `.~~` is the parent-navigation step at the ordinary member/index precedence tier; |
| S10.4.2* | 1902 | Bare `~~` is exactly `~.~~`: it is valid exactly where `~` is bound, selects the innermost current-value … |
| S10.4.3v2* | 1908 | Contextual parent navigation is occurrence-based and carries lineage in the evaluation context as a … |
| **§S10.5** | 1915 | *Root navigation* |
| S10.5.1* | 1917 | `/` is the one root-selection operation |
| S10.5.2* | 1922 | For a path, `./` selects its logical or provider/authority anchor |
| S10.5.3v2* | 1927 | Dynamic root navigation is occurrence-based |
| **§S10.6** | 1932 | *Concatenation* |
| S10.6.1v3* | 1934 | A path right operand selects address composition |
| **§S11** | 1956 | *Types and Patterns* |
| **§S11.1** | 1958 | *Types compose like values* |
| S11.1.1v3* | 1960 | A bracket type is a structural pattern whose positions mix values, types, and occurrence runs freely: `[1, … |
| S11.1.2v4 | 1971 | String and symbol structural patterns share the delimiter `\( ... )`; quotes and named patterns determine one … |
| S11.1.3 | 2006 | A range type `X to Y` denotes inclusive membership in the consecutive values between its bounds |
| S11.1.4v2 | 2014 | The binary type relation is spelled `<:` |
| S11.1.5v4* | 2024 | Three function types: `fn`, `pn`, and their union `function` |
| S11.1.6v3 | 2042 | Two type families, split by concept: a run and an array |
| S11.1.7* | 2069 | `none` is the empty type |
| **§S11.2** | 2071 | *Match* |
| S11.2.1 | 2073 | `match` is a **type match**: arms are type expressions tried in order, first match wins, no fall-through; |
| S11.2.2 | 2080 | Poison is unequal, not untypeable: `case float:` catches nan, `case error:` catches errors; |
| S11.2.3* | 2085 | Exhaustiveness is compiler-checked: unions need every constituent, `bool` both arms, `T?` needs `T` and … |
| **§S11.3** | 2090 | *Structural `is`, nominal objects* |
| S11.3.1v2 | 2092 | `is` is structural for maps/arrays/elements (extra fields permitted; |
| **§S11.4** | 2101 | *Declared types are contracts* |
| S11.4.1v5* | 2105 | An annotation is a strict **admission contract**, not a hint |
| S11.4.2v3* | 2123 | Signatures spell both failure dimensions: plain successful `T` excludes null and error; |
| S11.4.3 | 2134 | `any` is the top type and includes error; |
| S11.4.4 | 2140 | *When the user is explicit, we check explicitly*: an explicitly declared error possibility cannot enter a … |
| S11.4.5* | 2145 | Deferred numeric admission is **value-aware**: an exactly-embedding value passes and is re-represented … |
| S11.4.6v4* | 2150 | User-defined types are enforced by the validator: deep, on first crossing, yielding an admitted value or a … |
| S11.4.7v3* | 2162 | Validation and discharge follow §S7.7–S7.8: deferred initializer and whole-variable reassignment checks … |
| S11.4.8v2 | 2166 | A function signature may establish a **type binder** with an explicit `T: type` parameter, a … |
| S11.4.9 | 2183 | A system-function registry row may declare a **type relation** from one call argument to its success result |
| S11.4.10* | 2196 | Verified at the crossing, valid while unchanged |
| S11.4.11 | 2208 | A `that` predicate is an `fn` body over the scope it is written in |
| S11.4.12v2* | 2221 | A type name binds for its whole scope and never reads as `any` |
| **§S11.5** | 2225 | *Physical binary schemas* |
| S11.5.1v2* | 2227 | `type A : binary & {…} { field: T & {…}, … }` declares a physical binary layout |
| S11.5.2* | 2238 | `binary_decode(bytes, A)` returns a lazy, read-only element backed by its byte source and schema |
| S11.5.3v3* | 2244 | A native schema names a host binding |
| S11.5.4 | 2251 | A native pointer field `T[n] & {pointer: 'native'}` exposes a lazy read-only array of contiguous fixed-width … |
| S11.5.5 | 2264 | `binary_decode_at(bytes, A, offset)` decodes a buffer record at a nonnegative integer byte offset in the … |
| S11.5.6 | 2274 | `binary_encode(value, A)` writes an immutable binary from a map, a childless element or a decoded buffer … |
| S11.5.7 | 2288 | `binary_assemble(parts)` places uniquely named record and byte parts in array order |
| S11.5.8 | 2295 | `binary_encode(value, grammar)` accepts an eligible byte grammar or one of its syntax rules |
| **§S12** | 2306 | *Functions, Effects, Resources* |
| **§S12.1** | 2308 | *Purity and effect bounds* |
| S12.1.1v5* | 2310 | `fn` is pure and deterministic under any schedule |
| S12.1.2v3* | 2324 | Local imperative control is admitted in `fn` and `pn` |
| S12.1.3v6* | 2343 | A `view` or `edit` template may have a `function` body |
| S12.1.4v7* | 2359 | A `function` combines its own generative effects with the effects of its polymorphic arguments |
| S12.1.5v2 | 2385 | Presentation authority by state tier |
| S12.1.6v3* | 2399 | A procedure can declare an upper bound on its effects |
| **§S12.2** | 2414 | *Assignment* |
| S12.2.1v3* | 2416 | `let` bindings and parameters are immutable; |
| S12.2.2 | 2425 | Element mutation is defined on both faces: `elem.attr = v` as map-field assignment; |
| **§S12.3** | 2429 | *The call contract* |
| S12.3.1 | 2431 | A function has at most **16 source-language argument slots** (a rest collector consumes one); |
| S12.3.2 | 2435 | Two dynamic-call restrictions are deliberate: a dynamic call with named arguments is rejected, and a dynamic … |
| S12.3.3v2* | 2438 | Member access is resolution, not membership |
| S12.3.4v2* | 2460 | `call(f, args)` is the dynamic-application form |
| S12.3.5v2 | 2473 | Spread splices into containers, never into an argument list; the spelling follows the container's shape |
| S12.3.6 | 2488 | No arity overloading for user definitions |
| S12.3.7* | 2497 | User definitions shadow system functions — user-first, module-lexical, warned |
| **§S12.4** | 2516 | *Resources* |
| S12.4.1v3* | 2521 | `open()` is resource acquisition and is `pn`-only |
| S12.4.2* | 2532 | A resource auto-closes at the end of its enclosing **block**; |
| S12.4.3* | 2539 | No `defer`, `with`, or `finally` keyword: auto-close is the only user-facing cleanup mechanism; |
| S12.4.4v4* | 2544 | An `open` block that scopes a transaction commits it on a clean, successful exit, including when a `return`, … |
| **§S13** | 2562 | *Concurrency* |
| **§S13.1** | 2567 | *Tasks and workers* |
| S13.1.1v3 | 2569 | `start` is a builtin `pn`, not a keyword |
| S13.1.2v2 | 2576 | Calls are **colorless**: `f(x)` synchronously yields the value and may suspend invisibly (`f(x)` ≡ … |
| S13.1.3v2* | 2581 | Two tiers, one handle vocabulary: tasks (`start(f, [x])`, shared context) and isolated workers (`start(f, … |
| S13.1.4 | 2587 | The capture rule |
| S13.1.5 | 2591 | Failures are values; faults are not |
| **§S13.2** | 2597 | *Messaging* |
| S13.2.1 | 2599 | Handle = address; |
| S13.2.2 | 2604 | `send(h, msg)` never blocks and returns `ok^`: a full mailbox is the error value `'mailbox_full'` |
| S13.2.3 | 2608 | Ordering: per-sender FIFO; |
| **§S13.3** | 2613 | *Scope and cancellation* |
| S13.3.1v2 | 2615 | A started handle is a scoped resource owned by the nearest lexical block: normal exit **joins**; |
| S13.3.2 | 2623 | Cancellation is an error value at park points (`'cancelled'`), unwinding by ordinary `^` propagation with … |
| **§S13.4** | 2629 | *Determinism* |
| S13.4.1* | 2631 | Builtin numeric reductions (`sum`, `avg`, `prod`, `variance`, dot, `min`/`max` join) are … |
| S13.4.2* | 2637 | In stream pipelines, `fn` stages auto-parallelize and are **ordered by default** (a re-sequencing buffer … |
| **§S14** | 2643 | *Data Processing* |
| **§S14.1** | 2645 | *For-clause grouping and joins* |
| S14.1.1v2 | 2647 | `group by KEY [as NAME], … into g` binds, for each group, **every key under its name** and **`g` to the … |
| S14.1.2v2 | 2654 | Key equality is `==` with numeric-tower coherence (`1` and `1.0` group together); |
| S14.1.3 | 2667 | Join `on` is restricted to conjunctions of equality tests (non-equi conditions are a compile error pointing … |
| **§S14.2** | 2673 | *Verbs and windows** |
| S14.2.1* | 2675 | The verb surface is generic over row-oriented data |
| S14.2.2* | 2679 | Column references in verb arguments are `~.field` (the pipe current-item reference extended into verb scope; |
| **§S14.3** | 2684 | *Streams and laziness** |
| S14.3.1v3* | 2686 | `input()` is eager, `stream()` lazy |
| S14.3.2* | 2700 | Two stream kinds: value-backed streams are true values (re-forcible, usable in `fn`); |
| S14.3.3* | 2704 | Handles are stream sources/sinks (`stream(h)`, `send_to(h)`); |
| S14.3.4* | 2708 | A shell pipeline reports an unexpected failure in any stage at completion |
| S14.3.5* | 2712 | Per-item pipes on live process stdout consume UTF-8 lines |
| S14.3.6v2* | 2718 | A list, array or stream of Lambda values piped to an external command supplies its stdin |
| **§S15** | 2726 | *Metaprogramming* |
| S15.1 | 2728 | Lambda is homoiconic through elements: the canonical AST is an element tree in the ambient **`lm.` … |
| S15.2 | 2733 | Element literals are inverted quasiquotation: expression children evaluate (splice); |
| S15.3* | 2737 | `input(f, 'lambda')` parses Lambda source into the `lm.` AST; |
| S15.4 | 2743 | `name(item)` is the shadow-proof accessor for intrinsic names (element tag, function name, type name); |
| **§S16** | 2750 | *Surface Syntax* |
| **§S16.1** | 2758 | *Whitespace and separation* |
| S16.1.1* | 2760 | Line breaks carry no meaning |
| S16.1.2v2* | 2765 | `;` is a **strict separator** between statements |
| S16.1.3v2* | 2771 | Adjacent statements need **no separator** when the second begins with a token that cannot continue the first, … |
| **§S16.2** | 2782 | *Line-start classification* |
| S16.2.1* | 2784 | An **incomplete** expression continues across a line break unconditionally: a trailing operator, an unclosed … |
| S16.2.2v3* | 2787 | After a **complete** expression, a line-start token that can only continue an expression does continue it: … |
| S16.2.3v3* | 2793 | After an **open-tail** statement (S16.1.3v2), a line-start **dual-role** token |
| S16.2.4v3* | 2807 | One carve-out: `.` followed by a step other than a digit |
| S16.2.5* | 2815 | `return` followed by a line break and a start token returns that value: `return` ⏎ `42` is `return 42` |
| S16.2.6v2* | 2820 | Handler bodies open on the same line as their introducer: `e ^ { h }`, `e ^ErrorType { h }`, `e or^ { h }` |
| **§S16.3** | 2827 | *Juxtaposition* |
| S16.3.1* | 2829 | Juxtaposition **sequences, never combines.** Adjacent expressions are separate statements or content items; |
| **§S16.4** | 2837 | *Braces* |
| S16.4.1v4* | 2839 | Interior decides, wherever braces are an expression |
| S16.4.2v2 | 2854 | Empty `{}` resolves by context, and only where a tie exists |
| S16.4.3v4* | 2865 | Declaration braces are structural and never read as maps |
| **§S16.5** | 2893 | *Element scope* |
| S16.5.1v2* | 2895 | In an exposed element attribute value or bare content expression, `< > <= >=` **are not operators**: `>` … |
| **§S16.6** | 2909 | *Control forms* |
| S16.6.1* | 2911 | `if`, `for`, and `while` each have **one node with two spellings**: parenthesized head with any-expression … |
| S16.6.2* | 2916 | `(` immediately after `if` or `while` **commits** to the parenthesized spelling |
| S16.6.3* | 2921 | `else` is **optional** in both spellings |
| S16.6.4* | 2924 | `match` keeps its single braced form: its braces delimit an arm list, not a body, so no parenthesized … |
| S16.6.5v2* | 2927 | Control capability and call effects are separate |
| S16.6.6* | 2935 | Control statements require braces |
| S16.6.7v3* | 2944 | A procedure's body is always the braced statement block, and the arrow is the one anonymous function |
| S16.6.8v3* | 2961 | An imperative control block is a statement, not a general expression |
| S16.6.9v2* | 2970 | Branch homogeneity |
| **§S16.7** | 2981 | *Script top level* |
| S16.7.1 | 2983 | A script's top level is element content, not a list |
| S16.7.2v2 | 2991 | Nulls and empty strings are dropped (S2.6.2) |
| S16.7.3v2 | 2996 | Lists spread and adjacent strings or binaries merge (S2.6.3, S2.6.4) |
| S16.7.4 | 2999 | A REPL entry echoes its value unless it is declarations only |
| S16.7.5 | 3006 | A session top level rebinds nothing |
| S16.7.6 | 3011 | Two session kinds |
| S16.7.7v2* | 3020 | A script can enter a generative context explicitly |
| **§S16.8** | 3031 | *Lexical forms* |
| S16.8.1 | 3033 | `not` is the one logical negation |
| S16.8.2 | 3037 | `not` binds loose |
| S16.8.3 | 3040 | Numeric spelling |
| S16.8.4* | 3044 | No implicit adjacent-literal concatenation |
| S16.8.5 | 3049 | Unary `+` is kept |
| S16.8.6v4 | 3052 | `*` is spread; `*` and `...` are two wildcard families, not one |
| S16.8.7 | 3064 | A single-quoted literal is a symbol, not a string |
| S16.8.8* | 3068 | The backtick syntax space is reserved and must not be spent otherwise |
| S16.8.9v2 | 3072 | Computed keys: `[expr]: val` |
| S16.8.10 | 3085 | Computed element tags: `<[expr] …>` |
| **§S16.9** | 3095 | *Declarations, elements, paths* |
| S16.9.1 | 3097 | `pub` is a uniform prefix modifier |
| S16.9.2* | 3100 | The **`apply;` fused token is retired**: bare `apply` is the keyword statement, disambiguated from … |
| S16.9.3 | 3103 | `;` has exactly one role language-wide: statement separation |
| S16.9.4v2* | 3114 | `\.` introduces a path reference in expression position |
| S16.9.5 | 3119 | `a?: T` marks an optional field |
| S16.9.6 | 3124 | `.` is the only import separator |
| S16.9.7 | 3128 | A rest parameter `...` closes a parameter list |
| S16.9.8 | 3133 | An import path's first token picks one of three roots |
| **§S16.10** | 3150 | *Keywords as names* |
| S16.10.1v3* | 3152 | Keywords never name bindings — where they could capture |
| S16.10.2* | 3184 | Data names admit keywords |
| S16.10.3* | 3201 | Member steps admit keywords |
| S16.10.4 | 3206 | A value name must resolve at compile time |
| **§S17** | 3218 | *System Library* |
| **§S17.1** | 3223 | *String splitting* |
| S17.1.1 | 3225 | `split` follows ECMAScript `String.prototype.split` |
| **§S17.2** | 3244 | *The system-function namespace* |
| S17.2.1 | 3246 | System functions live at `lambda.sys.*`, and the prelude imports them unqualified |
| S17.2.2 | 3252 | `lambda.sys.f` is the escape from a shadow |
| **§S17.3** | 3262 | *Process information* |
| S17.3.1v2* | 3264 | `~proc.argv` and `sys.proc.self.argv` read the same argument vector |
| **§S17.4** | 3271 | *String search positions* |
| S17.4.1 | 3273 | A text search result uses its source's code-point index domain |
| **§S17.5** | 3279 | *Sized integer conversions* |
| S17.5.1 | 3281 | Sized integer conversions use the type names as callable constructors |
| **§S17.6** | 3287 | *String replacement* |
| S17.6.1 | 3289 | `replace` steps through matches as ECMAScript `String.prototype.replaceAll` does, and inserts its replacement … |
| **§S17.7** | 3302 | *Letter case* |
| S17.7.1 | 3304 | Case-insensitive matching folds by Unicode simple case folding |
| S17.7.2 | 3316 | `lower` and `upper` map by Unicode full case mapping |
| **§S17.8** | 3324 | *Option maps* |
| S17.8.1* | 3326 | An option name a system function does not define is a compile-time error where the compiler can see it, and a … |
| SO1 | 3487 | Sized-lane `div`/`%`: [Number_Model §3.3.2](../vibe/Lambda_Semantics_Number_Model.md) says sized×sized `div` … |
| SO2 | 3488 | Int v5 §5 details: poison-algebra table ratification; |
| SO3 | 3489 | The `int?` fourth lane value (`INT_LANE_NULL`) is undocumented in the Int_Type sentinel table; |
| SO4 | 3490 | Bitwise semantics were ruled (S4.1.2), but the interaction with the retired sparse band in old goldens needs … |
| SO50 | 3493 | Error-preserving comparison follow-ups: canonical field traversal for key-unordered maps, selection among … |
| SO5 | 3499 | TE-17 transitivity: does discharging `(int \| error)[]` re-narrow in place, or only by copy? Copy is the safe … |
| SO6 | 3500 | Lazy/streaming `for` bodies vs typed-lane destinations (boxed-until-proven presumed, undecided); |
| SO7 | 3501 | TE-5 R5 sticky `any`; |
| SO8 | 3502 | Should `is` become value-aware? Deliberately undecided (S11.3.1v2 records the intentional asymmetry) |
| SO9 | 3503 | A surface spelling for `any \ error` (the `!` exclusion operator route is broken |
| SO10 | 3504 | A deep "does this data contain an error anywhere?" check (`valid(item)`-shaped) |
| SO13 | 3507 | COW granularity on large documents: node representation for spine-copying, refcount discipline for … |
| SO14 | 3508 | Nested-mutation ergonomics (`t.nodes[i].value`): path-shaped `var` borrows, `_modify`-style accessors, or … |
| SO15 | 3509 | Exclusivity granularity endpoint (whole-base vs blessed splitters vs dynamic bookkeeping) |
| SO16 | 3510 | Close-error routing (double fault): proposed |
| SO17 | 3511 | Resource-carrying-type containment rules (when a wrapping value is itself resource-typed) |
| SO18 | 3512 | Snapshot iteration (C4.2d) |
| SO19 | 3513 | Root and upward-parent navigation are resolved by S10.4.3v2, S10.5.3v2 / PTH10, PTH29: lineage lives in a … |
| SO39 | 3517 | Node identity (S5.1.4v2): which operations preserve an identity (a COW detach and an in-place `var` write are … |
| SO42 | 3524 | Instance type alteration (S2.1.5): the surface spelling, which declared fields must be satisfiable from the … |
| SO43 | 3528 | Type alteration |
| SO41 | 3531 | Cross-reference form for document graphs under S9.1.5v2: an identity or key stored as data and resolved … |
| SO20 | 3537 | O-D covers cross-isolate lifetime for shared graph Items (promote-on-share recommended) |
| SO21 | 3538 | `select` surface syntax; |
| SO22 | 3539 | Deferred opt-ins: blocking send, true selective receive, `unordered` streams, CPU-bound cancellation … |
| SO23 | 3542 | PD4 join column-collision suffixes; |
| SO24 | 3543 | PD12 sub-items: `on error` resume semantics (abort vs skip-record), handler scoping over multiple forced … |
| SO25 | 3544 | Deferred group-by vocabulary: `having`-style filter, post-group `let`, extended aggregates, … |
| SO26 | 3547 | RF6 mutator convention: updated-owner vs unit; |
| SO52 | 3548 | Which additional operations map to each effect, and what cache scope and invalidation govern resource input? … |
| SO27 | 3549 | Whether debug logging inside `fn` is a permitted non-observable effect |
| SO44 | 3550 | Binder depth on function values: whether a binder (S11.4.8v2) over a function value selects its full … |
| SO29 | 3555 | General file write/append syntax beyond the live stdout sink in S10.1.4v2 (C6a: `into`/`onto` candidates); |
| SO31 | 3556 | The `<file>` element shape (name/size/mime, content as child) |
| SO32 | 3557 | Match extensions: pipe-context shorthand, string-pattern capture binding in arms, range patterns |
| SO33 | 3558 | A10 residue: the aspirational generics text, `as` assertion semantics, and open-vs-closed map matching in … |
| SO34 | 3559 | `emit()` vs `send()` |
| SO47 | 3560 | Whether an empty literal needle matches at every code-point boundary |
| SO51 | 3562 | Local imperative control in comprehensions: mutation of a containing `fn` local across iterations, … |
| SO35 | 3569 | A dedicated formal syntax document: S16 parks the surface-syntax rulings here because syntax and semantics … |
| SO38 | 3570 | Whether `\|:` over a **map** should keep the surviving keys (yielding a map) rather than dropping them … |
| SO36 | 3576 | Whether a `pn` call may appear nested inside an expression (`(pn_func(), 123)`, `if (exists(path)) …`), or … |
| SO45 | 3585 | Whether a function type takes a suffix directly: `fn?`, `fn (x: int)?`, `fn ()[]` |
| SO46 | 3595 | How an element pattern spells *content must be empty* |
| SO48 | 3596 | PDF file content: remaining object kinds, decimal encoding, virtual source containers, direct array/scalar … |

## Design — [`Lambda_Formal_Design.md`](Lambda_Formal_Design.md) v77.0.0 (2027-01-02)

| ID | Line | Title |
|---|---|---|
| **§D1** | 57 | *Architecture Principles* |
| D1.1 | 62 | One host, many bundles |
| D1.2* | 68 | `Item` is the only value currency at a host boundary |
| D1.3* | 75 | Guests share the host substrate |
| D1.4* | 84 | A language failure returns through every frame |
| D1.5* | 97 | Precise GC everywhere, permanently |
| D1.6 | 104 | MIR Direct is the only compiler back end |
| D1.7 | 107 | Source is the distribution format |
| D1.8 | 111 | Carry decisions forward; never recover them |
| D1.9 | 115 | Fail closed |
| D1.10 | 120 | Enforcement is part of the design |
| DI1 | 132 | The Item contract |
| DI2 | 136 | Canonical encoding |
| DI3 | 140 | The tag budget has an owner |
| DI4 | 143 | Lane sentinels are private |
| DI5 | 146 | No sentinel laundering |
| DI6 | 150 | The GC sees only pointers |
| DI7 | 153 | No scalar cells in the GC heap |
| DI8 | 156 | ArrayNum is null-free |
| DI9 | 159 | Containers own their scalars |
| DI10 | 163 | The safepoint contract |
| DI11 | 167 | One context, no fixed addresses |
| DI12 | 170 | Hot paths have no locks |
| DI13 | 173 | Representation is carried |
| DI14 | 176 | Entry integrity |
| DI15 | 179 | No language failure skips a frame |
| DI16 | 184 | Initialization is a transaction |
| DI17 | 187 | One value currency |
| DI18 | 190 | The emission ratchet |
| DI19 | 192 | The COW bit |
| DI20 | 195 | Native lanes are error-free |
| **§D2** | 201 | *Value Representation* |
| **§D2.1** | 206 | *The Item model* |
| D2.1.1 | 208 | An Item is one word with three storage classes |
| D2.1.2 | 220 | One interface gives the semantic type |
| D2.1.3 | 225 | Extend containers by layers, not by tags |
| D2.1.4 | 230 | Construction is canonical |
| D2.1.5* | 234 | Design the lifecycle with the storage class |
| D2.1.6 | 238 | Some decisions are one-way doors |
| **§D2.2** | 244 | *Numbers* |
| D2.2.1 | 246 | Common doubles are inline |
| D2.2.2 | 250 | The int carrier has a private native lane |
| D2.2.3 | 256 | Wide scalars have no inline form |
| D2.2.4 | 261 | Decimal tiers are invisible |
| D2.2.5 | 267 | In MVP-Lmd, Lambda `int` is a private subtype of JS Number |
| **§D2.3** | 276 | *Representation discipline* |
| D2.3.1 | 280 | Boxing is representation only |
| D2.3.2 | 283 | A typed function has a native entry and a boxed entry |
| D2.3.3* | 289 | Never cast an Item to a container pointer blindly |
| D2.3.4* | 294 | Four facts have four owners |
| D2.3.5* | 303 | A carrier conversion is not a semantic coercion |
| **§D2.4** | 309 | *The nullable native lane* |
| D2.4.1* | 311 | An optional keeps a native carrier |
| D2.4.2 | 320 | Each lane has one null code |
| D2.4.3 | 328 | Representation follows the full inferred contract |
| **§D2.5** | 334 | *The error-free lane* |
| D2.5.1 | 339 | No native lane holds an error |
| D2.5.2* | 345 | The emitter keeps errors out of unboxed operators |
| D2.5.3* | 350 | Lane entry needs a static proof |
| **§D2.6** | 362 | *Scalar ownership* |
| D2.6.1 | 364 | No standalone scalar cell in the GC heap |
| D2.6.2 | 370 | A container owns its wide scalars |
| **§D3** | 376 | *Containers and Shapes* |
| **§D3.1** | 378 | *The container model* |
| D3.1.1* | 380 | One container hierarchy: map, array, element |
| D3.1.2* | 395 | Sealed types permit cached layout |
| D3.1.3* | 401 | Node identity is data, never an address |
| D3.1.4* | 405 | A bound method is a closure over its receiver |
| D3.1.5* | 411 | A JavaScript object is a nominal Lambda map |
| **§D3.2** | 419 | *Arrays* |
| D3.2.1 | 421 | There are three physical array forms |
| D3.2.2* | 428 | ArrayNum is non-null and invisible |
| **§D3.3** | 436 | *The append discipline* |
| D3.3.1 | 438 | The destination selects the append |
| **§D3.4** | 455 | *Shapes* |
| D3.4.1v2 | 457 | Shape layout is ABI |
| D3.4.2 | 464 | Shape identity is structural |
| D3.4.3 | 469 | Shapes share through a transition tree |
| D3.4.4* | 480 | Shape names follow the name identity rule |
| D3.4.5 | 489 | The exact shape always describes the stored bytes |
| D3.4.6 | 495 | Shapes carry the lane descriptor |
| D3.4.7 | 499 | JavaScript class metadata refines runtime shapes |
| **§D3.5** | 507 | *Virtual output lists* |
| D3.5.1* | 509 | A virtual output list carries its builder |
| **§D4** | 520 | *Types* |
| **§D4.1** | 525 | *Type values* |
| D4.1.1* | 527 | A type value is a `Type*` graph |
| D4.1.2 | 535 | Types compose as values and compare by representation |
| D4.1.3 | 540 | Reflection uses operators and functions |
| D4.1.4 | 544 | A type binder has a stable slot |
| **§D4.2** | 554 | *Subtyping and validation* |
| D4.2.1 | 556 | One subtype model, three operations |
| D4.2.2 | 563 | `<:` spells the subtype relation |
| D4.2.3* | 570 | The validator enforces user-defined types at run time |
| D4.2.4* | 578 | Declared and effective types are separate facts |
| D4.2.5* | 586 | A crossing into a named map contract reifies its layout |
| D4.2.6* | 602 | Verified once, valid while unchanged |
| **§D4.3** | 612 | *Inference* |
| D4.3.1 | 614 | Inference never changes the result of a correct program |
| D4.3.2 | 623 | Inference selects an implementation, never a contract |
| D4.3.3 | 629 | Inferred narrowing dies with its binding |
| D4.3.4 | 638 | System-function result relations are registry metadata |
| **§D4.4** | 645 | *Binary schemas* |
| D4.4.1* | 647 | Binary schemas compile to immutable descriptors |
| D4.4.2* | 655 | A native schema view can be made invalid |
| D4.4.3 | 663 | Inline arrays retain the byte source |
| D4.4.4 | 670 | Binary output shares the input descriptors |
| **§D5** | 680 | *Memory* |
| **§D5.1** | 682 | *Tiers and mechanisms* |
| D5.1.1 | 684 | There are four content tiers |
| D5.1.2 | 690 | Static Mark data is born shared and immortal |
| D5.1.3 | 695 | Input data is outside GC rooting |
| D5.1.4* | 698 | There are four allocation mechanisms |
| D5.1.5* | 711 | Select the mechanism by lifetime |
| **§D5.2** | 719 | *Memory contexts* |
| D5.2.1 | 721 | `MemContext` owns every allocator |
| D5.2.2 | 729 | Documents get attribution; some also get reclamation |
| D5.2.3* | 735 | A shared allocator has a reference count |
| D5.2.4* | 741 | Allocation tracking is a diagnostic |
| D5.2.5 | 748 | A pool can own an external resource through a cleanup |
| **§D5.3** | 755 | *Garbage collection* |
| D5.3.1 | 757 | The collector is a non-moving, two-zone mark-and-sweep |
| D5.3.2 | 764 | Closures and virtual maps are traced precisely |
| D5.3.3 | 768 | A null-typed shape lane is traced as a possible pointer |
| **§D5.4** | 775 | *Copy-on-write* |
| D5.4.1 | 777 | COW uses one shared bit |
| D5.4.2 | 783 | A COW copy is one level |
| D5.4.3* | 788 | Copy paths stay rooted |
| D5.4.4* | 791 | A place handle can borrow its place |
| D5.4.5 | 806 | A place copy is share-marked if its place can change |
| D5.4.6 | 818 | A `var` argument uses a caller-owned home |
| **§D5.5** | 826 | *The Radiant seam* |
| D5.5.1 | 828 | One substrate, two policies |
| D5.5.2* | 835 | Radiant never keeps a GC pointer |
| D5.5.3 | 841 | DOM construction copies; presentation retains |
| **§D5.6** | 850 | *Name identity* |
| D5.6.1 | 852 | A `NameId` is property identity |
| D5.6.2 | 861 | Evolve the NamePool; do not replace it |
| **§D5.7** | 869 | *Const pool and MarkPack* |
| D5.7.1* | 871 | One binary encoding has four users |
| D5.7.2* | 877 | Sealing appends; stream bytes never change |
| **§D6** | 884 | *Execution State* |
| **§D6.1** | 886 | *Stacks* |
| D6.1.1v3 | 888 | Three stack mechanisms have different owners |
| D6.1.2 | 905 | Frames are static |
| D6.1.3 | 910 | Only upward flows and outliving stores re-home a value |
| D6.1.4 | 914 | Cleanup runs before the watermarks are restored |
| **§D6.2** | 919 | *Scalar homes and wide returns* |
| D6.2.1* | 921 | Wide returns use a companion lane |
| D6.2.2 | 934 | A scalar home is a payload word owned by a destination |
| D6.2.3* | 942 | Watermark ownership selects the wide-return path |
| **§D6.3** | 953 | *GC rooting* |
| D6.3.1 | 955 | Generated code uses safepoint-current canonical slots |
| D6.3.2 | 960 | A collection starts only in a `MAY_GC` call |
| D6.3.3 | 964 | Native helpers root through slot-backed frames |
| D6.3.4 | 971 | The representation class decides rootability |
| D6.3.5 | 977 | Arguments use a fixed frame suffix |
| D6.3.6 | 982 | Recovery frames form one chain per activation |
| **§D6.4** | 990 | *Context and globals* |
| D6.4.1 | 992 | One `EvalContext` per isolate and one TLS root |
| D6.4.2 | 997 | Context state lives in opaque capsules |
| D6.4.3 | 1002 | No context value is at a fixed address in code |
| D6.4.4 | 1007 | Registries are frozen; hot paths stay lock-free |
| **§D7** | 1015 | *Functions and Calls* |
| **§D7.1** | 1017 | *The effect color* |
| D7.1.1v4* | 1019 | Every callable boundary carries its effect contract |
| D7.1.2* | 1032 | The bit is load-bearing |
| D7.1.3* | 1046 | Other effects are separate facts that fail closed |
| **§D7.2** | 1052 | *Function values and closures* |
| D7.2.1 | 1054 | A function value has a definition-site identity |
| D7.2.2 | 1060 | Dynamic calls use per-callee entries |
| D7.2.3* | 1071 | Closures respect capture permissions |
| D7.2.4 | 1080 | A closure environment is traced precisely and stays boxed |
| **§D7.3** | 1085 | *Dual-function compiling* |
| D7.3.1* | 1087 | A boxed boundary plus a bounded set of raw variants |
| D7.3.2 | 1098 | The check lives in the callee |
| D7.3.3 | 1104 | Correctness is relative to the source |
| D7.3.4* | 1109 | Visibility decides which entries exist |
| D7.3.5 | 1119 | One numeric admission rule |
| **§D7.4** | 1124 | *Dispatch and the call ABI* |
| D7.4.1 | 1126 | No inline caches |
| D7.4.2* | 1135 | Direct calls pass ABI operands |
| D7.4.3* | 1139 | Every guest helper uses an explicit completion ABI |
| **§D7.5** | 1151 | *Concurrency* |
| D7.5.1 | 1153 | One scheduler per context |
| D7.5.2* | 1158 | Workers are share-nothing isolates |
| D7.5.3 | 1164 | A fault stays in one thread and one stack |
| **§D7.6** | 1170 | *System built-ins* |
| D7.6.1 | 1172 | Public sys funcs return boxed Items |
| D7.6.2 | 1178 | Raw helpers are only for adapters |
| D7.6.3* | 1184 | A native procedure can take `var` parameters |
| D7.6.4* | 1196 | A native procedure writes through its home in a fixed order |
| D7.6.5* | 1212 | A native function can declare that it only reads its arguments |
| **§D8** | 1224 | *Compilation and Execution Tiers* |
| **§D8.1** | 1226 | *Front ends* |
| D8.1.1 | 1228 | First-party C parsers are the production front ends |
| **§D8.2** | 1240 | *The unified AST* |
| D8.2.1* | 1242 | Language is a property of the compilation unit |
| D8.2.2* | 1247 | Keep syntax variance as fields; never rewrite the tree |
| D8.2.3* | 1254 | Extract the common core after convergence |
| D8.2.4* | 1257 | One indexed compilation unit |
| D8.2.5* | 1263 | One typed pass manager; facts live on the AST |
| D8.2.6* | 1272 | Lowering is driven by demand |
| **§D8.3** | 1281 | *Lambda execution tiers* |
| D8.3.1v3* | 1283 | The AST interpreter is the baseline tier |
| D8.3.2* | 1293 | Only hit counters trigger promotion; a handoff is one way |
| D8.3.3* | 1303 | Promoted code enters through the boxed wrapper |
| D8.3.4* | 1311 | Background compilation publishes only at safe points |
| D8.3.5 | 1320 | Static import prebuild is a shared keyed-future service |
| D8.3.6 | 1330 | The REPL is one persistent T0 session |
| **§D8.4** | 1339 | *LambdaJS execution tiers* |
| D8.4.1* | 1341 | One runtime, separate semantic walkers |
| D8.4.2* | 1349 | AUTO starts in the AST; MVP-Lmd is the MIR engine |
| D8.4.3 | 1358 | Dynamic source always runs in the AST interpreter |
| D8.4.4 | 1366 | All tiers share one JavaScript semantic contract |
| D8.4.5* | 1377 | JS promotion has closed admission and keeps callable identity |
| D8.4.6 | 1387 | JavaScript modules use the shared module registry |
| **§D8.5** | 1396 | *Caches* |
| D8.5.1* | 1398 | The L1 script cache is in-process |
| D8.5.2* | 1410 | A disk cache stores a code image with a relocation journal |
| D8.5.3* | 1416 | Every cache entry is born verified |
| **§D8.6** | 1425 | *Emission testing* |
| D8.6.1 | 1427 | The emission ratchet has 0% slack |
| D8.6.2 | 1433 | One artifact contract |
| D8.6.3 | 1437 | Dynamic oracles verify liveness |
| D8.6.4* | 1442 | The unified-AST consolidation has hard exit ratchets |
| **§D9** | 1453 | *Build, Modules and Packages* |
| **§D9.1** | 1459 | *Build layering* |
| D9.1.1v4* | 1461 | Input, Radiant and Lambda have separate owners |
| D9.1.2v2* | 1471 | The input service owns resource acquisition |
| D9.1.3v2* | 1477 | Provider ownership beats include ownership |
| D9.1.4v2* | 1481 | The input project owns the Mark API |
| D9.1.5* | 1485 | GNU Make and Premake define the project build pipeline |
| **§D9.2** | 1492 | *Build profiles* |
| D9.2.1v2* | 1494 | Headless has three profiles |
| D9.2.2 | 1502 | `lambda-cli` is the runtime-only host |
| D9.2.3 | 1508 | `lambda-wasm` is the browser evaluation profile |
| **§D9.3** | 1519 | *Script packages* |
| D9.3.1 | 1521 | A package is the compilation unit |
| D9.3.2 | 1527 | Imports bind boxed entries; initialization is a transaction |
| D9.3.3 | 1532 | Packages are cached in-process and distributed as source |
| D9.3.4 | 1535 | `lambda.*` is the one root for shipped code |
| D9.3.5 | 1550 | One import resolver serves every caller |
| D9.3.6v2* | 1557 | Lambda packages and demo runtime paths must not use LambdaJS |
| **§D9.4** | 1561 | *Jube modules* |
| D9.4.1 | 1563 | The core is closed; everything else is a module |
| D9.4.2 | 1569 | Modules are verified, negotiated and transactional |
| D9.4.3 | 1576 | There is one strict host-API tier |
| D9.4.4 | 1582 | No module links another |
| D9.4.5v2 | 1586 | Each supported surface has a conformance gate in CI |
| D9.4.6* | 1591 | The host exports only an allowlist |
| **§D9.5** | 1599 | *Jube data and async contracts* |
| D9.5.1 | 1601 | Items cross; host structs use virtual carriers |
| D9.5.2 | 1609 | Modules are shielded from the async substrate |
| D9.5.3* | 1617 | Guest hosting crosses no core types |
| D9.5.4 | 1626 | Declared interfaces are the only host-object protocol |
| D9.5.5* | 1633 | Three virtual carriers mirror the container taxonomy |
| D9.5.6v2* | 1643 | Lambda and Radiant meet through explicit contracts |
| **§D10** | 1650 | *Documents and Shipped Packages* |
| **§D10.1** | 1652 | *Document formats* |
| D10.1.1 | 1654 | `.mark` is the one Mark file extension |
| D10.1.2 | 1660 | An explicit format overrides the filename |
| D10.1.3 | 1664 | A domain document in Mark syntax has its own format |
| D10.1.4 | 1671 | XHTML uses XML syntax and gives the HTML element tree |
| D10.1.5 | 1680 | SVG always uses HTML5 SVG parsing |
| D10.1.6 | 1686 | SVG export serializes the current DOM |
| D10.1.7* | 1691 | An animation snapshot uses the virtual-timer frame |
| D10.1.8* | 1698 | A file node loads on demand |
| D10.1.9 | 1704 | CSS input normalizes supported WebKit box declarations |
| D10.1.10 | 1709 | An explicit CSS requirement governs CSS behavior |
| D10.1.11v2* | 1714 | Scene3D is a format-independent authoring language |
| D10.1.12 | 1722 | GLB and glTF textures use the shared image decoders |
| D10.1.13 | 1729 | AVIF is outside the core image service |
| **§D10.2** | 1736 | *Document packages* |
| D10.2.1* | 1738 | The DOM behavior package owns the editing policy |
| D10.2.2v2* | 1748 | LaTeX is read by TeX expansion, never by TeX typesetting |
| D10.2.3* | 1764 | Document math keeps the layout policy of its notation |
| D10.2.4 | 1771 | Bundled fonts are shared resources |
| D10.2.5* | 1775 | Graphical document editing keeps isolated errors read-only |
| D10.2.6v2 | 1783 | Text editing admits correctly encoded text |
| **§D11** | 1790 | *Security and Capabilities* |
| **§D11.1** | 1795 | *Trust and IO* |
| D11.1.1* | 1797 | There are three trust tiers |
| D11.1.2* | 1805 | One central IO API is the only IO door |
| **§D11.2** | 1811 | *Apps and scripts* |
| D11.2.1* | 1813 | Apps and scripts run inside an admitted root |
| D11.2.2* | 1822 | Create freely; overwrite only with approval |
| D11.2.3* | 1830 | The trusted host owns the grant settings |
| D11.2.4* | 1838 | Network access is denied by default; updates are a host service |
| D11.2.5* | 1847 | Uninstall keeps private app data |
| **§D11.3** | 1853 | *Media capabilities* |
| D11.3.1* | 1855 | Audible output depends on the document origin |
| D11.3.2* | 1867 | The microphone needs explicit acquisition and separate grants |
| DO1 | 1964 | Nullable-lane residue: boxed fallback for `any`, `number` and unions; |
| DO2 | 1968 | Scalar-home audits: result-bearing dispatch helpers, resume-slot reads, exception-peek rematerialization, the … |
| DO3 | 1971 | Boxing: do union parameters stay boxed? Does the return type take part in unboxed-call selection? What is the … |
| DO4 | 1973 | `MirValue`: its size (measure first), and whether the planned occurrence source replaces the actual-rep … |
| DO25 | 1976 | Node identity (D3.1.3, S5.1.4v2): where the identity lives, the universal ID form, which operations copy it, … |
| DO27 | 1979 | Instance type alteration (S2.1.5): can reconstruction reuse the old buffer, and how are extra fields carried? … |
| DO28 | 1981 | Tier carrier divergence for annotated module bindings: one carrier for each declared contract at the shared … |
| DO31 | 1984 | Can an object declaration also name an element tag, and how do the tags of a hierarchy relate? [D3.1.1] |
| DO32 | 1986 | Virtual PDF output: wider pure-producer demand, retained-child representation (SO48), remaining object … |
| DO5 | 1991 | Numeric GC fallback: bring the per-boundary inventory to zero, then delete the scalar heap |
| DO6 | 1994 | Side-root slot metadata (boxed Item versus raw pointer), needed only for a moving collector; |
| DO7 | 1997 | Stack maps (kept in view): the only route to zero rooting cost in the mutator; |
| DO8 | 2000 | COW counts: a saturating count waits for live-corpus counters |
| DO9 | 2002 | Memory Context stage 2, including MIR code-page bytes; |
| DO10 | 2004 | Stack-frame checks: concat without tail-payload rebase; |
| DO24 | 2007 | Can a compiler-generated wide temporary be live across a loop back edge under the D6.2.3 reclaim? The emitter … |
| DO11 | 2012 | Dual functions: promotion-aware numeric inference, guard-failure counters, lazy generation of cold boxed … |
| DO12 | 2015 | MIR cache: GC-root registry reset under L1, thunk identity under lazy generation, a growth bound for the name … |
| DO13 | 2017 | Emission testing: guest-transpiler scope, the MT6 coupling spike, a clean zero-root-elision fixture, and the … |
| DO14 | 2020 | Unified AST: the "views" variance tier (adopt only when a shared pass needs it) |
| DO29 | 2022 | Typed `var` rebinding: arbitrary places, async rebinding, and a scalar-lane binding passed to an untyped … |
| DO33 | 2024 | Interpreter tier breadth (D8.3.2): satellite budgets under MT7, cross-context promotion cells, loops outside … |
| DO16 | 2030 | Name identity: the dynamic-intern growth bound, the pooled-flag audit, GOT rebuild on L1 hits, mapped-backing … |
| DO17 | 2033 | Const pool: decimal sharing, datetime packing, cross-module literal dedup, mapped-leaf page retention, the … |
| DO18 | 2036 | Sys-func registry: the public mutation convention, the public result of `splice`, and the confirmed ArrayNum … |
| DO19 | 2038 | Jube: the globals allowlist audit, the WPT harness, the data-pack design, `dynamic_lookup` retirement, the … |
| DO20 | 2042 | Cross-isolate lifetime for shared graph Items (promote-on-share is recommended) |
| DO21 | 2044 | Static modules: Class F scheduling, the profile-B headless audit, the runtime-native IO inventory and Windows … |
| DO22 | 2048 | First-class `Type*` representation needs its own design record: the kind-discriminated layout, the canonical … |
| DO23 | 2051 | Shapes: cross-`Input` type sharing and shape serialization |
