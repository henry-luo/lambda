// D6.3.1–4: replaced open-map Items keep safepoint-current roots on self edges.
fn walk(n: int, s) => if (n <= 0) s else walk(n - 1, {value: s.value + 1, previous: s.value})
fn rotate(n: int, a, b) => if (n <= 0) [a.value, b.value] else rotate(n - 1, b, {value: a.value + 1})
let original = {value: 0, previous: -1};
[walk(200, original), original, rotate(201, {value: 0}, {value: 10})]
