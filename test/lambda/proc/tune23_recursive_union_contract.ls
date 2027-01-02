type Node = {kind: string, value: int} |
    {kind: string, child: Node, ready: bool} |
    {kind: string, children: Node[]}

type Tree = {items: int[]} | {child: Tree}
type Overlap = {value: string} | {value: int}

fn tree(depth: int) Tree {
    if (depth == 0) {
        var leaf = {items: [7, 8]}
        return leaf
    }
    var branch = {child: tree(depth - 1)}
    return branch
}

fn overlap(x) Overlap {
    let candidate = {value: x}
    return candidate
}

fn checked(x) Tree^ {
    let candidate = {items: x}
    return candidate
}

pn change(var record) int^ {
    record.items[0] = 42
    return 1
}

pn main() {
    let valid = {kind: "branch", child: {kind: "leaf", value: 7}, ready: true}
    let invalid = {kind: "branch", child: {bogus: true}, ready: true}
    let valid_list = {kind: "list", children: [valid]}
    let invalid_list = {kind: "list", children: [invalid]}
    let admitted: Node = valid
    print([valid is Node, invalid is Node, valid_list is Node,
        invalid_list is Node, admitted.child.value, admitted.ready])
    print("\n")
    let nested = tree(2)
    print([nested is Tree, nested.child.child.items[1], overlap(3).value, overlap("x").value])
    print("\n")
    // S9.1.2: detaching a returned field cannot change the next invocation.
    var first = tree(0)
    let saved = first
    change(first)^
    var rejected = false
    checked(["bad"]) ^ { rejected = true }
    print([first.items[0], saved.items[0], tree(0).items[0], rejected])
}
