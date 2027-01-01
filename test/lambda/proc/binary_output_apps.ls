// S11.5.6. Compare independent packet and audio encoders at the byte boundary.
import wire: lambda.sync.object_wire
import pcm: lambda.audio.pcm

type Length : binary & {endian:'little'} {n:u32}
type Wave : binary & {endian:'little'} {
    riff:binary[4] & {const:b'\x52494646'}, size:u32,
    fmt:binary[8] & {const:b'\x57415645666D7420'},
    chunk:u32 & {const:16}, codec:u16 & {const:1}, channels:u16,
    rate:u32, bytes:u32, stride:u16, bits:u16 & {const:16},
    data:binary[4] & {const:b'\x64617461'}, payload:u32
}
pn main() {
    let sizes=[0,1,255,256,65535,65536,16777216,4294967295]
    let head=binary_encode({size:44,channels:2,rate:8000,bytes:32000,stride:4,payload:8},Wave)^
    let stereo=pcm.wav([0.0,0.5],8000,[1.0,-1.0])^
    print([all([for (n in sizes) binary_encode({n:n},Length)^==wire.encode_u32(n)^]),
        len(head)==44,head==slice(stereo,0,44)])
}
