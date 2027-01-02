grammar wire {
    record = ":", id:digits, ";"
    digits := "\d"+
}
grammar items {
    row = ("[", x:letter, "]")
    letter := "a" | "b"
}
grammar tags {
    row = one:a | two:b
    a := "a"
    b := "b"
}
grammar runes {
    row = x:mark+
    mark := ":" | ";"
}
grammar greedy {
    row = a:digits, b:digits
    digits := "\d"+
}
grammar envelope {
    message = "(", payload:pair, ")"
    pair = x:digits, ":", y:digits
    digits := "\d"+
}
let bytes=b'\x3A34323B'
let tree=parse(bytes,wire)^;
[binary_encode({id:b'\x3432'},wire)^==bytes,binary_encode(tree,wire)^==bytes,
 binary_encode({id:b'\x78'},wire) is error,
 binary_encode({id:b'\x31',extra:1},wire) is error,
 binary_encode({two:b'\x62'},tags)^==b'\x62',
 binary_encode({one:b'\x61',two:b'\x62'},tags) is error,
 binary_encode({x:[b'\x3A',b'\x3B']},runes)^==b'\x3A3B',
 binary_encode({x:b'\x61'},items)^==b'\x5B615D',
 binary_encode({a:b'\x31',b:b'\x32'},greedy) is error,
 binary_encode({payload:{x:b'\x31',y:b'\x32'}},envelope)^==b'\x28313A3229',
 binary_encode({x:b'\x31',y:b'\x32'},envelope.pair)^==b'\x313A32',
 binary_encode(<record id:b'\x31',b'\x3A2D'>,wire) is error]
