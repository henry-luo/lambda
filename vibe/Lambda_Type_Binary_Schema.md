# Lambda Binary Schema — Enhancement Proposal

> **Status:** fixed-record/native-binding implementation started 2026-10-15;
> syntax ratified 2026-10-15: trailing `& {…}` metadata is confined to binary
> declaration slots. §12 covers indexed reads and inline arrays under S11.5.5
> and D4.4.3. [Binary output](Lambda_Design_Binary_Output.md) implements
> S11.5.6–S11.5.8 and D4.4.4. Native bindings use ABI 2 because the
> field descriptor now carries constant and derivation metadata.
> **Formal linkage:** S11.5.1v2, S11.5.2, S11.5.3v3, D4.1.1, D4.4.1–D4.4.2,
> D9.5.5. The current contract is recorded in §10; older implementation
> sketches below precede the common Velmt carrier and MIR-only runtime.
> **Scope:** Schema-driven binary (de)serialization for Lambda Script — a typed binary layout language expressed in Lambda's `type` system, a lazy zero-copy virtual element (`Velmt`) backed by a byte buffer + schema, and a schema-driven serializer for the round trip.
> **Builds on:** [Lambda_Type_Binary.md](Lambda_Type_Binary.md) — the `Binary` runtime representation (Tier 1) and sub-binary zero-copy slicing (Tier 3) are prerequisites for the lazy/zero-copy Velmt described here.
> **Prior art:** [Kaitai Struct](https://doc.kaitai.io/) (declarative binary parsing), Erlang bit syntax, Python `construct`, Rust `binread`/`deku`, Protobuf/FlatBuffers (zero-copy access), ASN.1.
> **Related:**
> - [Lambda_Type.md](../doc/Lambda_Type.md) — type hierarchy & annotations
> - [Lambda_Data.md](../doc/Lambda_Data.md) — element/map data model
> - `lambda/lambda.hpp` — `VMap` virtual-map vtable (`Velmt` mirrors this pattern)
> - [Lambda_Validator.md](../doc/Lambda_Validator.md) — schema/validator framework

---

## 1. Motivation

[Lambda_Type_Binary.md](Lambda_Type_Binary.md) makes `binary` a real byte buffer with indexing, slicing, and an encoding stdlib. That gives us **bytes**. It does not give us **structure**: every binary format (PNG, ELF, network packets, on-disk records, game saves, sensor frames) is a *typed layout over bytes*, and today a Lambda user must hand-roll `read_u32_be(b, off)` chains to walk one.

Kaitai Struct demonstrated the winning model: describe the layout *once*, declaratively, and get a parser, a navigable object tree, and (with some tools) a serializer for free. Lambda is uniquely positioned to do this *better* than Kaitai because:

1. Lambda already has a rich structural data model — **elements with attributes and ordered children** — which is a natural target for a parsed binary tree. No new object model is needed; we reuse `Element`.
2. Lambda already has a **type system with annotations**. A binary schema is just a `type` with physical-layout annotations. No separate `.ksy` DSL, no codegen step, no foreign toolchain.
3. Lambda's "documents as data" thesis means the same query/transform/format machinery (pipes, `match`, formatters) applies to a parsed binary the instant it becomes an element tree.

This proposal adds three capabilities:

- **§4 Schema in the type system** — express binary layouts as annotated Lambda `type`s (the user's `animal_record` example).
- **§5 `Velmt`** — a lazy, zero-copy virtual element that presents a packed buffer + schema through the standard Lambda element API.
- **§6 Schema-driven serialization** — walk a `Velmt` (or any element conforming to the schema) and emit packed bytes.

---

## 2. Design Decisions (resolved)

| Decision | Choice | Rationale |
|---|---|---|
| **Schema syntax** | **Explicit binary type `type A : binary & {…} { … }`; optional trailing `& {…}` maps carry root and field layout metadata.** This exception is confined to binary declaration slots (S11.5.1v2); elsewhere `&` remains intersection and `that` remains a predicate (S10.1.1v5). | No new keyword; the map is ordinary Lambda map syntax, compiled separately from the logical type and constraints. |
| **Endianness** | **Declared once at the schema root (type-level annotation map), inherited by all nested fields, overridable per field.** Mirrors Kaitai's `meta/endian`. | Matches real formats (almost always single-endian); avoids per-field verbosity while staying explicit where it matters. |
| **Element shape** | Fields → **element attributes** for scalars, nested structs, and **any array with a given/encoded count** (homogeneous or heterogeneous). Fields → **child nodes** only for **sentinel-/EOS-terminated repeating content** (no on-wire count). | Counted data is a value; only open-ended chunked streams are document "body". Preserves declared order and `rec.field` access. |
| **Velmt decoding** | **Lazy + zero-copy.** `Velmt` holds `{ buffer, schema, base_offset }`; scalar/array fields decode on access; sub-structs and `binary`/array slices are zero-copy sub-views into the parent buffer. | Handles multi-GB / mmap'd inputs; depends on sub-binary slicing from [Lambda_Type_Binary.md §6.1]. |
| **Feature scope** | **Full Kaitai parity is the goal, phased.** Phase 1 = fixed structs **+ variable-length arrays + enums**. Phase 2 = conditionals, computed instances, substreams. Phase 3 = bit-sized fields, the expression sublanguage, imports. | Delivers the user's `animal_record` and most real formats early; defers the expression engine. |
| **Truncation failure** | **File-level checks (declared total size, magic, fixed-stride span vs. buffer length) error at `decode` time; everything else errors on the offending field access.** | Catches "wrong/short file" immediately where cheaply possible, stays lazy otherwise. |

---

## 3. Prior Art — what to borrow

| System | Borrow | Notes |
|---|---|---|
| **Kaitai Struct** | The whole conceptual model: declarative layout, lazy "instances", `repeat` modes (`expr`/`until`/`eos`), `enum`, `size`/`size-eos`, substreams, `meta/endian`, the navigable parsed-object tree. | Our schema is the Lambda-native embedding of `.ksy`; we keep the semantics, drop the YAML + codegen. |
| **Erlang bit syntax** | Pattern-match destructuring of binaries (`<<Ver:4, Len:16/big, Body:Len/binary>>`). | Phase 3 / integrates with [Lambda_Type_Binary.md §5.5] bit-pattern `match`. |
| **Python `construct`** | Symmetric parse/build from one declaration; `this.` references to earlier fields for lengths. | Confirms the round-trip-from-one-schema design (§6). |
| **Rust `deku`/`binread`** | Annotations on struct fields (`#[deku(bytes=4, endian="big")]`). | Direct model for our annotation syntax. |
| **FlatBuffers / Cap'n Proto** | Zero-copy access through accessors over the wire buffer. | Justifies the lazy `Velmt` over eager decode. |
| **ASN.1 / BER-TLV** | Length-prefixed / tag-length-value framing as first-class `repeat`/`size` patterns. | Variable-length is Phase 1, not an afterthought. |

**Where we beat Kaitai:** no separate language or compiler; schemas are Lambda values you can generate and parameterize; the parsed tree is a real `Element` usable by every existing Lambda facility; serialization is first-class (Kaitai's is partial/experimental).

---

## 4. Phase 1 — Schema in the Type System

### 4.1 The user's example, annotated

```lambda
type AnimalRecord : binary & {endian: big} {  // ': binary' = explicit binary type;
                                                 // '& {…}' = type-level annotation map
    uuid:       uint8[16]                         // 128-bit UUID, 16 raw bytes
    name:       uint8[24]                          // fixed 24-byte field (NUL-padded)
    birth_year: uint16                             // inherits big-endian
    weight:     float64                            // IEEE-754, big-endian
    rating:     int32                              // signed, big-endian
    crc:        uint32 & {endian: little}       // per-field override via annotation map
}
```

- **`type A : binary { … }`** marks an explicit binary (physical-layout) type, so tools/validator distinguish it from a logical type. It is still structurally "a Lambda `type`."
- **Field annotations are a trailing `& {…}` Lambda map** directly after a binary field's logical type. This is scoped to `: binary` declarations, not a general type intersection with a map pattern (S11.5.1v2, S10.1.1v5). `that` retains its predicate meaning; it never carries physical metadata. Planned keys include `endian`, `offset`, `magic`, `align`, `until`, `until_eos`, `if`; the implemented subset is listed in §10. Array/blob length remains the bracket expression `T[len]` in the broader proposal.
- The **type-level annotation map** (`& {endian: big}` right after `: binary`) sets schema-wide defaults — chiefly `endian` — inherited by all fields and by nested binary types unless they declare their own.
- Field types are Lambda's existing fixed-width numerics (`uint8`, `int32`, `float64`, …) — already needed by [Lambda_Type_Binary.md §5.3].
- `T[N]` = fixed-length array of `N` `T`. `uint8[16]` decodes to a zero-copy `binary` sub-view (raw bytes); other element types decode to a typed array view.

### 4.2 Annotation vocabulary (Phase 1)

Array/blob **length lives in the type position** as a bracket expression `T[expr]` where `expr` is a literal, a const, **or the name of a previously-decoded field** (`int8[len]`). The trailing `& {…}` map carries everything else: type-level keys after `: binary`, field-level keys after the field's type.

| Form | Level | Meaning | Kaitai analogue |
|---|---|---|---|
| `T[N]` | field type | Fixed-length array, `N` literal/const. | `repeat-expr` const |
| `T[prev_field]` | field type | Length taken from an earlier field (must precede it in the schema). | `repeat-expr: this.n` |
| `binary[prev_field]` | field type | Length-prefixed raw blob, zero-copy view. | `size:` |
| `endian: big \| little \| native` | type / field | Schema default endianness; per-field override. | `meta: endian:` |
| `until: <sentinel>` | field | Repeat array until a sentinel value/byte; no count field. | `repeat-until` |
| `until_eos: true` | field | Repeat/extend until end of (sub)stream; no count field. | `repeat: eos` |
| `magic: b'\x89504E47'` | type / field | Assert constant bytes here; error on mismatch. | `contents:` |
| `offset: n` | field | Absolute/explicit position of this field. | `pos:` |
| `align: n` | field | Pad/skip to `n`-byte boundary before this field. | (padding) |
| `field: Sub` (another `: binary` type) | field type | Nested struct. | user-type attr |

**No synthetic count/size fields.** A length field exists in the schema *only if it exists in the wire format* (then a later field refers to it by name, `int8[len]`). Content that has no on-wire count is sentinel- or EOS-terminated (`until` / `until_eos`) — never a fabricated counter.

Enums are an ordinary Lambda type declaration — `type Name { label: value, … }` — used directly as a field type over its backing integer width.

```lambda
type Chunk : binary & {endian: big} {
    length: uint32                              // real wire field
    ctype:  uint8[4]
    data:   binary[length]                       // blob length = the 'length' field above
    crc:    uint32
}

type Png : binary & {endian: big, magic: b'\x89504E470D0A1A0A'} {
    chunks: Chunk & {until_eos: true}        // sentinel/EOS-terminated → child nodes
}

type Compression { none: 0, zlib: 1, lz4: 2 }   // plain Lambda enum type

type Header : binary & {endian: little} {
    version: uint16
    codec:   Compression                         // decode uint → enum label; encode → int
}

type B : binary & {endian: big} {
    len:    int16
    fieldA: int8[len]                            // counted array → attribute (see §5.1)
}
```

### 4.3 Phase 2 / 3 (sketch, out of Phase-1 scope)

- **Phase 2:** `if: <field-expr>` conditional fields; computed/derived fields (`instance`-style, lazily evaluated); explicit substreams (`process:`/`size`-bounded sub-parsers); `repeat[until: <expr>]`.
- **Phase 3:** bit-sized fields (`flags: bits[3]`), the full Kaitai expression sublanguage for lengths/conditions, schema `import`, and integration with Erlang-style bit-pattern `match` from [Lambda_Type_Binary.md §5.5].

The annotation set is forward-compatible: Phases 2–3 only add annotations, never reshape Phase 1.

### 4.4 Schema representation at runtime

A `type … : binary` declaration lowers to a new `TypeBinarySchema` (sibling of the existing `TypeObject`/map-shape descriptors):

```c
// lambda/lambda-data.hpp
typedef struct BinFieldDesc {
    StrView      name;
    TypeId       elem_type;     // LMD_TYPE_UINT8 ... LMD_TYPE_FLOAT, or nested
    BinarySchema* nested;       // non-null for sub-struct fields
    uint8_t      endian;        // resolved at schema-build time (inherited or override)
    uint8_t      repeat_mode;   // NONE | COUNT_CONST | COUNT_FIELD | UNTIL_SENTINEL | UNTIL_EOS
    uint32_t     count_const;   // for COUNT_CONST
    int16_t      count_field;   // index of the field holding the length
    int32_t      fixed_offset;  // -1 unless offset/align annotation makes it static
    Type*        logical_type;  // the Lambda type seen by scripts
} BinFieldDesc;

typedef struct BinarySchema {
    TypeId       type_id;       // LMD_TYPE_BINARY_SCHEMA
    StrView      name;
    uint8_t      root_endian;
    uint16_t     field_count;
    BinFieldDesc fields[];      // flexible array
    // a field is fixed-stride iff every field has a static size → enables O(1) offsetof
} BinarySchema;
```

- Built in `build_ast.cpp` when a `type … : binary` declaration is recognized; endianness inheritance resolved here so the decoder never re-resolves.
- A schema with all-fixed fields gets a precomputed offset table → constant-time field access on the `Velmt`.

---

## 5. Phase 1 — `Velmt`: the virtual element

### 5.1 Concept

`Velmt` is to `Element` what `VMap` is to `Map`: a vtable-dispatched virtual node that *presents* the standard element API while *storing* nothing but a buffer, a schema, and an offset. `type(velmt)` returns `"element"` — fully transparent to scripts.

```c
// lambda/lambda.hpp — mirrors the existing VMap pattern (lambda.hpp:389)
struct VElmtVtable {
    Item    (*get_attr)(void* d, Item name);     // velmt.field  / velmt[name]
    int64_t (*child_count)(void* d);             // len(velmt)
    Item    (*child_at)(void* d, int64_t i);     // velmt[i] / iteration
    Item    (*tag)(void* d);                      // element tag = schema name
    SymbolKeyList* (*attr_keys)(void* d);        // field names in declared order
    void    (*destroy)(void* d);
};

struct VElmt : Container {                        // LMD_TYPE_ELEMENT, IS_VIRTUAL flag
    Binary*       buffer;     // GC keep-alive root (owner of the bytes)
    BinarySchema* schema;
    uint32_t      base_offset;
    uint32_t      byte_len;   // resolved span of this node within buffer
    Item*         cache;      // lazily memoized decoded field Items (nullable slots)
};
```

- **Lazy:** `cache` starts empty. `get_attr("weight")` computes the field's offset (O(1) for fixed-stride schemas; a single forward walk otherwise, memoized), reads/byte-swaps the scalar, boxes it, and stores it in `cache`.
- **Zero-copy:** a `binary[...]` or `uint8[N]` field returns a sub-binary view (pointer + offset + len into `buffer`) — no copy. A nested `Sub` field returns a child `VElmt` sharing `buffer`. This is exactly the sub-binary slicing of [Lambda_Type_Binary.md §6.1]; the parent `Binary` is the GC keep-alive root.
- **API transparency:** existing element code paths (`it2elmt`, attribute access, child iteration, `for x in elmt`, `match`, formatters) work unchanged because dispatch goes through the vtable, like `VMap`.

**Field → element mapping rule (resolved):** the axis is *counted vs. open-ended*, not homogeneous vs. heterogeneous.

- Scalars, nested structs, and **any array whose length is known/encoded** — fixed `T[N]`, or `T[prev_field]` — → an **attribute** (element tagged with the schema name; attribute order = declared order). True whether items are homogeneous (`uint8[16]`) or heterogeneous. `rec.weight`, `rec.uuid`, `b.fieldA` work; `rec.name` is a zero-copy `binary`.
- Only **sentinel-/EOS-terminated repeating content** with no on-wire count (`& {until: …}` / `& {until_eos: true}`, e.g. `Png.chunks`, a TLV stream) → **child nodes**, iterated via `for ch in elmt` / `elmt[i]`.

### 5.2 The decode entry point

```lambda
let rec  = binary.decode(bytes, AnimalRecord)     // -> VElmt, O(1), nothing parsed yet
rec.name                                          // decodes 24 bytes on first access
rec.birth_year                                    // reads 2 bytes @ offset 40, byte-swapped
rec.weight                                        // f64 @ 42
type(rec)                                          // "element"  (transparent)

let png = binary.decode(file_bytes, Png)
for ch in png.chunks {                            // chunks: Chunk[until_eos]
    print(ch.ctype, len(ch.data))                 // ch is a child VElmt; ch.data zero-copy
}
```

- **Failure model (resolved):** `binary.decode(b, Schema)` performs the *file-level* checks it cheaply can — root `magic`, declared total/fixed-stride span vs. `len(b)` — and returns Lambda `error` immediately on mismatch. Anything not determinable up front (a `T[len]` length that overruns, an out-of-range enum value, a truncated variable region) errors **on access of the offending field**. Field decoding is otherwise deferred.
- Sentinel-/EOS-terminated content (`until`, `until_eos`) forces a structural walk to know `child_count`: **lazy values over an eagerly-walked structure** for variable schemas, fully lazy for fixed-stride schemas.

### 5.3 Why a new `Velmt` (not reuse `Element`)

A materialized `Element` would force eager full decode and copies — fatal for mmap'd/multi-GB inputs and wasteful when a script touches two fields of a thousand-field record. `Velmt` keeps the buffer authoritative and decodes on demand, while remaining API-identical to `Element`. This is precisely the justification FlatBuffers/Cap'n Proto give for accessor-over-buffer designs.

---

## 6. Phase 1 — Schema-driven serialization (the round trip)

The [2027-01-01 output design](Lambda_Design_Binary_Output.md) adapts
this sketch to the implemented descriptors under D4.4.1 and D4.4.3.
It separates canonical encoding from access to the original bytes.
The API names below are historical proposals.

One schema, both directions — the `construct`/`deku` symmetry.

```lambda
binary.encode(velmt)                 -> binary           // schema carried by the VElmt
binary.encode(value, AnimalRecord)   -> binary | error   // any element/map conforming to schema

// round-trip identity (property test target)
binary.encode(binary.decode(b, S), S) == b               // for canonical inputs
```

### 6.1 Semantics

- **Fast path — unmodified `Velmt`:** if the node is a `Velmt` over schema `S` and no field cache slot was written through a mutation API, `encode` is a single `memcpy` of the underlying view (it is already the exact bytes).
- **General path:** walk `S.fields` in declared order; for each field pull the value (`get_attr` for attribute-mapped fields, child traversal for sentinel/EOS-mapped fields), encode with the field's resolved endianness/width, honoring `align`/`magic` (emit the constant), and emit sentinel/EOS terminators per `repeat_mode`. Output is assembled via `binary.builder()` from [Lambda_Type_Binary.md §5.1].
- **Source flexibility:** the input need not be a `Velmt` — any Lambda `Element`/`Map`/`Object` whose fields satisfy `S` (a plain constructed map of the right shape) serializes. This is what makes the type *useful for producing* binary, not just parsing it.
- **Consistency checks:** when a real wire field is used as another field's length (`len` → `int8[len]`), `encode` verifies the supplied `len` equals the actual array length and returns `error` on mismatch rather than emitting a corrupt buffer. (Phase 2 adds an opt-in `& {derive: true}` to *auto-compute* such a length field from the array on encode, so callers need not set it by hand.)

### 6.2 Mutation & re-encode

Phase 1 treats `Velmt` as read-only; producing modified binary = build a new conforming element and `binary.encode(elem, S)`. In-place mutable `Velmt` (write-through to a `binary.builder`) is deferred to Phase 2, paired with the builder/mutable-binary work.

---

## 7. Touch List

| File | Change |
|---|---|
| `lambda/tree-sitter-lambda/grammar.js` | (a) `type … : binary` supertype form; (b) **binary-only trailing `& {…}` metadata at a field or after `: binary`**; preserve ordinary intersections and predicate constraints (S10.1.1v5, S11.5.1v2); array-type `T[N]`/`T[field]`. Then `make generate-grammar`. |
| `lambda/lambda-data.hpp` | Add `BinarySchema`, `BinFieldDesc`, `LMD_TYPE_BINARY_SCHEMA`. |
| `lambda/lambda.hpp` / `lambda.h` | Add `VElmt`, `VElmtVtable`; reuse `LMD_TYPE_ELEMENT` with an `IS_VIRTUAL` container flag (parallel to `VMap`). |
| `lambda/build_ast.cpp` | Lower `type … : binary` decls + annotation maps to `BinarySchema`; resolve inherited endianness; precompute fixed-stride offset tables; classify each field as attribute- vs child-mapped. |
| `lambda/lambda-eval.cpp` | `binary.decode` / `binary.encode` sysfuncs; `VElmt` vtable impls; route element ops through vtable for virtual elements. |
| `lambda/transpile.cpp` / `transpile-mir.cpp` | Box/unbox `VElmt` through element paths; schema-literal const-pool registration. |
| `lambda/format/` | Verify formatters (JSON/YAML/Mark) traverse `VElmt` via the element API (they should, via vtable). |
| `lambda/validator/` | `: binary` schemas double as validators: "does this buffer/element conform to `S`?" |
| Depends on [Lambda_Type_Binary.md] | `Binary` byte representation (Tier 1) and sub-binary zero-copy slicing (Tier 3) — the latter is required for zero-copy `Velmt`; without it Phase 1 falls back to copying slices. |
| Tests | `test/lambda/*.ls` round-trip: `AnimalRecord` fixed struct; `type B` field-referenced array (`int8[len]`); PNG chunk walk (`until_eos`, child mapping); length-prefixed blob (`binary[length]`); enum-type decode/encode; `magic` mismatch → decode-time error; truncation → access-time error; counted array stays attribute; `len`↔array consistency error; `encode(decode(b))==b`. Add matching `*.txt` expected outputs. |
| Docs | New `doc/Binary_Schema_Support.md`; update [Lambda_Type.md](../doc/Lambda_Type.md), [Lambda_Sys_Func.md](../doc/Lambda_Sys_Func.md), [Lambda_Cheatsheet.md](../doc/Lambda_Cheatsheet.md). |

---

## 8. Phased Rollout

| Phase | Theme | Ship-gating items |
|---|---|---|
| **0 (prereq)** | Bytes | [Lambda_Type_Binary.md] Tier 1 (`Binary` repr) + Tier 3.1 (sub-binary slicing). |
| **1** | Schema + Velmt + round trip | `type … : binary` + annotation maps; fixed & field-referenced arrays (`T[N]`, `T[prev_field]`), `until`/`until_eos`, enum types, `magic`/`endian`/`align`; counted-vs-sentinel mapping rule; `BinarySchema`; lazy zero-copy `VElmt`; `binary.decode`/`binary.encode`; validator hook; full test suite. |
| **2** | Kaitai depth | `if` conditionals; computed/derived instances; substreams; `& {derive: true}` auto-length on encode; mutable/write-through `VElmt`. |
| **3** | Full parity | Bit-sized fields; the expression sublanguage; schema `import`; Erlang-style bit-pattern `match` integration; cross-runtime buffer bridge (share `Velmt` buffer with JS `Uint8Array`). |

---

## 9. Resolved Decisions (Phase 1 Locked)

**All folded into the proposal:**

1. **Syntax (USER, revised 2026-10-15).** Explicit `type A : binary & {…} { … }`; per-field non-length layout via trailing `& {…}` metadata. This exception applies directly at binary root and field slots (S11.5.1v2). `&` elsewhere remains intersection and `that` remains a predicate (S10.1.1v5). The initial proposal to overload `that` is superseded in Appendix S.
2. **Array length.** Lives in type position as `T[expr]`; `expr` may be a literal, a const, or the **name of a previously-decoded field** (`int8[len]`). No annotation key, no synthetic counter — a length field exists only if the wire format has one.
3. **Element shape.** Counted/sized content (scalars, nested structs, `T[N]`, `T[prev_field]`) → **attributes**. Only sentinel-/EOS-terminated content with no on-wire count (`until` / `until_eos`) → **child nodes**.
4. **Enums.** Ordinary Lambda type declaration `type Name { label: value, … }`, used directly as a field type — decode int → label, encode label → int.
5. **Nested endianness.** A nested `: binary` type inherits the enclosing schema's `endian` unless it declares its own (Kaitai-style).
6. **Failure model.** Cheap file-level checks (root `magic`, declared/fixed-stride span vs. buffer length) error at `decode`; everything else errors on the offending field access. No fabricated count/size fields.

**No open questions remain — Phase 1 design is locked.** Items deferred *by phase* (not open): the general expression sublanguage for `T[expr]`/`if` (Phase 3 — Phase 1 accepts only literal/const/bare-field-name), `& {derive: true}` auto-length on encode (Phase 2), conditionals/computed instances/substreams (Phase 2), bit-sized fields and schema `import` (Phase 3).

---

## 10. Native schemas and the PDF callback implementation (2026-10-15)

The [PDF phase 2 implementation](impl/Lambda_Impl_PDF_Output_Phase2.md) uses
the shared native walker and schema-backed callback records. Tree and text
fragment links remain native. Property references use the same lazy field
accessor as bounded byte layouts, under **S11.5.1v2, S11.5.2, S11.5.3v3 / D4.4.1–D4.4.2**.

The implemented declaration form uses trailing `& {…}` metadata directly at
the root and field slots of `: binary` declarations (S11.5.1v2). Metadata is
parsed as an ordinary map into a separate AST slot, never as an intersection
operand or a constrained-type predicate. `&` inside a nested/parenthesized
type expression retains its ordinary intersection meaning. `that` remains a
predicate; binary field and record predicates are explicitly rejected by the
current physical-layout profile rather than silently treated as metadata.
`binary_decode(bytes, Schema)` reads at offset zero. Section 12 covers nonzero offsets. Root metadata
selects endianness, or `layout: 'native'` with a registered `binding` name.
An unspecified nested byte order inherits its parent; an unspecified root
uses native order (S11.5.1v2).
`T? & {pointer: 'native'}` selects a nullable native property reference.
Native bindings supply compiler-derived locators and typed wrapper access;
schema declaration order does not define a C/C++ ABI. Native helpers may also
declare boxed Item fields, whose exact edges are traced while the record owner
is valid. Their declared logical type and nullability are checked at binding
and access. Such fields cannot be reconstructed from arbitrary bytes.

Schemas remain first-class Type values using **D4.1.1**'s internal binary
schema kind. The current declaration descriptor reuses TypeObject's
declaration/index prefix, without creating a nominal map constructor. The
backend uses the existing Velmt vtable and GC hooks (**D9.5.5**), rather than
the earlier VElmt/header sketches. A record retains its schema declaration;
`record is Schema` recognizes that descriptor and aliases preserve it.

`BinarySchemaOwner` is a refcounted invalidation control over the existing
native storage lifetime, not a new allocator. A session invalidates it before
releasing document/view storage. Callback-local context and text projections
have shorter controls, invalidated before scratch reuse. A surviving wrapper
cannot read a closed owner. Byte views trace their Binary source; native views
precisely trace their selected Item fields, including nested property records.
The same field visitor temporarily roots these Items during carrier allocation,
before the new wrapper can publish its own trace edge (D6.3.3–D6.3.4).

Fixed-width fields, nested records, explicit field offsets and typed native
property references form the initial subset. Native counted spans and
manifest-generated bindings are specified in §11. Section 12 covers buffer arrays.
Serialization, general relative references and cyclic graphs remain unfinished. The complete phase 1 scope
in §8 is therefore not marked finished. Formal implementation marks remain
until those gates close.


## 11. Native counted spans and generated bindings (USER, 2026-10-15)

**S11.5.3v3–S11.5.4 / D4.4.1–D4.4.2** extend the fixed-record profile.
A native field `Entry[count] & {pointer: 'native'}` is one pointer to contiguous
entries, never an array of pointers. Scalar spans use the same generic accessor
and return VArray. A count is a nonnegative integer literal or an admitted
integer field, which can occur after the pointer in the declaration and C++
layout. The binding resolves that dependency after all fields are admitted.
The host binding supplies capacity and compiler-derived stride; script count
metadata cannot enlarge the allocation admitted by the host. General count
expressions, pointer tables and recursive schema graphs remain outside P2.

The user selected both nonnullable and nullable spans. `Entry[n]?` means the
whole collection may be absent, whereas nullable elements are not part of this
profile. Null plus zero count yields an empty VArray for `Entry[n]` and null for
`Entry[n]?`. A nonnull pointer with zero count yields an empty VArray in either
case. Null with positive count, negative counts, overflow and counts beyond
capacity fail before reading elements. An owned `binary[n]` byte copy cannot
keep a dangling native address after invalidation; live arrays and record
subviews retain the shared owner control and fail after it closes.

The native manifest is the editable source for selected fields, C++ member
bindings, count/capacity members and Lambda declarations. Generation emits
compiler-checked scalar/target types and a complete manifest fingerprint in
both the host descriptor and Lambda root `version` metadata. Binding requires
exact fingerprint and descriptor-ABI equality before publishing a view, then
checks every selected field's representation, target and extent contract.
Changing an unselected manifest field still changes the fingerprint. Unversioned
handwritten fixture bindings can bind only unversioned declarations.

Structural invalidation checks cover fields, keys/values, tags/namespaces,
child/index access, counts, validation and formatting. Error reporting happens
before an invalidated count can appear empty. Precise GC visits span records'
selected Item edges, including during carrier publication; arbitrary native
memory is never scanned. The host must freeze and pin all admitted allocations
for the owner scope. A capacity describes the host's allocation contract, not
proof that any arbitrary process address is readable.


## Appendix S. Superseded syntax decisions

~~The initial proposal allowed any type field to carry a trailing `that {…}`
annotation map and used `: binary that {…}` for root metadata. The first native
PDF increment limited that reinterpretation to binary declarations.~~
Superseded by the user's 2026-10-15 selection of `& {…}` at binary declaration
slots (S11.5.1v2, S11.5.3v3). `that` keeps its predicate role.

~~S10.1.1v3 described `|`, `&` and `!` as type operators, and only that,
everywhere.~~ S10.1.1v5 preserves that algebra outside the explicit binary
metadata slots and records the scoped exception. The exception avoids making
a scalar layout such as `u32 & {offset: 4}` an impossible scalar/map
intersection. No new metadata keyword or script-visible pointer type is added.



~~Native schemas name a host binding, without requiring a complete manifest
revision. Native export bindings use shared C++ macros, with generation from
one manifest left as follow-up work.~~ Replaced by S11.5.3v3 / D4.4.1:
generated versioned contracts reject stale or incompatible declarations before
publishing a native view. D4.4.2 extends the same owner control and precise
Item tracing to span records and all structural read paths.

---

## Formal Design detail (relocated 2026-11-04)

Formal Design spec 61.0.0 (2026-11-04) keeps only principles and stable
decisions. This section keeps the full text that the old rulings below had
before the rewrite, because their detail belongs to this record. Each
heading gives the old ID and the new ruling. IDs inside the text use the
new numbering. Implementation history:
[`Lambda_Impl_Formal_Design_History.md`](impl/Lambda_Impl_Formal_Design_History.md).

### ex-D3.5.1v2 → D4.4.1

**D4.4.1*** Binary schemas compile to immutable, module-owned field
descriptors; one schema-backed Velmt backend serves bounded byte buffers
and declared native layouts. Native fields use compiler-derived locations,
widths and typed reference loads, including inherited members and ownership
wrappers. A single manifest generates the native bindings and Lambda
declarations. Admission checks the binding ABI, complete manifest revision,
selected logical/storage kinds, typed targets and span stride/extent
contracts before publication. A mismatch rejects admission; a byte buffer
cannot grant native memory access. [Binary_Schema §10]

### ex-D3.5.2v2 → D4.4.2

**D4.4.2*** Native schema views retain an invalidatable lifetime control;
the host pins the admitted storage, and invalidation precedes its release.
Every record and VArray subview shares that control. Counted native spans
validate counts against host-admitted allocation extents before lazy access.
Structural reads, enumeration and validation check invalidation before
treating a count as empty. Precisely trace declared native Item fields,
including records in spans, before publishing a carrier and while it lives;
retain byte-source edges; never scan arbitrary native memory. Field
access checks validity before touching storage. No native address or
ownership transfer becomes script-visible. [D5.5.1, D6.3.3–D6.3.4;
Binary_Schema §10]

## 12. Indexed buffer records and inline arrays (2027-01-01)

S11.5.5 and D4.4.3 extend the buffer profile using the same descriptors as
S11.5.2. The [Crate schema](../lmd/package/scene/usdc.ls) declares an
88-byte header with a fixed `i64[8]` reserve, a directory ending in
`Section[count]`, a 16-byte name field and per-table row counts.
`binary_decode_at` interprets offsets relative to the supplied byte view.
A package member can start anywhere in its archive.

The compiler binds a count to a preceding integer and requires a fixed
element stride. Only the final field of a root can have dynamic extent.
Decode checks the prefix and tail using remaining bytes divided by stride.
Reading a record array creates a VArray. It retains the original binary
through a precise GC edge. A row uses the same source and its own offset.
Byte fields use the immutable slice path. S11.5.4 still governs native
capacity checks, copies and invalidation.

Under S11.5.5 and D4.4.3 the native numeric view helper checks the
dimensions, element width and alignment against the current byte slice.
The Input arena and a published Lambda array each retain the backing
storage. A copy-on-write update detaches the lanes. A caller must supply
a native-endian layout and use owned storage when sharing is unavailable.

Keep compression, dictionary indexes and USD path reconstruction in the
runtime codec. The general engine has no dependency on USD, LZ4 or a
particular file header. See [array examples](../test/lambda/binary_schema_arrays.ls)
and [lifetime tests](../test/test_binary_schema_gtest.cpp).
