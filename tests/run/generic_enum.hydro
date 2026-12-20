enum Either<A, B> {
    Left(A),
    Right(B),
}

fn show_either(e: Either<Int, String>) -> String {
    match e {
        Either::Left(n) => "L:" + str(n),
        Either::Right(s) => "R:" + s,
    }
}

fn swap<A, B>(e: Either<A, B>) -> Either<B, A> {
    match e {
        Either::Left(a) => Either::Right(a),
        Either::Right(b) => Either::Left(b),
    }
}

struct Pair<A, B> { first: A, second: B }

fn main() -> Int {
    let a: Either<Int, String> = Either::Left(5)
    let b: Either<Int, String> = Either::Right("hi")
    println("{} {} {}", show_either(a), show_either(b), show_either(Either::Left(9)))
    let c: Either<String, Int> = swap(a)
    println("{}", show_either(Either::Left(1)))
    let p = Pair { first: 1, second: "two" }
    println("{} {} {}", p, p.first, p.second)
    println("{}", match a {
            Either::Left(n) => n,
            Either::Right(_) => 0,
        })
    let opt: Option<Either<Int, String>> = Option::Some(Either::Left(7))
    println("{}", match opt {
            Option::Some(Either::Left(n)) => n,
            Option::Some(Either::Right(s)) => s.len(),
            Option::None => -1,
        })
    println("{}", match true {
            true => "yes",
            false => "no",
        })
    println("{}", match "abc" {
            "abc" => 1,
            _ => 0,
        })
    0
}
