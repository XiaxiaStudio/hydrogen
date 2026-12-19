// while let: loop while the scrutinee matches the pattern; bindings are
// scoped to the loop body. The scrutinee is re-evaluated on every iteration.
fn next(o: Option<Int>) -> Option<Int> {
    if let Option::Some(v) = o {
        if v > 0 { Option::Some(v - 1) } else { Option::None }
    } else {
        Option::None
    }
}

fn drain(o: Option<Int>) -> Int {
    var sum = 0
    var cur = o
    while let Option::Some(v) = cur {
        sum += v
        cur = next(cur)
    }
    sum
}

fn main() {
    println("drain={}", drain(Option::Some(4)))
    println("drain_none={}", drain(Option::None))

    // continue inside a while let body re-evaluates the scrutinee.
    var cur: Option<Int> = Option::Some(2)
    var seen = 0
    var acc = 0
    while let Option::Some(v) = cur {
        seen += 1
        if v == 2 {
            cur = next(cur)
            continue
        }
        acc += v
        cur = next(cur)
    }
    println("cont seen={} acc={} cur={}", seen, acc, cur)

    // break inside a while let body exits the loop immediately.
    var cur2: Option<Int> = Option::Some(5)
    var seen2 = 0
    var acc2 = 0
    while let Option::Some(v) = cur2 {
        seen2 += 1
        if v == 4 {
            break
        }
        acc2 += v
        cur2 = next(cur2)
    }
    println("brk seen={} acc={} cur={}", seen2, acc2, cur2)

    // Result scrutinee.
    var r: Result<Int, String> = Result::Ok(3)
    var total = 0
    while let Result::Ok(v) = r {
        total += v
        if v == 1 {
            r = Result::Err("done")
        } else {
            r = Result::Ok(v - 1)
        }
    }
    println("total={} r={}", total, r)

    // Literal pattern and or-pattern.
    var n = 5
    var steps = 0
    while let 1 | 2 | 3 | 4 | 5 = n {
        steps += 1
        n -= 1
    }
    println("steps={} n={}", steps, n)

    // Irrefutable binding terminates via break.
    var k = 0
    while let x = k {
        k += 1
        if x == 2 {
            break
        }
    }
    println("k={}", k)

    // Nested while let with shadowing.
    var outer: Option<Option<Int>> = Option::Some(Option::Some(2))
    var nested = 0
    while let Option::Some(inner) = outer {
        var cur2 = inner
        while let Option::Some(v) = cur2 {
            nested += v
            cur2 = next(cur2)
        }
        outer = Option::None
    }
    println("nested={}", nested)

    // The scrutinee's side effects run once per iteration.
    var evals = 0
    var limit = 2
    while let Option::Some(v) = take(limit) {
        evals += 1
        limit -= 1
        println("iter {} {}", evals, v)
    }
    println("evals={}", evals)
}

fn take(n: Int) -> Option<Int> {
    println("take {}", n)
    if n > 0 { Option::Some(n) } else { Option::None }
}
