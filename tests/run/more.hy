type Callback = fn (Int) -> Int
type MyOpt = Option<Int>

    trait Show { fn show(self) -> String }

enum Maybe<T> {
    Just(T),
    Nothing,
}

impl <T: Show> Show for Maybe<T> {
    fn show(self) -> String {
        match self {
            Maybe::Just(v) => "Just(" + v.show() + ")",
            Maybe::Nothing => "Nothing",
        }
    }
}

impl Show for Int {
    fn show(self) -> String { "I" + str(self) }
}

impl <T: Show> Box2<T> {
    fn show_static(x: T) -> String { x.show() }
    fn show_self(self) -> String { self.value.show() }
}

struct Box2<T> { value: T }

const INC: fn (Int) -> Int = |x| x + 1

struct Holder {
    f: fn (Int) -> Int,
}

fn apply_cb(f: Callback, x: Int) -> Int { f(x) }

fn take_myopt(o: MyOpt) -> Int {
    match o {
        Option::Some(v) => v,
        Option::None => 0,
    }
}

fn main() -> Int {
    let f: fn (Result<Int, String>) -> Result<Int, String> = |r| {
        let x = r?
        Result::Ok(x + 1)
    }
    println("{}", f(Result::Ok(5)))
    let g = || {
        return 5
    }
    println("lambda_return={}", g())
    let outer = || {
        let inner = || 7
        inner()
    }
    println("outer={}", outer())
    let mj: Maybe<Int> = Maybe::Just(3)
    let mn: Maybe<Int> = Maybe::Nothing
    println("{} {}", mj.show(), mn.show())
    println("cb={} opt={}", apply_cb(|x| x * 3, 4), take_myopt(Option::Some(8)))
    let opt: MyOpt = Option::None
    println("opt={}", take_myopt(opt))
    let h = Holder { f: |x| x + 1 }
    println("holder={} call={}", h, h.f(5))
    println("static={} self={}", Box2::show_static(4), (Box2 { value: 9 }).show_self())
    let c: fn (Int) -> Int = |x| x + 100
    println("fnvar={} {}", c(1), c(2))
    println("const_fn={}", INC(10))
    0
}
