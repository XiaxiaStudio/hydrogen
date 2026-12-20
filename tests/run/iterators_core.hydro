// Iterator protocol: sources, lazy adapters and collect.
fn main() {
    let xs = [1, 2, 3, 4, 5]
    println("{}", xs.iter().collect())
    println("{}", xs.iter().map(|x| x * x).collect())
    println("{}", xs.iter().filter(|x| x % 2 == 1).collect())
    println("{}", xs.iter().filter_map(|x| if x > 3 { Option::Some(x * 10) } else { Option::None }).collect())
    println("{}", xs.iter().take(3).collect())
    println("{}", xs.iter().skip(2).collect())
    println("{}", xs.iter().take(2).skip(1).collect())
    println("{}", xs.iter().skip(2).take(2).collect())
    println("{}", xs.iter().rev().collect())
    println("{}", xs.iter().rev().skip(1).take(2).collect())
    println("{}", (0..5).iter().collect())
    println("{}", (0..=4).iter().collect())
    println("{}", (0..5).iter().map(|x| x * 3).filter(|x| x % 2 == 0).collect())
    println("{}", (0..3).iter().rev().collect())
    let m = Map { "a": 1, "b": 2, "c": 3 }
    var keys = m.keys_iter().collect()
    keys.sort()
    println("keys {}", keys)
    var vals = m.values_iter().collect()
    vals.sort()
    println("vals {}", vals)
    var pairs = m.iter().map(|p| p.first + ":" + str(p.second)).collect()
    pairs.sort()
    println("pairs {}", pairs)
    for p in m.iter() {
        if p.second == 2 { println("found {}", p.first) }
    }
    println("{}", "abc".iter().collect())
    println("{}", "abc".iter().map(|c| c.to_upper()).collect())
    println("{}", [1, 2].iter().chain( [3, 4].iter()).collect())
    println("{}", [1, 2].iter().chain( [3, 4].iter()).map(|x| x * 10).collect())
    println("{}", [1, 2].iter().chain( [3, 4].iter()).chain( [5].iter()).collect())
    let z = ["a", "b", "c"].iter().zip( [1, 2].iter()).collect()
    println("zip len {}", z.len())
    println("{}", z.map(|p| p.first + str(p.second)))
    let e = [10, 20, 30].iter().enumerate().collect()
    println("{}", e.map(|it| str(it.index) + "-" + str(it.value)))
    println("{}", [1, 2].iter().enumerate().zip( [9, 8].iter()).map(|p| str(p.first.index) + ":" + str(p.first.value) + ":" + str(p.second)).collect())
    let empty: Array<Int> = []
    println("{} {} {}", empty.iter().collect(), empty.iter().chain( [1].iter()).collect(), [1].iter().take(0).collect())
    println("{}", [ [1, 2], [3]].iter().map(|a| a.len()).collect())
    println("{}", [1, 2, 3].iter().enumerate().filter(|e| e.index % 2 == 1).map(|e| e.value).collect())
    println("{}", [3, 1, 2].iter().map(|x| x).rev().collect())
}
