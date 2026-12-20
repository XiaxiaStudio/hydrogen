enum Shape {
    Circle(Int),
    Rect(Int, Int),
    Point,
}

fn describe_int(x: Int) -> String {
    match x {
        0 => "zero",
        n if n < 0 => "neg:" + str(n),
        n if n % 2 == 0 => "even:" + str(n),
        n if n == 1 => "one",
        _ => "odd",
    }
}

fn describe_shape(s: Shape) -> String {
    match s {
        Shape::Circle(r) if r > 10 => "big-circle",
        Shape::Circle(r) if r == 0 => "degenerate",
        Shape::Circle(r) => "circle:" + str(r),
        Shape::Rect(w, h) if w == h => "square:" + str(w),
        Shape::Rect(w, h) if w * h > 100 => "big-rect",
        Shape::Rect(w, h) => "rect:" + str(w) + "x" + str(h),
        Shape::Point => "point",
    }
}

fn trace(tag: String, result: Bool) -> Bool {
    println("guard {}", tag)
    result
}

// Default trait-method bodies are cloned before re-checking; the clone must
// preserve both or-patterns and guards.
trait GuardedLabel {
    fn code(self) -> Int
    fn label(self) -> String {
        match self.code() {
            0 | 1 => "small",
            n if n < 0 => "neg",
            _ => "big",
        }
    }
}

impl GuardedLabel for Int {
    fn code(self) -> Int { self }
}

fn traced_guards(n: Int) -> String {
    match n {
        1 | 2 if trace("or:" + str(n), n == 2) => "or-two",
        n if trace("small:" + str(n), n < 3) => "small",
        n if trace("big:" + str(n), n > 5) => "big",
        n if trace("even:" + str(n), n % 2 == 0) => {
            println("body even")
            "even"
        }
        _ => "odd",
    }
}

fn main() {
    for x in [-4, 0, 1, 2, 7] {
        println("int {} -> {}", x, describe_int(x))
    }

    let shapes = [
        Shape::Circle(20),
        Shape::Circle(0),
        Shape::Circle(3),
        Shape::Rect(4, 4),
        Shape::Rect(20, 8),
        Shape::Rect(2, 3),
        Shape::Point,
    ]
    for s in shapes {
        println("shape {}", describe_shape(s))
    }

    // Guards run only after a pattern matches, and a false guard falls
    // through to the next arm.
    println("traced 4 -> {}", traced_guards(4))
    println("traced 2 -> {}", traced_guards(2))
    println("traced 1 -> {}", traced_guards(1))
    println("traced 8 -> {}", traced_guards(8))

    // Bindings are scoped to their arm; a later arm sees the outer `x` again.
    let x = 100
    let scoped = match Option::Some(2) {
        Option::Some(x) if x > 3 => x + 1000,
        Option::Some(y) if x == 100 => y + x,
        Option::Some(x) => x + 500,
        Option::None => -1,
    }
    println("scoped {} outer {}", scoped, x)

    // A guard on an enum payload binding, with side effects; the guard of a
    // non-matching variant must not run.
    let none: Option<Int> = Option::None
    let guarded_none = match none {
        Option::Some(n) if trace("some:" + str(n), n > 0) => "some",
        Option::None => "none",
        Option::Some(_) => "some-other",
    }
    println("guarded-none {}", guarded_none)
    let some = Option::Some(3)
    let guarded_some = match some {
        Option::Some(n) if trace("some:" + str(n), n > 5) => "big",
        Option::Some(n) if trace("some-small:" + str(n), n > 0) => "small:" + str(n),
        _ => "other",
    }
    println("guarded-some {}", guarded_some)

    // Value semantics: guard bindings read the scrutinee value; a failed
    // guard must leave it intact for the following arm.
    let arr = [1, 2, 3]
    let arr_match = match arr {
        a if a.len() == 4 => a.len() + 100,
        a => a.len() * 10,
    }
    println("arr {} {}", arr_match, arr)

    let boxed = Option::Some( [4, 5, 6])
    let box_match = match boxed {
        Option::Some(a) if a.len() == 2 => 0,
        Option::Some(a) if a[0] == 4 => a.len(),
        _ => -1,
    }
    println("boxed {} {}", box_match, boxed)

    // A guard expression that never returns (Never) is accepted; if the
    // pattern does not match, it is never evaluated.
    let never_guard = match 9 {
        0 if panic("unreachable") => 100,
        _ => 2,
    }
    println("never-guard {}", never_guard)

    println("default {} {} {} {}",
        (-2).label(), 0.label(), 1.label(), 5.label())
}
