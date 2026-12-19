struct Op {
    f: fn (Int, Int) -> Int,
    label: String,
}

struct Inner {
    f: fn (Int) -> Int,
}

struct Outer {
    inner: Inner,
    tag: Int,
}

struct Node {
    v: Int,
    next: Option<fn (Int) -> Int>,
}

struct Big {
    a: Int,
    b: Float,
    c: Array<Int>,
    d: String,
}

enum Wrap {
    F(fn (Int) -> Int),
    N(Int),
}

const OFFSET: Int = 100
const ADD_OFFSET: fn (Int) -> Int = |x| x + OFFSET
const MAKE_NESTED: fn () -> fn (Int) -> Int = || {
    let a = 5
        |x| x + a
}

fn inc(x: Int) -> Int { x + 1 }
fn add(a: Int, b: Int) -> Int { a + b }
fn mul(a: Int, b: Int) -> Int { a * b }
fn dbl(x: Int) -> Int { x * 2 }
fn fact(n: Int) -> Int {
    if n <= 1 {
        1
    } else {
        n * fact(n - 1)
    }
}
fn ret_fn() -> fn (Int) -> Int {
    let k = 7
        |x| x + k
}
fn apply(f: fn (Int) -> Int, x: Int) -> Int { f(x) }
fn call2(f: fn (Int) -> Int, x: Int) -> Int { f(f(x)) }
fn many(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int) -> Int {
    a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8
}
fn manyf(a: Float, b: Float, c: Float, d: Float, e: Float, f: Float, g: Float, h: Float, i: Float, j: Float) -> Float {
    a + b + c + d + e + f + g + h + i * 10.0 + j * 100.0
}
fn mixed(a: Int, x: Float, b: Int, y: Float, c: Int) -> Float {
    a.to_float() + x + b.to_float() * 2.0 + y * 3.0 + c.to_float() * 4.0
}

fn main() {
    // Named functions used as values: variables, parameters, returns.
    let f: fn (Int) -> Int = inc
    let g: fn (Int, Int) -> Int = add
    println("{} {} {} {}", f(4), g(2, 3), apply(dbl, 21), call2(inc, 5))
    println("{} {}", ret_fn()(10), fact(5))
    let ff: fn (Int) -> Int = fact
    println("{}", ff(6))
    println("{} {} {}", ADD_OFFSET(1), MAKE_NESTED()(2), (|| |x: Int| x + 3)()(4))

    // Function-typed variable reassignment.
    var h: fn (Int) -> Int = |x| x + 1
    println("{}", h(3))
    h = |x| x * 10
    println("{} {}", h(3), call2(h, 2))

    // if-expression choosing function values.
    let cond = 1 < 2
    let pick = if cond { inc } else {|x: Int| x * 100 }
    println("{}", pick(5))

    // Struct function fields: literals, calls, copies, arrays of holders.
    let holder = Op { f: |a, b| a + b, label: "add" }
    let ops: Array<Op> = [Op { f: |a, b| a + b, label: "add" }, Op { f: |a, b| a * b, label: "mul" }]
    for op in ops {
        println("{}={}", op.label, op.f(3, 4))
    }
    println("{} {} {}", holder.f(2, 5), holder.label, ops[1].f(6, 7))
    let holder2 = holder
    println("{}", holder2.f(9, 9))
    let outer = Outer { inner: Inner { f: |x| x * 7 }, tag: 3 }
    let outer2 = outer
    println("{} {} {}", outer.inner.f(6), outer.tag, outer2.inner.f(2))
    let get_c = |z: Big| z.c
    let big = Big { a: 1, b: 2.0, c: [3], d: "d" }
    println("{} {}", big.a, get_c(big))

    // Function values in enums, Options, Results and match.
    let w1 = Wrap::F(|x| x - 1)
    let w2 = Wrap::N(4)
    match w1 {
        Wrap::F(f) => println("F={}", f(10)),
        Wrap::N(v) => println("N={}", v),
    }
    match w2 {
        Wrap::F(f) => println("F={}", f(10)),
        Wrap::N(v) => println("N={}", v),
    }
    var node = Node { v: 1, next: Option::Some(|x| x + 100) }
    println("{} {}", node.v, node.next.unwrap()(5))
    node.next = Option::Some(|x| x * 3)
    println("{}", node.next.unwrap()(5))
    let opt: Option<fn (Int) -> Int> = Option::Some(|x| x + 11)
    let r: Int = match opt {
        Option::Some(f) => f(1),
        Option::None => 0,
    }
    println("{}", r)

    // Function values in arrays; Array<fn> operations.
    var fns: Array<fn (Int) -> Int> = [inc, |x| x * 2, |x| x * 3]
    let sl = fns.slice(1, 3)
    var rv = fns.slice(0, 2)
    rv.reverse()
    println("{} {} {} {}", sl[0](5), sl[1](5), rv[0](5), rv[1](5))
    let first = fns.first().unwrap()
    let last = fns.last().unwrap()
    println("{} {}", first(10), last(10))
    fns.insert(1, |x| x + 100)
    let removed = fns.remove(2)
    println("{} {} {}", removed(5), fns.len(), fns[1](5))
    let filled = filled_array(|x: Int| x + 100, 2)
    println("{} {} {}", filled[0](1), filled[1](5), [inc, |x: Int| x * 2][1](9))
    var popped = fns.pop().unwrap()
    println("{} {}", popped(5), fns.len())

    // Function values inside printable aggregates format as <unprintable>.
    let print_fns: Array<fn (Int) -> Int> = [inc, dbl]
    let holder3 = Inner { f: inc }
    println("{}", print_fns)
    println("{}", holder3)

    // Many arguments (stack slots) and Float arguments through closures.
    let m = |a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int| -> Int {
        a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8
    }
    println("{} {}", m(1, 2, 3, 4, 5, 6, 7, 8), many(1, 2, 3, 4, 5, 6, 7, 8))
    let mf = |a: Float, b: Float, c: Float, d: Float, e: Float, f: Float, g: Float, h: Float, i: Float, j: Float| -> Float {
        a + b + c + d + e + f + g + h + i * 10.0 + j * 100.0
    }
    println("{} {}", mf(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0), manyf(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0))
    let mx = |a: Int, x: Float, b: Int, y: Float, c: Int| -> Float {
        a.to_float() + x + b.to_float() * 2.0 + y * 3.0 + c.to_float() * 4.0
    }
    println("{} {}", mx(1, 0.5, 2, 0.25, 3), mixed(1, 0.5, 2, 0.25, 3))

    // Captured closure values and function-typed arguments through a struct.
    let k = 10
    let addk = |x: Int| x + k
    let inner2 = Inner { f: addk }
    println("{}", inner2.f(5))
    let apply_op = |op: Op, a: Int, b: Int| op.f(a, b)
    println("{} {}", apply_op(ops[0], 4, 5), apply_op(ops[1], 4, 5))
}
