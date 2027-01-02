let labels: string[] = ["zero", "one", "two"]

// S7.7.2v2: absent array elements leave independent outcomes in the block.
pn read_pair(data: int[], start: int) {
    var i = start
    var sum: int = 0
    var missing = false
    var failed_key = false
    var label: string = "value-"
    while (i == start) {
        var a: int = data[i]
        var b: int = data[i + 1]
        sum = if (type(a) == error or type(b) == error) -1 else a + b
        missing = type(a) == error or type(b) == error
        failed_key = type(data[b % 3]) == error
        label = label ++ labels[(a + b) % 3]
        i = i + 1
    }
    print([sum, missing, failed_key, if (label is error) "failed" else label]); print("\n")
}

// A loop-carried float can be unboxed only while all shifted reads fit.
pn shifted(xs: float[], start: int, count: int) {
    var row: int = start
    var previous: float = xs[row]
    var i = 0
    while (i < count) {
        previous = previous + xs[row] + xs[row + 1]
        row = row + 1
        i = i + 1
    }
    print([row, if (type(previous) == error) -1.0 else previous]); print("\n")
}

pn compare_at(xs: int[], ys: int[], position: int) int {
    var offset = 0
    while (offset < len(ys) and xs[position + offset] == ys[offset]) {
        offset = offset + 1
    }
    return offset
}

pn reverse_at(xs: int[], ys: int[], position: int) int {
    var offset = len(ys) - 1
    while (offset >= 0 and xs[position + offset] == ys[offset]) {
        offset = offset - 1
    }
    return offset
}

type Link = {key: int, child: Link?}
pn connect(var node: Link, other: Link?) {
    node.child = other
}

pn try_connect(var node: Link, other: any) {
    node.child = other
}

fn selected(words: string[] as W) W => words

pn append_code(code: int) {
    var text: string = ""
    var i = 0
    while (i < 5) {
        text = text ++ chr(65 + i)
        i = i + 1
    }
    let old = text
    text = text ++ chr(code)
    text = text ++ chr(33)
    print([old, text]); print("\n")
}

pn main() {
    let xs: int[] = [9, 4, 5]
    let ys: int[] = [4, 5]
    read_pair(xs, 1)
    read_pair(xs, 2)
    read_pair(xs, 5)
    let values: float[] = [1.0, 2.0, 3.0, 4.0]
    shifted(values, 1, 2)
    shifted(values, 2, 2)
    shifted(values, 9, 0)
    print([compare_at(xs, ys, 1), compare_at(xs, ys, 2), compare_at(xs, ys, -1),
        compare_at(xs, ys, 9007199254740991)]); print("\n")
    print([reverse_at(xs, ys, 1), reverse_at(xs, ys, 2), reverse_at(xs, ys, -1)]); print("\n")
    var node: Link = {key: 1, child: null}
    var leaf: Link = {key: 2, child: null}
    connect(node, leaf)^
    let saved = node
    let rejected = try_connect(node, 42)
    print([rejected is error, node.child.key]); print("\n")
    connect(node, null)^
    leaf.key = 3
    print([saved.child.key, node.child, leaf.key]); print("\n")
    append_code(90)
    append_code(955)
    append_code(1114112)
    var bytes: string = "prefix"
    bytes = bytes ++ chr(0)
    bytes = bytes ++ chr(0)
    print([len(bytes), ord(bytes[7]), selected(["kept"])]); print("\n")
}
