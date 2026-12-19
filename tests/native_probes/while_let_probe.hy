// Probe: `while let` semantics — re-evaluates the scrutinee each iteration,
// bindings scoped to the body, break/continue/return, nested loops.
enum Step {
    More(Int),
    Done,
}

fn upto(i: Int, limit: Int) -> Option<Int> {
    if i < limit {
        Option::Some(i)
    } else {
        Option::None
    }
}

fn get_cell(row: Array<Option<Int>>, i: Int) -> Option<Int> {
    if i < row.len() {
        row[i]
    } else {
        Option::None
    }
}

fn first_at_least(xs: Array<Option<Int>>, limit: Int) -> Int {
    var i = 0
    while let Option::Some(v) = get_cell(xs, i) {
        if v >= limit {
            return v
        }
        i += 1
    }
    0 - 1
}

fn main() {
    var sum = 0
    var i = 0
    while let Option::Some(v) = upto(i, 4) {
        sum += v
        i += 1
    }
    println("sum={} i={}", sum, i)

    // Scrutinee is re-evaluated after continue / at loop exit.
    var k = 0
    var odd_sum = 0
    while let Option::Some(v) = upto(k, 8) {
        k += 1
        if v % 2 == 0 {
            continue
        }
        if v > 5 {
            break
        }
        odd_sum += v
    }
    println("k={} odd_sum={}", k, odd_sum)

    // Enum payload driver with state updated in the body.
    var cur: Step = Step::More(1)
    var steps = 0
    while let Step::More(v) = cur {
        steps += v
        if v >= 3 {
            cur = Step::Done
        } else {
            cur = Step::More(v + 1)
        }
    }
    println("steps={}", steps)

    // Nested while let.
    let rows: Array<Option<Array<Option<Int>>>> = [
        Option::Some( [Option::Some(1), Option::Some(2)]),
        Option::Some( [Option::Some(3)]),
        Option::None,
        Option::Some( [Option::Some(9)]),
    ]
    var ri = 0
    var total = 0
    while let Option::Some(row) = get_row(rows, ri) {
        var ci = 0
        while let Option::Some(cell) = get_cell(row, ci) {
            total += cell
            ci += 1
        }
        ri += 1
    }
    println("ri={} total={}", ri, total)

    // break in while let targets the loop, not an enclosing for loop.
    var outer = 0
    for n in 0..3 {
        var j = 0
        while let Option::Some(v) = upto(j, n + 1) {
            if v == 1 {
                break
            }
            outer += v
            j += 1
        }
    }
    println("outer={}", outer)

    let xs: Array<Option<Int>> = [Option::Some(0), Option::Some(4), Option::Some(9)]
    println("first={}", first_at_least(xs, 3))
    println("first_none={}", first_at_least( [Option::None], 0))

    // Irrefutable binding in while let with break.
    var m = 0
    while let x = 2 {
        m += x
        if m >= 6 {
            break
        }
    }
    println("m={}", m)
}

fn get_row(rows: Array<Option<Array<Option<Int>>>>, i: Int) -> Option<Array<Option<Int>>> {
    if i < rows.len() {
        rows[i]
    } else {
        Option::None
    }
}
