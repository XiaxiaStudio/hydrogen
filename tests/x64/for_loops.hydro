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

fn array_int_loops() {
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
}

fn array_mixed_loops() {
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
}

fn array_aggregate_loops() {
    // Value semantics: the element variable is a read-only view and every
    // owning transfer deep-clones.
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
}

fn nested_loops() {
    var grid = 0
    for i in [1, 2, 3] {
        for j in [10, 20] {
            if j == 20 { continue }
            if i == 3 { break }
            grid += i * j
        }
    }
    println("grid={}", grid)
    // Loop-variable shadowing and break/continue in the inner loop.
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

fn make_array(tag: Int) -> Array<Int> {
    println("make_array {}", tag)
    [tag, tag + 1]
}

fn iterable_eval_once() {
    // Array expression evaluated exactly once; struct field as iterable.
    for v in make_array(7) {
        println("v={}", v)
    }
    let box = Item { name: "box", tags: ["p", "q"] }
    var tag_sum = 0
    for t in box.tags {
        tag_sum += t.len()
    }
    println("tag_sum={}", tag_sum)
}

fn string_loops() {
    // String iteration yields one 1-byte String per UTF-8 byte.
    var out = ""
    for c in "abc" {
        out = out + c + "."
    }
    println("out={}", out)
    var bytes = 0
    var rebuilt = ""
    for b in "héllo" {
        bytes += 1
        rebuilt = rebuilt + b
    }
    println("bytes={} eq={} len={}", bytes, rebuilt == "héllo", rebuilt.len())
    let empty_str = ""
    for c in empty_str {
        println("never {}", c)
    }
    var one = 0
    for c in "z" {
        one = one + c.len()
    }
    println("one={}", one)
    var filtered = ""
    for c in "abcdef" {
        if c == "b" { continue }
        if c == "e" { break }
        filtered = filtered + c
    }
    println("filtered={}", filtered)
}

fn main() {
    array_int_loops()
    array_mixed_loops()
    array_aggregate_loops()
    nested_loops()
    iterable_eval_once()
    string_loops()
}
