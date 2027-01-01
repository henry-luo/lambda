# Grammar-based binary output for Lambda

**Status** — Implemented 2027-01-01. S11.5.6–S11.5.8 and D4.4.4 govern
physical output, named parts and checked byte grammar emission.

**Scope** — Encode a value with a physical layout or an eligible byte grammar.
Assemble larger files from records and byte ranges. Use static USDC as the
first multi-section application.

**Formal linkage** — S11.5.1v2, S11.5.2 and S11.5.5 define buffer layouts and
decoding. D4.4.1 and D4.4.3 cover descriptors and byte ownership. S11.5.3v3,
S11.5.4 and D4.4.2 govern host projections. S2.2.2v2, S7.4.4, S7.6.3v3 and
S12.1.1v5 govern empty binaries, errors and purity. The existing byte grammar
is [GM14](Lambda_Design_Grammar_Parser.md#71-byte-grammar-input-gm14).
See [the verification record](impl/Lambda_Impl_Scene_USD.md#current-checkpoint).

## 1. Operations

Use `binary_encode(value, schema)^` as the counterpart of `binary_decode(bytes, schema)^`.
Compile the physical layout once. Use its field order, widths, byte order,
offsets and counts in both directions. Output admits nonoverlapping buffer layouts.

| Author's task | Operation | Source of output order |
|---|---|---|
| Write one record or a counted table | `binary_encode(value, T)^` | The `type T : binary` declaration |
| Preserve the exact original bytes of a decoded record | `binary_bytes(view)^` | The bounded input range |
| Size a record before placing a dependent payload | `binary_size(value, T)^` | The encoder's checked layout pass |
| Lay out a file with sections and forward offsets | `binary_assemble(parts)^` | An ordered collection of named parts |
| Emit a byte protocol with literal delimiters | `binary_encode(value, g)^` | An output-capable `grammar g` rule |
| Store the result | Existing `output(bytes, path)^` in a procedure | Raw binary I/O |

This refines [the earlier serialization sketch](Lambda_Type_Binary_Schema.md#6-phase-1--schema-driven-serialization-the-round-trip).
A separate operation for original bytes lets callers choose whether
to validate and repack a value.

## 2. One declaration, both directions

```lambda
type Row : binary {code: i16, data: binary[2]}
type Table : binary & {endian:'big'} {
    count: u16,
    rows: Row[count]
}

let table = {count:2, rows:[
    {code:-2, data:binary("Ab")^},
    {code:258, data:binary("CD")^}
]}
let bytes = binary_encode(table, Table)^
let decoded = binary_decode(bytes, Table)^;
bytes == b'\x0002FFFE416201024344';
decoded.rows[0].code == -2;
binary_encode(decoded, Table)^ == bytes
```

The count occupies the first two bytes. Each row occupies four. The nested
signed integer inherits big-endian order. This also works with ordinary
elements such as `<Row code:-2, data:b'\x4162'>`. A constructed map can be
encoded without acquiring the declaration identity that `record is Table`
checks under S11.5.2.

```lambda
pn save_table(table, path) {
    let bytes = binary_encode(table, Table)^
    return output(bytes, path)^
}
```

Encoding is pure. An encoding error propagates before the procedure calls
`output`. The existing output path owns file permissions, replacement and
write errors. If a later
`format(value, T)` convenience is useful, it should call the same encoder.

### Input and conversion rules

- Accept maps, plain element attributes and buffer-backed schema views.
  Read fields by name and emit in declaration order at their specified
  offsets. Reject missing or extra fields and unconsumed element children.
  A caller can project a larger application object into a record explicitly.
  Distinguish an absent key from a present null value.
- Accept `bool` for a one-byte boolean. Write 0 or 1. A byte value of 2
  fails the reader's boolean check and cannot be emitted as a boolean.
- Check integral values for exactness and destination range before narrowing
  to `i8` through `u64`. Preserve the full signed and unsigned 64-bit domains.
  Avoid conversion through `double`. S4.1.5 arithmetic wraparound does not
  justify silently truncating a field at a format boundary.
- Emit IEEE `f32` and `f64` at the declared precision, rounding once to
  nearest with ties to even. Preserve signed zero and infinities, reject
  finite overflow and use a deterministic quiet NaN for canonical output.
  Use the raw byte operation when NaN payload bits matter.
- Accept fixed and counted arrays of scalar values or fixed-size records,
  including dense numeric arrays and decoded array views. Check rank, count,
  stride and type. Treat `binary[n]` as exactly n bytes, including embedded
  NULs. For zero count require `[]` for an array and a present `null` for a
  byte field. A zero-byte result is `null` under S2.2.2v2. Creating an empty
  file remains a separate operation under S2.2.4.
- Follow S11.5.1v2 for inherited byte order and the native root default.
  Specify byte order on portable file roots. Zero-fill gaps. Reject
  overlapping write ranges, even when an existing read layout uses aliases.
  Preserve support for reading those layouts.
- Reject native-bound layouts, native pointers, host callbacks and boxed
  Item slots recursively. An application can copy logical data from an
  admitted host view into a separate wire record while that view is valid.

An invalid field reports the path, byte offset and reason through the
ordinary Lambda error channel. For example, a code of 40000 in the second
row fails with `Table.rows[1].code at byte 6: scalar type or range mismatch`.
The caller can propagate the error with `^`. No partial binary is visible.

### Original bytes and canonical output

```lambda
type Padded : binary & {endian:'little'} {
    flag: bool,
    code: u16 & {offset:4}
}
let p = binary_decode_at(b'\xCC01AABBCC3412DD', Padded, 1)^;
[binary_bytes(p)^,         // b'\x01AABBCC3412'
 binary_encode(p,Padded)^] // b'\x010000003412'
```

Both results exclude the surrounding bytes. Only the first preserves the
three original padding bytes. The raw operation returns an immutable slice
when storage permits and does no semantic validation of unread fields.
For a counted tail its extent includes the actual count times the stride.
For a nested view it preserves the enclosing byte order. Encoding that same
value as a standalone root follows the root declaration.

An unconditional same-schema byte copy would bypass lazy field checks and
make canonical output depend on padding. Permit that optimization only
when the entire range is known to be valid and already canonical.

## 3. Counts, constants and whole files

Counts can be explicit. S11.5.6 adds two optional annotations in the
field metadata slots defined by S11.5.1v2.

```lambda
type Packet : binary & {endian:'little'} {
    magic: binary[4] & {const:b'\x4C4D4431'},
    size: u32 & {derive:'body'},
    body: binary[size]
}
binary_encode({body:b'\x00FF41'}, Packet)^
// b'\x4C4D44310300000000FF41'
```

A constant is emitted when omitted and checked when supplied or decoded.
`derive:'body'` names the array whose element count supplies this integer.
For `binary` the unit is bytes. A supplied count must agree. The reader
still reads the real integer on the wire and bounds the tail before access.
Reject conflicting dependencies and counts outside the integer's range.
Restrict the first derivation to a direct matching count binding. This
requires no general expression evaluator inside a schema.

### Assemble sections with known sizes and forward references

S11.5.5 allows one dynamic tail after a fixed prefix. Many files contain
several variable regions and a directory. Keep each record independently
decodable and express file order as ordinary Lambda data.

```lambda
type Index : binary & {endian:'little'} {start:u32, size:u32}

let file = binary_assemble([
    <record id:"index", schema:Index, value:{
        start:<offset target:"data">,
        size:<size target:"data">
    }>,
    <bytes id:"data", align:16, value:b'\xDEAD00'>
])^;
file
// index = {start:16, size:3}, followed by eight zero bytes and DE AD 00
```

The tags are assembly instructions, local to this API. The current
implementation accepts up to 65,536 parts and a 32-bit total byte length.
The encoder checks the extent before allocating the output. An offset
or size can occupy only a fixed-width integer slot. The same marker in
ordinary `binary_encode` is a type error. Offset is absolute from byte
zero of this assembly. Size excludes preceding alignment padding.
`align` defaults to 1 and must be a positive power of two.
The complete result above is
`b'\x10000000030000000000000000000000DEAD00'`.

1. **Measure** each part from the schema and actual data. Resolve counts,
   validate shapes and freeze variable-size payloads once.
2. **Place** parts in sequence with checked alignment. Record each unique
   ID, start and length. Reject invalid alignment, duplicates and overflow.
3. **Resolve** fixed-width references, including forward references. Check
   missing targets and destination ranges. A reference cannot control a
   count, choice, compression operation or any other layout dimension.
4. **Emit** each part once into its assigned range. All references are
   known before the first byte is written.

A header may point to the directory while the directory points back into
the file. These references do not create a sizing cycle. Compress a payload
before placement if its stored length depends on compression. Keep checksums
and encodings in explicit format helpers until common use cases establish
a reusable contract.

Expose the same measure pass as `binary_size(value, T)^` when a format
helper must know the size before it can construct later parts. Return
the total byte count, including gaps and the actual dynamic tail. Apply
the same validation as encoding without allocating the output. Ordinary
records still need only one call to `binary_encode`.

## 4. USDC as the driving application

Under D9.1.1v4 and D10.1.11v2 the input is a retained, typed USD layer.
Scene3D authoring and physics continue to use their own field names.
The runtime adapter maps those fields to USD declarations before encoding.
Keep Crate-specific work in Lambda's runtime and scene package.

[The Lambda module](../lmd/package/scene/usdc.ls) shares Header,
Section and Directory with the reader. It measures the bootstrap with
`binary_size`, then calls the private [native packer](../lambda/runtime/usdc_write.cpp)
with the layer and the first value offset. The packer returns the value
arena followed by TOKENS, STRINGS, FIELDS, FIELDSETS, PATHS and SPECS.
The script places those bytes with `binary_assemble`. Each directory
entry references its section by name. The header references the directory
and its count derives from the entry array.

The existing header occupies 88 bytes, including a five-byte gap before
the table-of-contents offset at byte 16. A directory has an eight-byte
count and 32 bytes per entry. Six entries require 200 bytes. The example
allows a null byte part for an empty value area, with zero stored length.

The writer uses Crate 0.11.0. The bootstrap, value area and six
tables together are bounded by the 64 MiB scene buffer limit. The
directory adds 200 bytes. The packer bounds each table at eight million
entries and has a 32-million-unit work budget. It interns tokens, strings and paths,
encodes typed values and list edits and emits structural tables with
integer delta coding and LZ4. Value offsets are known before compression.
Arrays in the value arena use uncompressed lanes. A newly encoded file
can differ byte-for-byte from an equivalent input file.

Retained layers and structured edits go directly into the packer.
New Scene3D objects use the existing authoring adapter, which currently
builds a typed layer via USDA. The Crate encoder itself consumes that
layer. USDZ defaults to text. `usd.encode(doc,'usdz',{encoding:'usdc'})^`
writes binary members. Raw packages preserve their original bytes.

## 5. Output from byte grammars

Lambda also supports `parse(binary, g)` under GM14. A PEG describes what
input to accept. Choices, omitted whitespace and lookahead can leave more
than one spelling for a value. Support a checked subset for generation.

```lambda
grammar wire {
    record = ":", id:digits, ";"
    digits := "\d"+
}
let tree = parse(b'\x3A34323B', wire)^;
[binary_encode({id:b'\x3432'}, wire)^, binary_encode(tree, wire)^]
// [b'\x3A34323B', b'\x3A34323B']
```

The current parser produces `<record id:b'\x3432', b'\x3A3B'>`. The two
punctuation bytes merge in the content. The grammar supplies their positions
around the labeled token. Concatenating the children loses the ID.

- Require each data-bearing token or subrule to be labeled. Emit literals
  from the grammar and validate token bytes against the entire token rule.
  Consume sequences in rule order and repetitions from ordered collections.
- Allow alternatives selected uniquely by a case tag. Reject ambiguity,
  missing data, unconsumed fields and counts outside the grammar bounds.
  For a parser-produced element, check the tag and any retained literal
  content against the expected projection, so edits are never ignored.
- Initially exclude implicit whitespace, hidden data, lookahead, recursive
  precedence rules and arbitrary semantic actions. Reject an unsupported
  rule only when requested for output. Existing parsing remains available.
- Verify token boundaries by parsing the completed bytes with the same
  start rule and comparing the labeled projection. A token that consumes
  its neighbor can pass local checks and still fail this test.

Use physical schemas for exact numeric storage and byte grammars for
delimited syntax. When combining them, pass an encoded record as a
bounded byte payload. A single shared output buffer can serve both.

## Appendix A. Implementation and acceptance

| Increment | Work and acceptance gate |
|---|---|
| 1. Physical records | Use `binary_encode` and bounded `binary_bytes`. Cover the existing scalar, nested, offset, fixed and counted array profiles. Assert exact bytes on interpreter and MIR JIT. |
| 2. Derived fields and assembly | Add constants, explicit count derivation, `binary_size` and named parts. Test forward offsets, padding, missing targets, duplicate IDs, overflow and failure before file output. |
| 3. Static USDC | Encode the supported static layer subset, reopen with independent OpenUSD tools and compare authored values, roles and composition. Include binary dependencies, NURBS, physics and USDZ. |
| 4. Byte grammar emission | Walk compiled GM14 productions in order. Test the labeled delimiter example, repetitions, ambiguous branches and token-boundary failures. |

Use the [schema resolver](../lambda/runtime/build_ast.cpp) and
[BinarySchemaField](../lambda/runtime/binary_schema.hpp) as the authority
for physical layout. Share width, count, extent and endian checks with
[the decoder](../lambda/runtime/binary_schema.cpp). Keep the descriptor
immutable under D4.4.1. Register the public calls alongside
`binary_decode` in [the builtin registry](../lambda/runtime/sys_func_registry.c).
For GM14 reuse [GrammarExpr](../lambda/runtime/grammar/grammar.hpp)
and the byte matcher.

Validate counts and arithmetic before allocation. Check both the host
size and the runtime binary length limit before narrowing. Root input
values and any retained temporaries through D6.3.3. Preflight external
memory, allocate one private ByteStorage for the final output and publish
the immutable binary only on success, following the
[heap binary helpers](../lambda/runtime/lambda-mem.cpp). Release temporary
storage on every error path. A block copy of numeric lanes requires
matching width, signedness, byte order, contiguous storage and canonical
bit representations. Otherwise emit checked lanes. Never serialize
pointer values or container headers.

Use [the existing table cases](../test/lambda/binary_schema_arrays.ls)
and [raw output regression](../test/lambda/proc/proc_binary_output.ls) as
starting fixtures. Check signed minima, maximum u64, floating special
values, malformed booleans, zero counts, nested endianness, truncated
slices, overlapping fields and forced GC during encoding. Compare bytes
to independent fixtures in addition to round trips.

[Application tests](../test/lambda/proc/binary_output_apps.ls) compare
the little-endian length in [sync framing](../lmd/package/sync/object_wire.ls)
at eight boundary values and reproduce the 44-byte header from
[the PCM exporter](../lmd/package/audio/pcm.ls). Streaming output remains
future work. The current API returns one contiguous binary.
