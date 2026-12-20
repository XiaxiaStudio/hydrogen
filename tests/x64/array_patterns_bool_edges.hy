// Array<Bool> pattern edge cases: literal element patterns, bindings/rest
// snapshots, nested Bool arrays, guards, if let / while let and generics.
fn bool_kind(xs: Array<Bool>) -> String {
    match xs {
        [] => "empty",
        [true] => "t",
        [false] => "f",
        [true, true] => "tt",
        [true, false] => "tf",
        [false, true] => "ft",
        [false, false] => "ff",
        [true,..rest] => format("t+{}", rest.len()),
        [false,..rest] => format("f+{}", rest.len()),
    }
}

fn first_or<T>(xs: Array<T>, fallback: T) -> T {
    match xs {
        [x,..rest] => x,
        [] => fallback,
    }
}

fn tail_len<T>(xs: Array<T>) -> Int {
    if let [_,..rest] = xs {
        rest.len()
    } else {
            -1
    }
}

fn main() {
    println("{} {} {} {}", bool_kind( []), bool_kind( [true]), bool_kind( [false]), bool_kind( [true, true]))
    println("{} {} {} {}", bool_kind( [true, false]), bool_kind( [false, true]), bool_kind( [false, false]), bool_kind( [true, true, false]))
    println("{} {}", bool_kind( [false, true, false, true]), bool_kind( [true, false, true, false, true]))
    // Bool bindings and rest slices.
    let bits = [true, false, true, true, false]
    println("{}", match bits {
            [a, b,..mid, z] => format("{} {} {} {} {}", a, b, mid, z, mid.len()),
            _ => "no",
        })
    // Nested Bool arrays with rest and literal elements.
    let grid = [ [true, false], [false, true, true], []]
    println("{}", match grid {
            [ [true,..a], [false,..b], []] => format("{} {} {}", a, b, a.len() + b.len()),
            _ => "no",
        })
    // Guarded pattern over Bool values and rest length.
    println("{}", match [true, false, false] {
            [true,..rest] if rest.len() == 2 && !rest[0] => format("guard {}", rest),
            _ => "miss",
        })
    // if let / while let on Bool arrays.
    let rows = [ [true, false], [true], []]
    var i = 0
    while let [true,..rest] = rows[i] {
        println("row {} {} {}", i, rest.len(), rest)
        i += 1
    }
    if let [first, second,..rest] = bits {
        println("iflet {} {} {} {}", first, second, rest, rest.len())
    }
    // Deep-clone independence of nested Bool element bindings and rest.
    var bool_rows = [ [true, false], [false]]
    let row_snap = match bool_rows {
        [first,..rest] => {
            bool_rows[0][1] = true
            format("{} {} {}", first, rest, bool_rows[0])
        }
        _ => "no",
    }
    println("{}", row_snap)
    var mrows = [ [true, false], [false]]
    let summary = match mrows {
        [first,..rest] => {
            mrows[0][0] = false
            format("{} {} {}", first, rest, mrows[0])
        }
        _ => "no",
    }
    println("{}", summary)
    println("{}", mrows)
    // Generic functions instantiated with Bool arrays.
    let empty_bool: Array<Bool> = []
    println("{} {} {} {} {}", first_or(bits, false), first_or(empty_bool, true), tail_len(bits), tail_len(empty_bool), tail_len( [true]))
    // filled_array Bool plus patterns; reversed/collect round-trip.
    let filled = filled_array(true, 4)
    println("{} {}", match filled {
            [true, true,..rest] => rest.len(),
            _ => -1,
        }, match filled {
            [..all] => all.len(),
        })
    var sorted = bits
    println("{} {}", sorted.len(), sorted.contains(true))
}
