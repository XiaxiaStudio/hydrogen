// 探针：结构体值语义（赋值/嵌套复制/方法 self 值语义/参数返回复制）
struct Counter { value: Int, step: Int }
struct Holder { c: Counter }

impl Counter {
    fn sum(self) -> Int { self.value + self.step }
    fn peek(self) -> Int {
        var local = self
        local.value = 99
        self.value
    }
    fn bump(self) -> Counter {
        var local = self
        local.value = local.value + self.step
        local
    }
}

fn id(c: Counter) -> Counter { c }

fn main() {
    var a = Counter { value: 1, step: 10 }
    var b = a
    b.value = 5
    println("a={} b={}", a.sum(), b.sum())
    let r = a.bump()
    println("a={} r={}", a.value, r.value)
    var c = a
    let inner = c.peek()
    println("inner={} c={}", inner, c.value)
    var d = id(a)
    d.value = 7
    println("a={} d={}", a.value, d.value)
    let h1 = Holder { c: a }
    var h2 = h1
    h2.c.value = 50
    println("h1={} h2={}", h1.c.value, h2.c.value)
}
