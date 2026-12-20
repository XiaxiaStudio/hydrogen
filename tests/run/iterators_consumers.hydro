// Iterator consuming operations: next, count, any, all, find, fold/reduce, last, nth.
fn drain(ch: Channel<Int>) -> Int {
    var n = 0
    while let Option::Some(v) = ch.try_recv() {
        n = n + 1
    }
    n
}

fn main() {
    var it = [10, 20, 30, 40].iter()
    println("{}", it.next().unwrap())
    println("{}", it.next().unwrap())
    // collect/fold/... snapshot the iterator; only next advances it in place
    println("{}", it.collect())
    println("{}", it.collect())
    println("{}", it.next().unwrap())
    println("{}", it.next().unwrap())
    println("{}", it.next().is_none())
    println("{} {} {}", [1, 2, 3, 4].iter().count(), [1, 2, 3, 4].iter().map(|x| x * 2).filter(|x| x > 4).count(), (0..10).iter().skip(3).count())
    println("{} {} {}", [1, 2, 3].iter().any(|x| x == 2), [1, 2, 3].iter().any(|x| x == 9), [1, 2, 3].iter().all(|x| x < 4))
    let empty: Array<Int> = []
    println("{} {} {} {}", [1, 2, 3].iter().all(|x| x < 3), empty.iter().any(|x| x > 0), empty.iter().all(|x| x > 0), empty.iter().count())
    println("{} {} {}", [1, 2, 3, 4].iter().find(|x| x > 2).unwrap(), [1, 2, 3, 4].iter().find(|x| x > 9).is_none(), [5, 6, 7].iter().find(|x| x % 2 == 0).unwrap())
    println("{}", [1, 2, 3, 4].iter().fold(0, |acc, x| acc + x))
    println("{}", [1, 2, 3, 4].iter().reduce(1, |acc, x| acc * x))
    println("{}", ["a", "b", "c"].iter().fold("", |acc, s| acc + s))
    println("{}", empty.iter().fold(42, |acc, x| acc + x))
    println("{} {}", [1, 2, 3].iter().last().unwrap(), empty.iter().last().is_none())
    println("{} {} {}", [1, 2, 3].iter().nth(0).unwrap(), [1, 2, 3].iter().nth(2).unwrap(), [1, 2, 3].iter().nth(3).is_none())
    println("{} {}", [1, 2, 3].iter().nth(-1).is_none(), empty.iter().nth(0).is_none())
    println("{}", [1, 2, 3, 4, 5].iter().skip(1).take(3).fold(0, |acc, x| acc * 10 + x))
    println("{}", [1, 2, 3, 4, 5, 6].iter().filter(|x| x % 2 == 0).map(|x| x * x).last().unwrap())

    // early-exit consumers do not pull more elements than needed
    let ch: Channel<Int> = channel()
    let found = (0..10).iter().map(|x| { ch.send(x); x }).find(|x| x == 2).unwrap()
    println("find {} pulled {}", found, drain(ch))
    let ch2: Channel<Int> = channel()
    let any = (0..10).iter().map(|x| { ch2.send(x); x }).any(|x| x == 1)
    println("any {} pulled {}", any, drain(ch2))
    let ch3: Channel<Int> = channel()
    let all = (0..10).iter().map(|x| { ch3.send(x); x }).all(|x| x < 2)
    println("all {} pulled {}", all, drain(ch3))
    let ch4: Channel<Int> = channel()
    let taken = (0..10).iter().map(|x| { ch4.send(x); x }).take(2).collect()
    println("take {} pulled {}", taken, drain(ch4))
    let ch5: Channel<Int> = channel()
    let skipped = (0..10).iter().map(|x| { ch5.send(x); x }).skip(3).take(2).collect()
    println("skip {} pulled {}", skipped, drain(ch5))

    // Float and Bool element types through closures and consumers
    let fs = [1.5, 2.5, 3.5]
    println("{}", fs.iter().fold(0.0, |acc, x| acc + x))
    println("{}", fs.iter().reduce(1.0, |acc, x| acc * x))
    println("{} {} {}", fs.iter().any(|x| x > 3.0), fs.iter().all(|x| x > 1.0), fs.iter().find(|x| x > 2.0).unwrap())
    println("{} {} {}", fs.iter().last().unwrap(), fs.iter().nth(1).unwrap(), fs.iter().count())
    println("{} {}", [true, false, true].iter().any(|b| b), [true, false, true].iter().all(|b| b))
    println("{} {}", [true, false, true].iter().filter(|b| b).count(), [true, false].iter().find(|b| b).unwrap())
}
