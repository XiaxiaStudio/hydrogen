fn bool_lengths(xs: Array<Bool>) -> Int {
    // Exhaustive without a wildcard: every length is covered (fixed lengths
    // 0..=3 plus a rest pattern for all lengths >= 4) and the fixed length-2
    // patterns cover all Bool pairs.
    match xs {
        [] => 0,
        [_] => 1,
        [true, true] => 2,
        [true, false] => 3,
        [false, true] => 4,
        [false, false] => 5,
        [_, _, _] => 6,
        [_, _, _,..] => 7,
    }
}

fn classify_small(xs: Array<Int>) -> Int {
    match xs {
        [] => 0,
        [0,..rest] => 10 + rest.len(),
        [1..=9,..rest] => 20 + rest.len(),
        [_,..rest] => 30 + rest.len(),
    }
}

fn main() {
    println("{}", bool_lengths( []))
    println("{}", bool_lengths( [true]))
    println("{}", bool_lengths( [true, true]))
    println("{}", bool_lengths( [true, false]))
    println("{}", bool_lengths( [false, true]))
    println("{}", bool_lengths( [false, false]))
    println("{}", bool_lengths( [true, true, false]))
    println("{}", bool_lengths( [false, false, false, true]))
    println("{}", classify_small( []))
    println("{}", classify_small( [0, 5]))
    println("{}", classify_small( [4, 5, 6]))
    println("{}", classify_small( [42, 1]))
}
