// S9.1.3v4: the admitted scalar reads the same owner, even the same leaf.
pn set_slot(var slots, index: int, value: int) {
    slots[index] = value
}

pn main() {
    var box = {slots: [1, 2, 3], source: [4, 5, 6]}
    var i = 0
    while (i < 3) {
        set_slot(box.slots, i, box.source[i])^
        i = i + 1
    }
    set_slot(box.slots, 0, box.slots[2])^
    print(box.slots)
}
