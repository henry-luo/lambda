function* count(start = 0) {
    for (let n = start; n < start + 8; ++n) yield n;
}
function work() {
    let sum = 0;
    for (let i = 0; i < 2000; ++i) {
        for (const n of count(i)) sum += n;
    }
    return sum;
}
work()
