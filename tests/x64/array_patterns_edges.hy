// Array-pattern edge cases: rest snapshots/deep clones, nested arrays,
// guards, if let / while let, generic functions, and enum payload patterns.
struct Item {
    id: Int,
    tags: Array<Int>,
}

enum Boxed {
    Pair(Array<Int>, Int),
    Empty,
}

fn first_rest<T>(xs: Array<T>) -> Int {
    match xs {
        [_,..rest] => rest.len(),
        [] => -1,
    }
}

fn middle_len<T>(xs: Array<T>) -> Int {
    match xs {
        [_,..mid, _] => mid.len(),
        _ => -1,
    }
}

fn main() {
    let nums = [1, 2, 3, 4, 5]
    println("{}", match nums {
            [a, b,..mid, y, z] => format("{} {} {} {} {} {}", a, b, mid, y, z, mid.len()),
            _ => "no",
        })
    println("{} {}", match nums {
            [..all] => all,
        }, match nums {
            [..] => "any",
        })
    println("{}", match [1] {
            [x,..rest] => format("{} {}", x, rest),
            _ => "no",
        })
    // Nested arrays with rest and bindings.
    let grid = [ [1, 2], [3, 4, 5], [6]]
    println("{}", match grid {
            [ [a, b], [c,..mid], [d]] => format("{} {} {} {} {}", a, b, c, mid, d),
            _ => "no",
        })
    // Generic functions over Array<T> with rest patterns.
    let no_ints: Array<Int> = []
    println("{} {} {}", first_rest( [1, 2, 3]), first_rest( ["a", "b"]), first_rest(no_ints))
    println("{} {} {}", middle_len( [1, 2, 3, 4]), middle_len( [1]), middle_len(no_ints))
    // if let / while let and guards with array patterns.
    let data = [ [10, 11], [20], []]
    var i = 0
    while let [head,..tail] = data[i] {
        println("loop {} {} {}", i, head, tail.len())
        i += 1
    }
    if let [x, y,..rest] = nums {
        println("iflet {} {} {}", x, y, rest)
    } else {
        println("iflet miss")
    }
    if let [a, b] = nums {
        println("unexpected")
    } else {
        println("iflet3 miss")
    }
    let g = match [3, 1, 4] {
        [x,..rest] if x + rest.len() == 5 => format("guard {} {}", x, rest),
        _ => "guard-miss",
    }
    println("{}", g)
    let g2 = match [3, 1, 4] {
        [x,..rest] if x == 9 => format("guard {} {}", x, rest),
        [_, y,..rest] => format("fallback {} {}", y, rest),
        _ => "no",
    }
    println("{}", g2)
    // Deep-clone independence: bindings and rest are snapshots.
    var items = [Item { id: 1, tags: [7, 8] }, Item { id: 2, tags: [9] }, Item { id: 3, tags: [] }]
    let snap = match items {
        [first,..rest] => {
            items[0].id = 99
            items[0].tags.push(100)
            format("{} {} {}", first, rest.len(), rest)
        }
        _ => "no",
    }
    println("{}", snap)
    println("{}", items)
    // Array pattern inside an enum payload pattern and Option.
    let bp = Boxed::Pair( [4, 5, 6], 9)
    println("{}", match bp {
            Boxed::Pair( [a,..rest], n) => format("{} {} {}", a, rest, n),
            Boxed::Pair( [], n) => format("empty {}", n),
            Boxed::Empty => "empty",
        })
    let opt = Option::Some( [11, 22])
    println("{}", match opt {
            Option::Some( [a, b]) => a + b,
            _ => 0,
        })
    // Pattern match result as an array expression, plus a guard using rest.
    let picked = match [ [1], [2, 3], [4, 5, 6]] {
        [_, [x,..more],..tail] if more.len() == 1 && tail.len() == 1 => [x, more.len(), tail.len()],
        _ => [-1],
    }
    println("{}", picked)
    // Nested rest captures the whole tail with nested arrays cloned.
    var nested = [ [1, 2], [3]]
    let all = match nested {
        [..all] => {
            nested[0].push(9)
            all
        }
    }
    println("{} {}", all, nested)
    // Or-patterns and range patterns combined with rest.
    println("{}", match [2, 4, 5] {
            [1 | 2, 3..=4, last] => last,
            _ => -1,
        })
    println("{}", match [9, 8, 7] {
            [a,.., z] if a == z => -1,
            [a,.., z] => a * 10 + z,
            _ => 0,
        })
}
