function work(n) {
    let sum = 0, i = 0;
    while (i < n) sum += i++;
    do {
        if (--i & 1) continue;
        sum -= i;
    } while (i);
    for (let j = 0; j < n; ++j) sum += j * 0.25;
    return sum;
}
work(500000)
