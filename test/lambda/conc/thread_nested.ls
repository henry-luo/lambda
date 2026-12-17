import .conc_worker_mod

// Concurrent instances of the same module can borrow the same compiled
// image. Their task state, validators, timers and cleanup are independent.
pn pair(i) {
    let a = start(imported_worker, [i], {mode: 'thread'})^
    let b = start(imported_worker, [i + 1], {mode: 'thread'})^
    return wait(a)^ + wait(b)^
}

pn main() {
    var total = 0
    for (i in 1 to 4) {
        let left = start(pair, [i], {mode: 'thread'})^
        let right = start(pair, [i + 1], {mode: 'thread'})^
        total = total + wait(left)^ + wait(right)^
    }
    print(total)
}
