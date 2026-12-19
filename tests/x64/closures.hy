struct Box {
    v: Int,
}

enum Tag {
    Plain,
    Number(Int),
    Label(String),
}

fn main() {
    // Basic lambdas: expression body, block body, zero-arg, multi-arg, explicit types.
    let inc = |x: Int| x + 1
    let zero = || 7
    let multi = |a: Int, b: Int, c: Int| -> Int { a * 100 + b * 10 + c }
    let typed = |x: Int| -> Int { x * 2 }
    println("{} {} {} {}", inc(2), zero(), multi(1, 2, 3), typed(21))

    // By-value captures: later changes to the originals are not observed.
    var x = 10
    var arr = [1, 2]
    var f = 1.5
    var flag = true
    var s = "hi"
    var b = Box { v: 5 }
    var t = Tag::Number(3)
    let read_x = || x
    let read_len = || arr.len()
    let read_first = || arr[0]
    let read_f = || f * 2.0
    let read_flag = || !flag
    let read_s = || s + "!"
    let read_b = || b.v
    let read_t = || match t {
        Tag::Plain => 0,
        Tag::Number(n) => n * 2,
        Tag::Label(l) => l.len(),
    }
    x = 99
    arr.push(3)
    arr[0] = 9
    f = 4.5
    flag = false
    s = "bye"
    b.v = 8
    t = Tag::Number(7)
    println("{} {} {} {} {} {} {} {}", read_x(), read_len(), read_first(), read_f(), read_flag(), read_s(), read_b(), read_t())
    println("{} {} {} {} {} {} {}", x, arr, f, flag, s, b.v, t)

    // Aggregate captures are deep-cloned at creation: mutating the returned
    // value never reaches the original or the captured copy.
    let snap_len = || arr.len()
    let snap_arr = || arr
    var copy = snap_arr()
    copy.push(100)
    println("{} {} {} {}", arr, snap_arr(), snap_len(), copy)

    // Nested lambdas, closures returned from closures, captures of captures.
    let make = |n: Int| {
        let k = n
            |v: Int| v + k
    }
    let add5 = make(5)
    println("{} {} {}", add5(7), make(9)(1), make(-2)(2))
    let outer = |a: Int| {
        let inner = |c: Int| a * 100 + c
        inner
    }
    let o3 = outer(3)
    println("{}", o3(7))
    let chain = |a: Int| {
        let f1 = |b: Int| {
            let f2 = |c: Int| a + b + c
            f2
        }
        f1
    }
    println("{}", chain(1)(2)(3))

    // Closures passed as arguments and stored in arrays.
    let apply = |g: fn (Int) -> Int, v: Int| g(v)
    let fns: Array<fn (Int) -> Int> = [inc, |v: Int| v * 10, |v: Int| v - 1]
    println("{} {} {} {}", fns[0](4), fns[1](4), fns[2](4), apply(inc, 41))
    println("{}", apply(|v| v * v, 6))

    // A closure capturing another closure.
    let base = |v: Int| v + 1
    let wrap = |v: Int| base(v) * 2
    println("{}", wrap(5))

    // Fresh locals per call; captured values persist.
    let counter = || {
        var c = 0
        c += 1
        c
    }
    println("{} {}", counter(), counter())

    // Shadowing: a lambda parameter or inner let hides an outer name.
    let sh = |x: Int| x + 1
    println("{} {}", x, sh(10))
    let sh2 = || {
        let x = 2
        x
    }
    println("{} {}", x, sh2())

    // Closures created in a loop capture the loop variable's current value.
    var loop_fns: Array<fn () -> Int> = []
    for i in 0..4 {
        loop_fns.push(|| i * 10)
    }
    for lf in loop_fns {
        print("{} ", lf())
    }
    println()

    // return / break / continue inside a lambda, and `?` in a lambda.
    let lr = |n: Int| -> Int {
        var i = 0
        var sum = 0
        while i < n {
            i += 1
            if i % 2 == 0 {
                continue
            }
            if i > 7 {
                break
            }
            sum += i
        }
        return sum * 2
    }
    println("{} {}", lr(5), lr(20))
    let try_fn: fn (Option<Int>) -> Option<Int> = |v| {
        let inner = v?
        Option::Some(inner * 3)
    }
    println("{} {}", try_fn(Option::Some(4)), try_fn(Option::None))

    // Unit-returning lambda.
    let noop = || {
        let q = 1
    }
    println("{}", noop())
}
