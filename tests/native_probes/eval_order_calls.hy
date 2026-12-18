// 探针：求值顺序（函数调用/方法调用/println/format 的副作用参数，以及数组字面量）
struct Pair {
    a: Int,
    b: Int,
}

impl Pair {
    fn pick(self, x: Int, y: Int) -> Int {
        println("pick {} {}", x, y)
        self.a * 100 + x * 10 + y
    }
}

fn e(tag: String, v: Int) -> Int {
    println("eval {}", tag)
    v
}

fn combine(a: Int, b: Int) -> Int {
    println("combine {} {}", a, b)
    a * 10 + b
}

fn main() {
    println("fn={}", combine(e("a", 1), e("b", 2)))
    let p = Pair { a: 3, b: 4 }
    println("method={}", p.pick(e("c", 5), e("d", 6)))
    println("println={} {}", e("e", 7), e("f", 8))
    let s = format("format={} {}", e("g", 9), e("h", 10))
    println("{}", s)
    let arr = [e("i", 11), e("j", 12)]
    println("arr={}", arr)
}
