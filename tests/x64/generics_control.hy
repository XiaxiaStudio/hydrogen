// Generic control flow and closures: match guards/or-patterns, if let,
// while let, `?` inside lambdas within generic functions, and generic
// calls/method calls inside lambdas.

fn describe<T>(o: Option<T>) -> String {
    match o {
        Option::Some(x) if str(x) == "a" => "is-a",
        Option::Some(x) => "some:" + str(x),
        Option::None => "none",
    }
}

fn or_pat<T>(o: Option<T>) -> String {
    match o {
        Option::Some(x) => {
            let s = str(x)
            match s {
                "a" | "b" => "ab",
                "c" | "d" => "cd",
                _ => "other:" + s,
            }
        }
        Option::None => "none",
    }
}

fn if_let_gen<T>(o: Option<T>) -> String {
    if let Option::Some(x) = o {
        "some " + str(x)
    } else {
        "none"
    }
}

fn while_let_gen<T>(xs: Array<T>) -> Array<T> {
    var out: Array<T> = []
    var rest = xs
    while let Option::Some(v) = rest.first() {
        out.push(v)
        rest = rest.slice(1, rest.len())
    }
    out
}

fn get_or<T>(xs: Array<T>, d: T) -> T {
    let pick = |ys: Array<T>| -> Option<T> {
        let v = ys.first()?
        Option::Some(v)
    }
    pick(xs).unwrap_or(d)
}

fn id<T>(x: T) -> T { x }

struct Box<T> { v: T }
impl <T> Box<T> {
    fn get(self) -> T { self.v }
    fn map<U>(self, f: fn (T) -> U) -> Box<U> { Box { v: f(self.v) } }
}

fn make<T>(x: T) -> Box<T> { Box { v: x } }

fn main() {
    let none_i: Option<Int> = Option::None
    println("{} {} {}", describe(Option::Some("a")), describe(Option::Some(5)), describe(none_i))
    println("{} {} {} {}", or_pat(Option::Some("b")), or_pat(Option::Some("c")), or_pat(Option::Some("z")), or_pat(none_i))
    println("{} {}", if_let_gen(Option::Some(3)), if_let_gen(none_i))
    println("{}", while_let_gen( [1, 2, 3]))
    println("{}", while_let_gen( ["x", "y"]))
    let empty_i: Array<Int> = []
    println("{} {} {}", get_or( [7, 8], 0), get_or(empty_i, 0), get_or( ["s"], "d"))
    let f = |x: Int| id(x) + 1
    println("{}", f(5))
    let g = |xs: Array<String>| id(xs).len()
    println("{}", g( ["a", "b"]))
    let m = |x: Int| make(3).map(|v| v + x).get()
    println("{}", m(10))
    let k: fn (Int) -> Int = |x| make(x).map(|v| v * 2).get()
    println("{}", k(6))
    let fs: Array<fn (Int) -> Int> = [|x| id(x), id]
    println("{} {}", fs[0](7), fs[1](8))
}
