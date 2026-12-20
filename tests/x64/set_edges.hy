// Set<T> edge cases: Float/NaN, String, struct, nested Set, bool/Option
// elements, insertion order, iterator adapters and snapshots, formatting.
struct Point {
    x: Int,
    y: Int,
}

fn sorted_ints(s: Set<Int>) -> Array<Int> {
    var vals = s.values()
    vals.sort()
    vals
}

fn main() {
    // Float elements: ordered equality (+0.0 == -0.0, NaN != NaN).
    var fs: Set<Float> = Set::new::<Float>()
    println("{} {} {} {}", fs.insert(0.0), fs.insert(-0.0), fs.contains(0.0), fs.len())
    let nan = 0.0 / 0.0
    println("{} {} {}", fs.insert(nan), fs.contains(nan), fs.len())
    println("{} {} {}", fs.insert(nan), fs.contains(nan), fs.len())
    fs.insert(1.5)
    println("{} {} {} {}", fs, fs.len(), fs.contains(-0.0), fs.contains(1.5))

    // String set: formatting, order-independent equality and clone independence.
    let names = Set { "delta", "alpha", "beta", "alpha" }
    var copy = names
    copy.insert("gamma")
    copy.remove("alpha")
    println("{} {} {} {}", names, copy, names == Set { "alpha", "beta", "delta" }, names == copy)
    var sv = names.values()
    sv.sort()
    println("{} {}", sv, names)

    // Struct elements: structural equality and deep-cloned storage.
    var pts: Set<Point> = Set {}
    var p = Point { x: 1, y: 2 }
    println("{} {} {}", pts.insert(p), pts.insert(Point { x: 1, y: 2 }), pts.len())
    p.x = 50
    println("{} {} {}", pts.contains(Point { x: 1, y: 2 }), pts.contains(Point { x: 50, y: 2 }), pts)

    // Nested sets: structural equality, cloning and formatting.
    var nested: Set<Set<Int>> = Set {}
    nested.insert(Set { 3, 1 })
    nested.insert(Set { 1, 3 })
    nested.insert(Set { 2 })
    println("{} {} {}", nested, nested.len(), nested.contains(Set { 3, 1 }))
    let nested_copy = nested
    nested.remove(Set { 2 })
    println("{} {} {}", nested, nested_copy, nested == nested_copy)

    // Bool and Option elements.
    var bs = Set { true, false }
    println("{} {} {} {}", bs, bs.len(), bs.contains(true), bs.contains(false))
    var opts: Set<Option<Int>> = Set { Option::None, Option::Some(1), Option::None }
    println("{} {} {}", opts, opts.len(), opts.contains(Option::Some(1)))

    // Insertion order is preserved across removes/reinserts.
    var ord: Set<Int> = Set { 5, 1, 4, 2, 3 }
    ord.remove(4)
    ord.remove(5)
    ord.insert(5)
    println("{} {}", ord, ord.values())

    // Iterator adapters over Set::iter() keep insertion order.
    let nums = Set { 4, 1, 3, 2 }
    println("{}", nums.iter().map(|x| x * 3).collect())
    println("{}", nums.iter().filter(|x| x % 2 == 0).collect())
    println("{} {}", nums.iter().count(), nums.iter().rev().collect())
    println("{} {} {}", nums.iter().reduce(0, |acc, x| acc + x), nums.iter().any(|x| x == 3), nums.iter().all(|x| x > 0))

    // Iterator snapshots are independent of later set mutations.
    var src = Set { 1, 2, 3 }
    let it = src.iter()
    src.insert(4)
    src.remove(1)
    println("{} {}", it.collect(), src)

    // for over values(); empty set; len(set) builtin; values sorting.
    var sum = 0
    for v in nums.values() {
        sum += v
    }
    let empty: Set<String> = Set {}
    println("{} {} {} {} {}", sum, empty, empty.is_empty(), len(nums), sorted_ints(Set { 9, 2, 7 }))

    // Set values in arrays/maps (cloned on storage).
    let sets = [Set { 1, 2 }, Set { 2, 1 }, Set { 3 }]
    println("{} {}", sets, sets[0] == sets[1])
    var m: Map<String, Set<Int>> = Map { "a": Set { 1 } }
    m.insert("b", Set { 2, 3 })
    m["a"].insert(9)
    println("{} {} {}", m, m["a"].contains(9), m["b"].len())
}
