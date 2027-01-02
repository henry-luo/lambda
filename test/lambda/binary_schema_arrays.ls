// S11.5.5. Both the row array and record must retain the original byte view.
type Row : binary {code: i16, bytes: binary[2]}
type Table : binary & {endian:'big'} {size: u16, rows: Row[size]}
type Samples : binary & {endian:'little'} {xs: u16[2], tail: u8}
type Signed : binary {n: i8, values: i32[n]}
type Wide : binary {n: u64, values: i64[n]}
fn rows(bytes) array^ => binary_decode_at(bytes,Table,1)^.rows
let table=rows(b'\xAA0002FFFE416201024344')^
let fixed=binary_decode(b'\x3412010009',Samples)^;
[
    len(table)==2, table[0] is Row, table[0].code == -2,
    table[1].code==258, table[1].bytes==binary("CD")^,
    fixed.xs[0]==4660, fixed.xs[1]==1, fixed.tail==9,
    len(binary_decode(b'\x0000',Table)^.rows)==0,
    (binary_decode_at(b'\x0000',Table,-1) ^ {true})==true,
    (binary_decode_at(b'\x0000',Table,1) ^ {true})==true,
    (binary_decode(b'\x0001FFFF41',Table) ^ {true})==true,
    (binary_decode(b'\xFF',Signed) ^ {true})==true,
    (binary_decode(b'\xFFFFFFFFFFFFFFFF',Wide) ^ {true})==true
]
