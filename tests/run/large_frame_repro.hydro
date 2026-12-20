// Large-frame mixed for-loop regression: many locals push operands past the
// 256-byte LDUR range; ldLocal used to clobber a live X16 operand.
// for loops over arrays and strings (ARM64 semantics).
enum Color {
    Red,
    Green,
    Blue,
}

struct Item {
    name: String,
    tags: Array<String>,
}

fn make_array(tag: Int) -> Array<Int> {
    println("make_array {}", tag)
    [tag, tag + 1]
}

fn main() {
    // Array of Int, empty array, break/continue.
    var tags = 0
    for x in [1, 2, 3] {
        tags += x
    }
    println("sum={}", tags)
    let empty: Array<Int> = []
    for x in empty {
        println("never {}", x)
    }
    var acc = 0
    for x in [1, 2, 3, 4, 5] {
        if x == 2 { continue }
        if x == 5 { break }
        acc += x
    }
    println("acc={}", acc)

    // Array of String and array of Float.
    var lens = 0
    for w in ["a", "bb", "ccc"] {
        lens += w.len()
    }
    println("lens={}", lens)
    var fsum = 0.0
    for f in [1.5, 2.25, 3.25] {
        fsum += f
    }
    println("fsum_ok={}", fsum == 7.0)

    // Array of enums and nested aggregates (value semantics: the element
    // variable is a read-only view and every owning transfer deep-clones).
    let cs = [Color::Red, Color::Green, Color::Blue]
    var names = ""
    for c in cs {
        let n = match c {
            Color::Red => "R",
            Color::Green => "G",
            Color::Blue => "B",
        }
        names = names + n
    }
    println("names={}", names)
    let items = [
        Item { name: "one", tags: ["x"] },
        Item { name: "two", tags: ["y", "z"] },
    ]
    for it in items {
        var copy = it
        copy.tags.push("t")
        println("{} {} {}", it.name, it.tags.len(), copy.tags.len())
    }
    let nested = [ [1, 2], [3, 4]]
    var total = 0
    for row in nested {
        var copy = row
        copy.push(9)
        total += copy.len() + row.len()
    }
    println("total={} nested0={}", total, nested[0].len())

    // Nested loops, loop-variable shadowing, break/continue inside the inner loop.
    var grid = 0
    for i in [1, 2, 3] {
        for j in [10, 20] {
            if j == 20 { continue }
            if i == 3 { break }
            grid += i * j
        }
    }
    println("grid={}", grid)
    var shadow = ""
    for x in [1, 2] {
        for x in [3, 4, 5] {
            if x == 4 { continue }
            if x == 5 { break }
            shadow = shadow + str(x)
        }
    }
    println("shadow={}", shadow)
}
