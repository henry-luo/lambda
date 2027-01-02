type Row : binary {code: i16, data: binary[2]}
type Table : binary & {endian:'big'} {count: u16, rows: Row[count]}
type Packet : binary & {endian:'little'} {
    magic: binary[4] & {const:b'\x4C4D4431'},
    size: u32 & {derive:'body'},
    body: binary[size]
}
type Padded : binary & {endian:'little'} {flag:bool, code:u16 & {offset:4}}
type Index : binary & {endian:'little'} {start:u32,size:u32}
type Wide : binary & {endian:'big'} {a:i64,b:u64}
type Overlap : binary {a:u32, b:u16 & {offset:2}}
type Entry : binary & {endian:'little'} {kind:u8 & {const:7}, values:f32[2]}
type Group : binary {n:u8 & {derive:'rows'},rows:Entry[n]}
type Small : binary {size:u8}
type Floats : binary & {endian:'big'} {a:f32,b:f64}
type Flags : binary {ok:bool}
let floats=binary_decode(b'\x7FA000010000000000000000',Floats)^
let flags=binary_decode(b'\x02',Flags)^
let data=binary_encode({rows:[{values:[0.5,1.5]},{values:[1.0,0.0]}]},Group)^
let decoded=binary_decode(data,Group)^
let table={count:2,rows:[{code:-2,data:binary("Ab")^},{code:258,data:binary("CD")^}]}
let bytes=binary_encode(table,Table)^
let p=binary_decode_at(b'\xCC01AABBCC3412DD',Padded,1)^
let packet=binary_encode({body:b'\x00FF41'},Packet)^
let result=binary_assemble([
    <record id:"index",schema:Index,value:{start:<offset target:"data">,size:<size target:"data">}>,
    <bytes id:"data",align:16,value:b'\xDEAD00'>
])^;
[bytes==b'\x0002FFFE416201024344',binary_size(table,Table)^==10,
 binary_encode(binary_decode(bytes,Table)^,Table)^==bytes,
 binary_bytes(p)^==b'\x01AABBCC3412',binary_encode(p,Padded)^==b'\x010000003412',
 packet==b'\x4C4D44310300000000FF41',binary_decode(packet,Packet)^.size==3,
 result==b'\x10000000030000000000000000000000DEAD00',
 binary_encode({body:null},Packet)^==b'\x4C4D443100000000',
 binary_encode({a:i64("-9223372036854775808"),b:18446744073709551615u64},Wide)^==b'\x8000000000000000FFFFFFFFFFFFFFFF',
 binary_encode({count:3,rows:table.rows},Table) is error,
 binary_encode({code:40000,data:b'\x0000'},Row) is error,
 binary_encode({flag:true,code:4,extra:1},Padded) is error,
 binary_encode({a:1,b:2},Overlap) is error,
 binary_decode(b'\x4C4D44320300000000FF41',Packet) is error,
 binary_encode({size:1,body:null},Packet) is error,
 binary_assemble([<record id:"x",schema:Index,value:{start:<offset target:"y">,size:1}>]) is error,
 binary_assemble([<bytes id:"x",value:null>,<bytes id:"x",value:null>]) is error,
 data==b'\x02070000003F0000C03F070000803F00000000',
 binary_encode(decoded,Group)^==data,binary_bytes(decoded.rows[1])^==b'\x070000803F00000000',
 binary_decode(b'\x01080000000000000000',Group) is error,
 binary_encode({values:[true,false]},Entry) is error,
 binary_encode({values:[1e80,0]},Entry) is error,
 binary_encode({values:[1,2],kind:8},Entry) is error,
 binary_encode({size:1.2},Small) is error,
 binary_bytes({size:0}) is error,
 binary_assemble([<bytes id:"x",align:3,value:null>]) is error,
 binary_assemble([<record id:"a",schema:Small,value:{size:<offset target:"b">}>,
    <bytes id:"b",align:256,value:b'\x01'>]) is error,
 binary_encode({a:-0.0,b:1.0},Floats)^==b'\x800000003FF0000000000000',
 binary_bytes(floats)^==b'\x7FA000010000000000000000',
 binary_encode(floats,Floats)^==b'\x7FC000000000000000000000',
 binary_bytes(flags)^==b'\x02',binary_encode(flags,Flags) is error]
