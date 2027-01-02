// S9.1.2, D5.4.4. A missing branch can be filled without changing snapshots.
pn blank() { return [null, null] }
pn put_cell(var root, i, j, value) {
    var rows = root.rows
    var row = rows[i]
    if ((row == null)^) { row = blank() }
    row[j] = value
    rows[i] = row
    root.rows = rows
}
pn interrupted(var root, input) {
    var row = root.row
    if ((row == null)^) { row = blank() }
    row[0] = 9
    // A failure here must leave the pending change private.
    if ((int(input) == 1)^) { row[1] = 8 }
    root.row = row
}
pn move_row(var root) {
    var key = 0
    var row = root[key]
    if ((row == null)^) { row = blank() }
    key = 1
    row[0] = 7
    root[key] = row
}
pn main() {
    var owner = {rows: blank()}
    put_cell(owner, 0, 0, 1)^
    let saved = owner
    put_cell(owner, 0, 1, 2)^
    put_cell(owner, 1, 1, 3)^
    let alias = owner.rows[0]
    put_cell(owner, 0, 1, 4)^
    print([saved.rows, owner.rows, alias]); print("\n")
    var pending = {row: [0, 0]}
    let failed = interrupted(pending, "bad")
    print([failed is error, pending.row]); print("\n")
    var rows = [[1, 2], [3, 4]]
    move_row(rows)^
    print(rows); print("\n")
}
