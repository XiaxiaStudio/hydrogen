// Set<T> iterator/snapshot and generic-helper edge cases: adapters over
// strings/structs, into_iter snapshots, clone/equality semantics.
struct Tag {
    name: String,
    n: Int,
}

fn build<T>(items: Array<T>) -> Set<T> {
    var s: Set<T> = Set::new()
    for x in items {
        s.insert(x);
    }
    s
}

fn member<T>(s: Set<T>, v: T) -> Bool {
    s.contains(v)
}

fn main() {
    // Arrays and maps as elements.
    var arrays = Set { [1, 2], [3], [1, 2] }
    println("{} {} {}", arrays, arrays.len(), arrays.contains( [1, 2]))
    var maps = Set { Map { "a": 1 }, Map { "a": 1 }, Map { "b": 2 } }
    println("{} {}", maps, maps.len())
    // Strings, floats and structs through generic helpers.
    let strs = build( ["x", "y", "x"])
    let tags = build( [Tag { name: "a", n: 1 }, Tag { name: "b", n: 2 }, Tag { name: "a", n: 1 }])
    println("{} {} {}", strs, tags, member(tags, Tag { name: "b", n: 2 }))
    let f1 = build( [1.5, 2.5, 1.5])
    let f2 = build( [2.5, 1.5])
    println("{} {} {}", f1, f1 == f2, member(f2, 2.5))
    // Equality ignores order and duplicates; remove then reinsert changes order.
    let s1 = build( [1, 2, 3])
    var s2 = build( [3, 2, 1, 1])
    println("{} {}", s1 == s2, s1.values() == s2.values())
    s2.remove(3)
    s2.insert(3)
    println("{} {} {}", s2, s1 == s2, s2.values())
    // into_iter/iter snapshots and adapters over strings/structs.
    let words = Set { "bb", "a", "ccc" }
    println("{}", words.into_iter().map(|w| w.len()).collect())
    println("{}", words.iter().filter(|w| w.len() >= 2).collect())
    let tag_iter = tags.into_iter().map(|t| t.n * 10).collect()
    println("{}", tag_iter)
    var mutable = Set { 10, 20, 30 }
    let snap_iter = mutable.into_iter()
    let snap_values = mutable.values()
    mutable.insert(40)
    mutable.remove(10)
    println("{} {} {}", snap_iter.collect(), snap_values, mutable)
    // Remove-missing, duplicate insert, clear and empty edge results.
    var e: Set<Int> = Set::new::<Int>()
    let removed = e.remove(1)
    println("{} {} {}", removed, e.is_empty(), len(e))
    e.insert(5)
    let dup = e.insert(5)
    let added = e.insert(6)
    e.clear()
    println("{} {} {} {} {}", dup, added, e, e.len(), e.is_empty())
    // Nested iterator over sets of sets.
    var nset: Set<Set<Int>> = Set {}
    nset.insert(Set { 1, 2 })
    nset.insert(Set { 3 })
    let sizes = nset.iter().map(|inner| inner.len()).collect()
    println("{} {}", nset, sizes)
    // Set stored through Box/closures still uses value semantics.
    var boxed = Box::new(Set { 7, 8 })
    var bset = boxed.get()
    bset.insert(9);
    boxed.set(bset)
    println("{} {}", boxed.get(), boxed.get().len())
    let contains8 = |s: Set<Int>| s.contains(8)
    println("{} {}", contains8(Set { 8 }), contains8(Set { 7 }))
}
