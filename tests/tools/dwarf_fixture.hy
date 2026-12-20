// Hydrogen DWARF self-test fixture (tests/tools/dwarf_selftest.py).
// The "@dwarf:" markers are located by the selftest; keep each marker on the
// same line as the statement it names. Keep this file small and deterministic.
fn add(a: Int, b: Int) -> Int {
    let s = a + b // @dwarf:add.body
    return s
}

fn classify(n: Int) -> Int {
    if n < 0 { // @dwarf:classify.if
        return -1 // @dwarf:classify.ret
    }
    var total = 0 // @dwarf:classify.init
    var i = 0
    while i < n { // @dwarf:classify.while
        total = total + i // @dwarf:classify.loop_body
        i = i + 1 // @dwarf:classify.loop_inc
    }
    total
}

fn main() {
    let x = add(2, 3) // @dwarf:main.call
    let y = classify(x) // @dwarf:main.classify
    println("dwarf fixture: {}", y) // @dwarf:main.print
}
