fn classify(o: Option<Int>) -> Int {
    let x = match o {
        Option::Some(v) => v,
        Option::None => { return -1 },
    }
    x * 2
}

fn find(arr: Array<Int>, target: Int) -> Int {
    for i in 0..arr.len() {
        if arr[i] == target {
            return i
        }
    }
        -1
}

fn loop_if() -> Int {
    var i = 0
    loop {
        i += 1
        if i == 5 { return i }
    }
}

fn break_expr() -> Int {
    var i = 0
    while true {
        let x = if i >= 3 { break } else { i }
        i += 1
    }
    i
}

fn continue_expr() -> Int {
    var sum = 0
    for i in 0..6 {
        let x = if i % 2 == 0 { continue } else { i }
        sum += x
    }
    sum
}

fn try_loop(arr: Array<Option<Int>>) -> Option<Int> {
    var total = 0
    for o in arr {
        let v = o?
        total += v
    }
    Option::Some(total)
}

fn match_stmt(x: Int) -> Int {
    var y = 0
    match x {
        0 => { y = 10 },
        1 => { y = 20 },
        _ => { y = 30 },
    }
    y
}

fn main() -> Int {
    println("{} {} {}", classify(Option::Some(4)), classify(Option::None), find( [5, 7, 9], 9))
    println("{} {} {}", find( [1, 2], 3), loop_if(), break_expr())
    println("{} {} {}", continue_expr(), try_loop( [Option::Some(1), Option::Some(2), Option::Some(3)]), try_loop( [Option::Some(1), Option::None]))
    println("{} {} {}", match_stmt(0), match_stmt(1), match_stmt(5))
    0
}
