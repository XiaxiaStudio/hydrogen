struct FnBox {
    f: fn (Int, Int, Int, Int, Int, Int, Int, Int, Int, Int) -> Int,
}

struct Base { base: Int }

trait Big {
    fn total(self, a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int,
        j: Int) -> Int
}

impl Big for Base {
    fn total(self, a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int,
        j: Int) -> Int {
        self.base + a + b + c + d + e + f + g + h + i + j
    }
}

struct Counter { base: Int }

impl Counter {
    fn total(self, a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int,
        j: Int) -> Int {
        self.base + a + b + c + d + e + f + g + h + i + j
    }
}

fn sum10(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int, j: Int) -> Int {
    a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10
}

fn call_with_closure(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int,
    g2: fn (Int, Int, Int, Int, Int, Int, Int, Int, Int, Int) -> Int) -> Int {
    g2(a, b, c, d, e, f, g, h, i, 10)
}

fn main() -> Int {
    let box = FnBox {
        f: |a, b, c, d, e, f, g, h, i, j| a + b + c + d + e + f + g + h + i + j,
    }
    println("field={}", box.f(1, 2, 3, 4, 5, 6, 7, 8, 9, 10))
    let box2 = FnBox { f: sum10 }
    println("field_named={}", box2.f(1, 2, 3, 4, 5, 6, 7, 8, 9, 10))
    println("fnarg={}", call_with_closure(1, 2, 3, 4, 5, 6, 7, 8, 9, sum10))
    let b = Base { base: 100 }
    println("trait={}", b.total(1, 2, 3, 4, 5, 6, 7, 8, 9, 10))
    let c = Counter { base: 100 }
    let mark = |s: String, v: Int| {
        println("arg:{}", s)
        v
    }
    println("method_order={}", c.total(mark("a", 1), mark("b", 2), mark("c", 3), mark("d", 4),
        mark("e", 5), mark("f", 6), mark("g", 7), mark("h", 8), mark("i", 9), mark("j", 10)))
    0
}
