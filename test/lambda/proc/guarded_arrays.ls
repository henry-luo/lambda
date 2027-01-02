// D4.3.3, S7.1.1v3. A numeric builder stays open and missing reads remain null.
pn codes(text, count) {
    var out = []
    var i = 0
    while (i < count) {
        out.push(ord(text[i]))^
        i = i + 1
    }
    out
}
fn matching(a, b) {
    var i = 0
    while (i < len(b) and a[i] == b[i]) {
        i = i + 1
    }
    return i
}
fn at(words, i) => if (i < len(words)) words[i] else ""
pn update(var flags, i) {
    flags[i] = false
    return 1
}
pn main() {
    let first = codes("aπ", 2)
    let second = codes("aπ", 3)
    print([first, second, codes("", 0)]); print("\n")
    print([matching(first, second), matching([1, "s"], [1, "x"]), matching([false], [true])]); print("\n")
    var sum = 0
    var j = 0
    while (j < 1000) {
        sum = sum + len(at(["abc"], 0)) + len(at([], 1))
        j = j + 1
    }
    print(sum); print("\n")
    var flags = fill(2, true)
    let before = flags
    update(flags, 1)^
    let bad = update(flags, 0.5)
    print([before, flags, bad is error, flags[3]]); print("\n")
}
