// S7.4.4, S7.6.1v9: a later failure cannot replace a retained payload.
fn fail_number(n: int) int^ { raise error(string(n)) }
fn nested() int^ { raise error("outside", error("inside")) }

// S11.4.10: check the actual sequence after splicing.
type Row = {n: int}
fn row(n: int) Row => {n: n}
fn names(items: array) string[]^ => [for (i in items) string(i)]
fn rows(x: any) Row[]^ => [row(1), x]
fn labels(x: any) string[]^ => ["left", x, "right"]
fn empty_rows() Row[] => []
fn empty_words() string[] => []
fn counted_words(xs: string[1]) int => len(xs)
fn check_count() bool => counted_words([]) is error

// an empty sequence alone does not prove a typed pointer lane here.
type Nonempty = string that len(~) > 0
fn empty_fallback() int^ {
    let generic: array = []
    let nullable: string?[] = []
    let refined: Nonempty[] = []
    len(generic) + len(nullable) + len(refined)
}

// D2.5.3: only proven integer items can use the spare-capacity store.
pn append(var out: int[], item: any) {
    out.push(item)^
    return null
}

fn dispatch(x: any) int^ {
    if (x.kind == "one") 1
    else if (x.kind == "two" or x.kind == "second") 2
    else if (x.kind == "three") 3
    else if (x.kind == "bad") { raise error(x.kind) }
    else 0
}

// S12.1.1v5: the second bound can use the first result only on identical input.
fn measure(x: Row?) int^ {
    if (x == null) 0
    else if (x.n < 0) { raise error("negative") }
    else if (x.n == 0) 0
    else 1 + measure(row(x.n - 1))
}
fn within(x: Row?, limit: int) bool^ => measure(x) <= limit
fn check(x: Row?, y: Row?) bool^ => 4 >= measure(x) and within(y, 3)

// The caller keeps the initial value. A sibling argument still sees the old one.
type Pair = {a: int, b: int}
fn roll(pair: Pair, n: int) int^ {
    if (n < 0) { raise error("invalid count") }
    else if (n == 0) pair.a
    else roll({a: pair.b, b: pair.a + pair.b}, n - 1)
}
fn lag(pair: Pair, n: int, prior: int) int^ {
    if (n < 0) { raise error("invalid count") }
    else if (n == 0) prior
    else lag({a: pair.b, b: pair.a + pair.b}, n - 1, pair.a)
}

// a second back edge can leave a sibling pointing at a previous iteration.
fn remember(pair: Pair, n: int, saved: Pair) int^ {
    if (n < 0) fail_number(n)
    else if (n == 0) saved.a
    else if (n == 2) remember(pair, n - 1, pair)
    else remember({a: pair.a + 1, b: pair.b}, n - 1, saved)
}

// D8.3.3: the closing edge follows several leaves in source order.
fn sample(pair: Pair, n: int) int^ {
    if (n == 0) roll(pair, 10)
    else if (n == 1) lag(pair, 10, 0)
    else if (n == 2) remember(pair, 5, pair)
    else cycle_back(pair, n - 3)
}
fn cycle_back(pair: Pair, n: int) int^ => sample(pair, n)

pn main() {
    let caught = fail_number(41) ^ { ^ }
    let wrapped = nested() ^ { ^ }
    let later = fail_number(42) ^ { ^.message }
    print([caught.message, wrapped.message, wrapped.source.message, later]); print("\n")
    let good = rows(row(2))^
    let bad = rows({n: "no"}) is error
    let words = labels("mid")^
    print([good[0].n, good[1].n, bad, words, labels(3) is error, names([1, 2])]); print("\n")
    var out: int[] = []
    for i in 1 to 9 { append(out, i)^ }
    let before = out
    append(out, 10)^
    let rejected = append(out, "11") is error
    print([len(before), len(out), out[9], rejected]); print("\n")
    append(out, (11, 12))^
    let wide = append(out, 9007199254740992i64) is error
    print([len(out), out[10], out[11], wide, labels(("a", "b")), labels(null) is error]); print("\n")
    let second = parse("{\"kind\":\"second\"}", 'json')^
    let third = parse("{\"kind\":\"three\"}", 'json')^
    print([dispatch(second), dispatch(third), dispatch({}), dispatch(null),
        dispatch({kind: "bad"}) is error]); print("\n")
    let x = row(2)
    print([check(x, x), check(x, row(4)), check(row(5), row(-1)), check(x, row(-1)) is error]); print("\n")
    let original: Pair = {a: 1, b: 1}
    print([sample(original, 3), sample(original, 4), roll(original, -1) is error, original.a, original.b]); print("\n")
    print([sample(original, 5), len(empty_rows()), len(empty_words()), check_count(), empty_fallback()]); print("\n")
    print([parse("0", 'json'), parse("91", "json"), parse("9007199254740991", 'json'),
        parse("9007199254740992", 'json') is i64, parse("01", 'json') is error,
        parse("12x", 'json') is error, parse("-0", 'json') is float, parse("1.25", 'json'),
        parse("2e3", 'json'), parse(" 12 ", 'json'), parse("12", {type: "json"})]); print("\n")
}
