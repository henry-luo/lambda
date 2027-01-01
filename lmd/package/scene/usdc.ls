// S11.5.2, S11.5.5–S11.5.7. Crate offsets are relative to the layer, including in USDZ.
import utf8: lambda.io.utf8

type Header : binary & {endian:'little'} {
    magic: binary[8] & {const:b'\x5058522D55534443'}, major: u8, minor: u8, patch: u8,
    toc: i64 & {offset:16}, reserved: i64[8]
}
type Section : binary {
    label: binary[16], start: i64, size: i64
}
type Directory : binary & {endian:'little'} {
    count: u64 & {derive:'entries'}, entries: Section[count]
}
type Table : binary & {endian:'little'} {count: u64}

fn section(entry,toc) map^ {
    let tag_bytes=entry.label
    let stop=[for (i in 0 to 15 where tag_bytes[i]==0) i][0]
    let check=if (stop==null or stop==0 or entry.start<88 or entry.size<0 or entry.start>toc - entry.size)
        raise error("USDC: invalid section")
    let pos=int(entry.start)^, end=pos+int(entry.size)^;
    {key:utf8.decode(slice(tag_bytes,0,stop))^,start:pos,end:end}
}

pub fn inspect(bytes:binary) map^ {
    let header=binary_decode(bytes,Header)^
    let check=if (header.major!=0 or header.minor<4 or header.minor>15)
        raise error("USDC: invalid signature or unsupported Crate version")
    let toc=int(header.toc)^
    let directory=binary_decode_at(bytes,Directory,toc)^
    let bounded=if (toc<88 or directory.count<6 or directory.count>64) raise error("USDC: invalid directory")
    let rows=[for (entry in directory.entries) section(entry,toc)^]
    let overlap=if (any([for (i,x in rows) for (j,y in rows where i<j)
        x.key==y.key or (x.start<y.end and y.start<x.end)])) raise error("USDC: overlapping or duplicate sections")
    return {version:[header.major,header.minor,header.patch],sections:rows}
}

fn table(bytes,row) array^ {
    let check=if (row==null or row.end - row.start<8) raise error("USDC: missing or truncated table")
    let header=binary_decode_at(bytes,Table,row.start)^;
    [header.count,slice(bytes,row.start+8,row.end)]
}

let names=["TOKENS","STRINGS","FIELDS","FIELDSETS","PATHS","SPECS"]

pub fn tables(bytes:binary) array^ {
    let layout=inspect(bytes)^
    let index=map([for (r in layout.sections) (r.key,r)])
    let rows=[for (key in names) table(bytes,index[key])^]
    let data=slice(bytes,0,min([for (r in layout.sections) r.start]))
    return [data,layout.version[1],rows,len(bytes)]
}

pub fn decode(bytes:binary) element^ => lambda.sys.usdc_unpack(tables(bytes)^)^

fn section_label(key) binary^ {
    let raw=binary(key)^
    return binary([for (i in 0 to 15) if (i<len(raw)) raw[i] else 0])^
}

// The value arena starts immediately after the bootstrap. Its references
// are layer-relative, just like the offsets resolved by binary_assemble.
pub fn encode(layer) binary^ {
    let base={major:0,minor:11,patch:0,reserved:[0,0,0,0,0,0,0,0]}
    let origin=binary_size({*:base,toc:0},Header)^
    // A prepared text package can contain source-only members.
    let node=if (layer.source is string and len(content(layer)^)==0)
        parse(layer.source,'usda')^ else layer
    let parts=lambda.sys.usdc_pack(node,origin)^
    let entries=[for (key in names) {label:section_label(key)^,start:<offset target:key>,size:<size target:key>}]
    let header={*:base,toc:<offset target:"directory">}
    return binary_assemble([
        <record id:"header",schema:Header,value:header>,
        <bytes id:"values",value:parts[0]>,
        *[for (i,key in names) <bytes id:key,value:parts[i+1]>],
        <record id:"directory",schema:Directory,value:{entries:entries}>
    ])^
}
