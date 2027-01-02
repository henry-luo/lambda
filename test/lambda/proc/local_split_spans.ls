// S17.1.1, S17.4.1. Empty fields, clamped slices, Unicode and escaping strings.
pn parse_row(line, i: int) {
    let fields = split(line, "|")
    let part = fields[i]
    let pos = index_of(part, "=")
    return [len(fields), fields[0], pos, len(part), slice(part, -3, pos), slice(part, pos + 1, 100)]
}
pn parse_int(line) {
    let pieces = split(line, ",")
    let digits = pieces[1]
    int(digits)
}
pn retain(line) {
    let fields = split(line, "|")
    let part = fields[1]
    return [part, fields, index_of(part, "=")]
}
pn compare_field(line, i: int) {
    var text = line
    let parts = split(text, "|")
    text = "overwritten"
    let key = parts[i]
    return [key == "id", key != "", parts[last], index_of(parts[0], "a")]
}
pn main() {
    print(parse_row("a|x=ab=c||", 1)); print("\n")
    print(parse_row("a|π=😀||", 1)); print("\n")
    print(parse_row("|=|", 1)); print("\n")
    print([parse_int("x, -127 ,"), parse_int("x,22x,") is error]); print("\n")
    print(retain("prefix|k=v|")); print("\n")
    print([compare_field("name|id|", 1), compare_field("π|id", 0)]); print("\n")
    print([compare_field("", 0), compare_field("x", 3)]); print("\n")
}
