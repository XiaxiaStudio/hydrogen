const INC: fn (Int) -> Int = |x| x + 1
const ADD_K: fn (Int) -> Int = {
    let k = 10
        |x| x + k
}
const FNS = [|x: Int| x * 2, |x: Int| x * 3]
const CHOOSE: Int = if true { 7 } else { 8 }
const M = match 2 { 1 => "one", _ => "other" }

fn main() -> Int {
    println("{} {} {} {} {}", INC(5), ADD_K(5), FNS[0](7) + FNS[1](2), CHOOSE, M)
    0
}
