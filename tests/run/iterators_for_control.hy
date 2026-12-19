// for-loop over iterator values: break/continue/return/?, snapshots, nesting.
fn first_above(it: Iterator<Int>, limit: Int) -> Option<Int> {
    for x in it {
        if x > limit { return Option::Some(x) }
    }
    Option::None
}

fn sum_nonzero(it: Iterator<Int>) -> Option<Int> {
    var total = 0
    for x in it {
        if x == 0 { continue }
        let v = Option::Some(x)?
        total = total + v
    }
    Option::Some(total)
}

fn count_all(it: Iterator<Int>) -> Int {
    var n = 0
    for x in it {
        n = n + x
    }
    n
}

fn main() {
    var sum = 0
    for x in (0..10).iter() {
        if x == 2 { continue }
        if x == 6 { break }
        sum = sum + x
    }
    println("sum {}", sum)
    println("first {}", first_above( [1, 5, 9].iter(), 4).unwrap())
    println("first none {}", first_above( [1, 2].iter(), 4).is_none())
    println("sum_nonzero {}", sum_nonzero( [1, 0, 2, 3].iter()).unwrap())
    println("count_all {}", count_all( (0..5).iter().map(|x| x * 2)))

    // for over a variable iterator leaves it unexhausted (snapshot copy)
    var it = (0..3).iter()
    var total = 0
    for x in it { total = total + x }
    println("for {} next {}", total, it.next().unwrap())

    // snapshot: mutating the source array inside the loop does not affect it
    var arr = [1, 2, 3]
    var acc = 0
    for x in arr.iter() {
        arr.push(x * 10)
        acc = acc + x
    }
    println("acc {} arr {}", acc, arr)

    // nested loops over iterators
    var nested = 0
    for i in (0..3).iter() {
        for j in [1, 2].iter() {
            if j == 2 { continue }
            for k in (0..2).iter() {
                nested = nested + i * 100 + j * 10 + k
            }
        }
    }
    println("nested {}", nested)

    // for over Map / String iterators
    let m = Map { "a": 1, "b": 2 }
    var msum = 0
    for p in m.iter() {
        msum = msum + p.second
    }
    println("map sum {}", msum)
    var keys = ""
    for k in m.keys_iter() {
        keys = keys + k
    }
    if keys == "ab" || keys == "ba" { println("keys ok") } else { println("keys bad") }
    var joined = ""
    for c in "hi".iter() {
        joined = joined + c + "."
    }
    println("chars {}", joined)

    // break out of a lazy adapter chain stops pulling from the source
    let ch: Channel<Int> = channel()
    var last = -1
    for x in (0..10).iter().map(|x| { ch.send(x); x * 2 }) {
        last = x
        if x >= 4 { break }
    }
    var pulled = 0
    while let Option::Some(v) = ch.try_recv() {
        pulled = pulled + 1
    }
    println("last {} pulled {}", last, pulled)

    // early return from a for-loop over a filtered adapter
    println("ret {}", first_above( [1, 2, 3, 4, 5].iter().filter(|x| x % 2 == 0), 2).unwrap())
}
