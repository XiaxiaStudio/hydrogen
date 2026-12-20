struct Wrap<T> {
    items: Array<T>,
    label: String,
}

fn first_or<T>(xs: Array<T>, fallback: T) -> T {
    match xs {
        [x,..] => x,
        _ => fallback,
    }
}

fn single_or_none<T>(xs: Array<T>) -> Option<T> {
    if let [x] = xs {
        Option::Some(x)
    } else {
        Option::None
    }
}

fn classify_bool(xs: Array<Bool>) -> String {
    match xs {
        [] => "empty",
        [true,..rest] => format("true:{}", rest.len()),
        [false,..rest] => format("false:{}", rest.len()),
    }
}

fn classify_ints(xs: Array<Int>) -> Int {
    match xs {
        [0,..] => 10,
        [_,..] => 20,
        [] => 30,
    }
}

fn label_len<T>(w: Wrap<T>) -> Int {
    match w {
        Wrap { items: [_,..rest], label } => label.len() + rest.len(),
        Wrap { items: _, label } => label.len(),
    }
}

fn main() {
    println("{} {}", first_or( [7, 8, 9], 0), first_or( [],-1))
    println("{} {}", first_or( ["a", "b"], "z"), first_or( [], "none"))
    println("{}", single_or_none( [42]))
    println("{}", single_or_none( [1, 2]))
    println("{}", classify_bool( []))
    println("{}", classify_bool( [true, false]))
    println("{}", classify_bool( [false]))
    println("{} {}", classify_ints( []), classify_ints( [5]))
    let w = Wrap { items: [1, 2, 3], label: "abc" }
    println("{}", label_len(w))
    let w0: Wrap<Int> = Wrap { items: [], label: "xy" }
    println("{}", label_len(w0))
}
