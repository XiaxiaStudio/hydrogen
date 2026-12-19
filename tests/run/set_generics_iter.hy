struct Wrapper {
    item: Set<Int>,
}

fn singleton<T>(v: T) -> Set<T> {
    var s: Set<T> = Set::new()
    s.insert(v)
    s
}

fn set_len<T>(s: Set<T>) -> Int {
    s.len()
}

fn main() {
    let si = singleton(42)
    let ss = singleton("hi")
    println("{} {} {}", si, ss, set_len(si))
    var holder = Wrapper { item: Set { 1, 2 } }
    let h2 = holder
    holder.item.insert(3)
    println("holder {} h2 {}", holder.item, h2.item)
    // Closures capture sets by value; a set parameter works in a closure.
    var base: Set<Int> = Set { 1, 2, 3 }
    let captured = || base.len()
    base.insert(4)
    println("capture {} {}", captured(), base)
    let member = |s: Set<Int>| s.contains(2)
    println("closure {} {}", member(base), member(Set { 9 }))
    // Iterator adapters over Set.iter() keep insertion order.
    let doubled = Set { 5, 1, 3 }.iter().map(|x| x * 2).collect()
    println("{}", doubled)
    let evens = Set { 1, 2, 3, 4, 5, 6 }.iter().filter(|x| x % 2 == 0).collect()
    println("{}", evens)
    println("{}", Set { 7, 8, 9 }.iter().count())
    // Equality is order-independent and ignores duplicates.
    let a: Set<String> = Set { "x", "y", "z" }
    let b: Set<String> = Set { "z", "x", "y", "x", "z" }
    println("{} {} {}", a == b, a.values(), b.values())
    // Nested sets: equality, cloning and formatting are structural.
    var nested: Set<Set<Int>> = Set {}
    nested.insert(Set { 1, 2 })
    nested.insert(Set { 3 })
    nested.insert(Set { 2, 1 })
    println("nested {} {}", nested, nested.len())
}
