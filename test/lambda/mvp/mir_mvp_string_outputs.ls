// D5.4.6: successive leaves reborrow one parameter of the recursive walk.
pn emit_leaves(depth: int, piece: string, var out: string) int^ {
    if (depth == 0) {
        out = out ++ piece
        return 1
    }
    let left = emit_leaves(depth - 1, piece, out)^
    let right = emit_leaves(depth - 1, piece, out)^
    return left + right
}

// S9.1.2: a published prefix cannot change on subsequent appends.
pn keep(var out: string) string^ {
    out = out ++ "a"
    out = out ++ "b"
    let saved = out
    out = out ++ "c"
    return saved
}

pn dynamic(var out: string, piece: any) {
    out = out ++ piece
}

// S9.1.3v4: a plain argument observes the value from before the borrow.
pn report_prior(prior: string, var out: string) {
    out = out ++ "!"
    print([len(prior), len(out)]); print("\n")
}

// A multi-byte suffix can still fit the capacity reserved by an ASCII append.
pn emit_codes(code: int) {
    var text: string = ""
    text = text ++ chr(65)
    text = text ++ chr(code)
    text = text ++ chr(code)
    print(text); print("\n")
}

type Box = {text: string}

pn main() {
    var out: string = "start"
    let leaves = emit_leaves(8, "x", out)^
    let saved = out
    let more = emit_leaves(3, "λ", out)^
    print([leaves, more, len(saved), len(out), ends_with(saved, "x"), ends_with(out, "λ")]); print("\n")
    // S9.3.1: retain the published string across a run of separate borrows.
    let history = [out]
    var i = 0
    while (i < 128) {
        i = i + emit_leaves(0, "q", out)^
    }
    print([len(history[0]), len(out)]); print("\n")
    report_prior(out, out)
    var text: string = ""
    let prior = keep(text)^
    dynamic(text, null)
    dynamic(text, 42)^
    print([prior, text]); print("\n")
    emit_codes(955)
    var box: Box = {text: ""}
    let initial_count = emit_leaves(2, "x", box.text)^
    let snapshot = box
    let final_count = emit_leaves(0, "z", box.text)^
    print([snapshot.text, box.text]); print("\n")
}
