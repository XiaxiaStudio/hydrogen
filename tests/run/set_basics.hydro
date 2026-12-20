struct Holder {
    values: Set<Int>,
}

fn make_set() -> Set<Int> {
    var s: Set<Int> = Set {}
    s.insert(7)
    s.insert(8)
    s
}

fn main() {
    var s: Set<Int> = Set {}
    println("{} {} {}", s, s.len(), s.is_empty())
    println("ins {} {} {}", s.insert(3), s.insert(1), s.insert(2))
    println("dup {} {} {}", s.insert(2), s.insert(1), s.len())
    println("{}", s)
    println("contains {} {} {}", s.contains(1), s.contains(9), s.is_empty())
    println("values {} {}", s.values(), s)
    let copy = s
    var s2 = copy
    s2.insert(4)
    s2.remove(1)
    println("s {} s2 {} copy {}", s, s2, copy)
    println("eq {} {} {}", s == Set { 3, 1, 2 }, s == Set { 1, 2 }, s != Set { 1, 2 })
    println("rm {} {} {} {}", s.remove(2), s.remove(2), s.remove(9), s)
    // Insertion order is kept across remove/insert.
    var ord: Set<Int> = Set { 10, 20, 30 }
    ord.remove(20)
    ord.insert(40)
    ord.insert(20)
    println("ord {} {}", ord, ord.values())
    var it = ord.iter()
    var out: Array<Int> = []
    while let Option::Some(v) = it.next() {
        out.push(v)
    }
    println("iter {}", out)
    let ordered = ord.into_iter().collect()
    println("collect {}", ordered)
    let empty: Set<Int> = Set::new()
    println("new {} {} {}", empty, empty.len(), empty.is_empty())
    let empty2 = Set::new::<Int>()
    println("new2 {} {}", empty2, empty == empty2)
    var c = Set { "a", "b", "c" }
    c.clear()
    println("clear {} {} {}", c, c.len(), c.is_empty())
    // Set as a struct field: assignment clones the set (value semantics).
    var holder = Holder { values: Set { 1, 2 } }
    let before = holder
    holder.values.insert(3)
    println("holder {} before {}", holder.values, before.values)
    println("returned {}", make_set())
}
