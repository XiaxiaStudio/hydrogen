// 探针：复合值语义（结构体含数组/嵌套结构体、结构体数组、Map 值、枚举载荷、方法 self、参数/返回复制）
struct Boxed {
    x: Int,
    arr: Array<Int>,
}

struct Outer {
    b: Boxed,
}

enum Wrap {
    Items(Array<Int>),
    Boxed(Boxed),
}

impl Boxed {
    fn bump(self) -> Boxed {
        var local = self
        local.x = local.x + 1
        local.arr.push(local.x)
        local
    }

    fn peek(self) -> Int {
        var local = self
        local.arr[0] = 77
        self.arr[0]
    }
}

fn id_box(b: Boxed) -> Boxed { b }

fn touch(b: Boxed) -> Int {
    var local = b
    local.x = 99
    local.arr[0] = 88
    b.arr[0]
}

fn main() {
    var a = Boxed { x: 1, arr: [10, 20] }
    var b = a
    b.x = 5
    b.arr.push(30)
    b.arr[0] = 50
    println("a=({},{},{} {}) b=({},{},{} {})", a.x, a.arr.len(), a.arr[0], a.arr[1], b.x, b.arr.len(), b.arr[0], b.arr[1])
    let r = a.bump()
    println("a=({},{}) r=({},{})", a.x, a.arr.len(), r.x, r.arr.len())
    println("peek={} a0={}", a.peek(), a.arr[0])
    var c = [Boxed { x: 1, arr: [1] }, Boxed { x: 2, arr: [2] }]
    var c2 = c
    c2[0].x = 9
    c2[0].arr.push(3)
    c2[1].arr[0] = 8
    println("c0=({},{},{}) c2_0=({},{},{}) c1_arr0={}", c[0].x, c[0].arr.len(), c[0].arr[0], c2[0].x, c2[0].arr.len(), c2[0].arr[0], c[1].arr[0])
    var m = Map { "k": Boxed { x: 1, arr: [1, 2] } }
    var m2 = m
    m2["k"].x = 9
    m2["k"].arr.push(3)
    println("m=({},{}) m2=({},{})", m["k"].x, m["k"].arr.len(), m2["k"].x, m2["k"].arr.len())
    let h = Outer { b: a }
    var h2 = h
    h2.b.x = 42
    h2.b.arr.push(100)
    println("h=({},{}) h2=({},{})", h.b.x, h.b.arr.len(), h2.b.x, h2.b.arr.len())
    var t = [1, 2]
    var p = Boxed { x: 3, arr: t }
    var idp = id_box(p)
    idp.arr[0] = 55
    println("p0={} t0={} idp0={}", p.arr[0], t[0], idp.arr[0])
    var tp = Boxed { x: 4, arr: [7] }
    let inner = touch(tp)
    println("touch_inner={} tp_x={} tp_arr0={}", inner, tp.x, tp.arr[0])
    var w: Wrap = Wrap::Items( [1, 2])
    var w2 = w
    let local_len = match w2 {
        Wrap::Items(items) => {
            var local = items
            local.push(3)
            local.len()
        },
        Wrap::Boxed(_) => -1,
    }
    let w_len = match w {
        Wrap::Items(items) => items.len(),
        Wrap::Boxed(_) => -1,
    }
    let w2_len = match w2 {
        Wrap::Items(items) => items.len(),
        Wrap::Boxed(_) => -1,
    }
    println("wrap local={} w={} w2={}", local_len, w_len, w2_len)
    var wb: Wrap = Wrap::Boxed(Boxed { x: 1, arr: [10] })
    var wb2 = wb
    let local_x = match wb2 {
        Wrap::Boxed(bx) => {
            var local = bx
            local.x = 9
            local.arr.push(20)
            local.x
        },
        Wrap::Items(_) => -1,
    }
    let wb_sum = match wb {
        Wrap::Boxed(bx) => bx.x * 10 + bx.arr.len(),
        Wrap::Items(_) => -1,
    }
    let wb2_sum = match wb2 {
        Wrap::Boxed(bx) => bx.x * 10 + bx.arr.len(),
        Wrap::Items(_) => -1,
    }
    println("wrap_box local={} wb={} wb2={}", local_x, wb_sum, wb2_sum)
}
