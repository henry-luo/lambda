// S4.1.2, D4.3.1. Later writes observe earlier updates in the same iteration.
fn twice(x: int, y: int) int {
    var a: int = x
    while (a >= y) {
        a = a - y
        a = a - y
    }
    return a
}
fn change(x: int, y: int) int {
    var a: int = x
    var b: int = y
    while (a >= b) {
        a = a - b
        b = b + 1
    }
    return a
}
fn sum_after_step() int {
    var i: int = 0
    var s: int = 0
    while (i < 4) {
        i = i + 1
        s = s + i
    }
    return s
}
fn measured(x, step, initial) {
    var a = x
    var q = initial
    while (a >= step) {
        q = q + 2
        a = a - step
    }
    return [a, q]
}
pn main() {
    print([twice(10, 3), change(10, 3), sum_after_step()]); print("\n")
    print([measured(13, 4, 1), measured(-2, 0, 3), measured(1, 3, 0)]); print("\n")
    print([measured(7.5, 2, 1), measured(2, 1, 9007199254740990)]); print("\n")
    print([measured(10, int(inf), 1), measured(6, 2, int(nan)), measured(-3, -1, 0)]); print("\n")
}
