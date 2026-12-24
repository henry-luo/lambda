// The busy worker for thread_worker_close: it computes for `ms`
// milliseconds, so the window closes while its call is still running.
pub pn spin(ms) {
    let until = clock() + ms / 1000.0
    var n = 0
    while (clock() < until) { n = n + 1 }
    return n
}
