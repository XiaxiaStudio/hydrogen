fn classify(n: Int) -> String {
    match n {
        0 => "zero"
            -1 => "neg one"
        _ => "other"
    }
}

fn main() {
    println("{}", classify(-1))
    let r = [1].map(|x| match x {
            0 => "zero"
            -1 => "neg"
            _ => "other"
        })
    println("{}", r)
    let v = classify(-1)
    println("{}", v)
}
