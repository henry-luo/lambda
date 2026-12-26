function accumulate(n) {
    let value = 0;
    function advance(step) {
        value += step;
        return value;
    }
    let sum = 0;
    for (let i = 0; i < n; ++i) sum += advance(i & 1);
    return sum;
}
accumulate(200000)
