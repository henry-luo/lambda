// S11.5.2 / S11.5.5. Crate offsets are relative to the layer, including in USDZ.
import utf8: lambda.io.utf8

type Header : binary & {endian:'little'} {
    magic: binary[8], major: u8, minor: u8, patch: u8,
    toc: i64 & {offset:16}, reserved: i64[8]
}
type Section : binary {
    label: binary[16], start: i64, size: i64
}
type Directory : binary & {endian:'little'} {
    count: u64, entries: Section[count]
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
    let check=if (header.magic!=binary("PXR-USDC")^ or header.major!=0 or header.minor<4 or header.minor>15)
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

pub fn tables(bytes:binary) array^ {
    let layout=inspect(bytes)^
    let index=map([for (r in layout.sections) (r.key,r)])
    let names=["TOKENS","STRINGS","FIELDS","FIELDSETS","PATHS","SPECS"]
    let rows=[for (key in names) table(bytes,index[key])^]
    let data=slice(bytes,0,min([for (r in layout.sections) r.start]))
    return [data,layout.version[1],rows,len(bytes)]
}

pub fn decode(bytes:binary) element^ => lambda.sys.usdc_unpack(tables(bytes)^)^
