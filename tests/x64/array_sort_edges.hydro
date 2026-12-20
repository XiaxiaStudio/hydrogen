// Array.sort() semantics and edge cases, verified byte-for-byte against the
// ARM64 backend: Int/Float/String elements, empty/single/duplicate inputs,
// integer bounds, signed zero and NaN Float ordering, UTF-8 byte order,
// already-sorted/reverse-sorted/large arrays, value semantics (copies are
// independent), sorting through struct fields and Map values, and sorting
// arrays produced by the iterator protocol.
struct Bag { nums: Array<Int>, strs: Array<String>, fs: Array<Float> }

fn sort_copy(a: Array<Int>) -> Array<Int> {
    var b = a
    b.sort()
    b
}

fn print_reciprocals(a: Array<Float>) {
    var i = 0
    while i < a.len() {
        print("{} ", 1.0 / a[i])
        i = i + 1
    }
    println("")
}

fn main() {
    // empty / single / duplicates / negatives
    var e: Array<Int> = []
    e.sort()
    println("empty {} {}", e, e.len())
    var one = [42]
    one.sort()
    println("one {}", one)
    var dup = [3, 1, 2, 1, 3, 0 - 5, 10, 0 - 1, 2]
    dup.sort()
    println("dup {}", dup)

    // integer bounds and already/reverse-sorted input
    let max = 9223372036854775807
    let min = 0 - max - 1
    var bounds = [max, min, 0, 1, 0 - 1, max - 1, min + 1]
    bounds.sort()
    println("bounds {}", bounds)
    var sorted = [1, 2, 3, 4, 5, 6, 7, 8]
    sorted.sort()
    println("sorted {}", sorted)
    var rev = [8, 7, 6, 5, 4, 3, 2, 1]
    rev.sort()
    println("rev {}", rev)

    // Float ordering: negatives, fractions, huge values, NaN, signed zero
    var fs = [3.5, 0.0 - 0.0, 0.0, 1.25, 0.0 - 1.5, 1e300, 0.0 - 1e300, 2.5]
    fs.sort()
    println("floats {}", fs)
    print_reciprocals(fs)
    let nan = 0.0 / 0.0
    var g = [2.0, nan, 1.0, 3.0, nan, 0.5]
    g.sort()
    println("nan count {} values {}", g.len(), g)
    var nz = [0.0, 0.0 - 0.0, 0.0, 0.0 - 0.0, 1.0, 0.0 - 1.0]
    nz.sort()
    print_reciprocals(nz)

    // String ordering: byte order, empty string, prefixes, case, UTF-8
    var ss = ["b", "a", "", "aa", "a", "ab", "A", "z", "ba", "B"]
    ss.sort()
    println("strings {}", ss)
    var u = ["é", "e", "你", "a", "z"]
    u.sort()
    println("utf8 {}", u)
    var u2: Array<String> = []
    var chars = "sort-me".chars()
    var ci = 0
    while ci < chars.len() {
        u2.push(chars[ci])
        ci = ci + 1
    }
    u2.sort()
    println("chars {}", u2)

    // value semantics: sorting a copy leaves the original untouched
    let orig = [5, 4, 3, 2, 1]
    let sc = sort_copy(orig)
    println("copy {} orig {} same {}", sc, orig, orig == [5, 4, 3, 2, 1])
    var alias = orig
    alias.sort()
    println("alias {} orig {} eq {}", alias, orig, alias == orig)

    // generated 70-element array with duplicates (crosses insertion-sort
    // thresholds and exercises the radix/heap paths)
    var big: Array<Int> = []
    var i = 0
    while i < 70 {
        big.push( (i * 37) % 23 - 11)
        i = i + 1
    }
    big.sort()
    println("big {}", big)
    var i2 = 1
    var ok = true
    while i2 < big.len() {
        if big[i2 - 1] > big[i2] { ok = false }
        i2 = i2 + 1
    }
    println("big sorted {}", ok)

    // sort arrays inside struct fields and Map values (mutable place paths)
    var bag = Bag { nums: [3, 1, 2], strs: ["b", "a"], fs: [2.5, 0.5] }
    bag.nums.sort()
    bag.strs.sort()
    bag.fs.sort()
    println("bag {} {} {}", bag.nums, bag.strs, bag.fs)
    var m = Map { "k": [9, 3, 7, 1] }
    m["k"].sort()
    println("map {}", m["k"])
    var mstr = Map { "s": ["pear", "apple"] }
    mstr["s"].sort()
    println("mapstr {}", mstr["s"])

    // arrays produced by iterators / array operations sort identically
    var from_iter = [5, 1, 4, 2, 3].iter().filter(|x| x != 4).collect()
    from_iter.sort()
    println("from iter {}", from_iter)
    var from_map = Map { "a": 30, "b": 10, "c": 20 }.values_iter().collect()
    from_map.sort()
    println("from map {}", from_map)
    var from_str = "zyxabc".chars()
    from_str.sort()
    println("from chars {}", from_str)
    var ops = [1, 2, 3, 4]
    ops.push(0)
    ops.insert(2, 9)
    ops.remove(0)
    ops.sort()
    println("ops {} slice {}", ops, ops.slice(1, 3))
}
