// Box<T> value semantics: every copy path deep-clones the cell and payload,
// `get()` returns an owned clone and `set(v)` stores an owned clone.

struct Point { x: Int, y: Int }
enum Wrap { One(Box<Int>), Two(Box<Point>), Empty }
struct Holder { tag: String, boxed: Box<Point> }
struct Pair<T> { left: Box<T>, right: Box<T> }

type PointBox = Box<Point>
    const ORIGIN: PointBox = Box::new(Point { x: 0, y: 0 })
const START: Box<Int> = Box::new(7)

trait Show { fn show(self) -> String }

impl Show for Int {
    fn show(self) -> String { "Int(" + self.to_string() + ")" }
}

impl <T: Show> Show for Box<T> {
    fn show(self) -> String { "Box<" + self.get().show() + ">" }
}

fn mutate_copy(p: PointBox) -> Int {
    // The parameter is borrowed; binding it to a `var` clones the cell, so the
    // caller's Box is never touched.
    var local = p
    local.set(Point { x: 99, y: 99 })
    local.get().x
}

fn bump(b: Box<Int>) -> Box<Int> {
    let v = b.get()
    Box::new(v + 1)
}

fn swap_pair<T>(p: Pair<T>) -> Pair<T> {
    Pair { left: p.right, right: p.left }
}

fn first_point(o: Option<Box<Point>>) -> Option<Point> {
    let b = o?
    Option::Some(b.get())
}

fn main() {
    // let / assign / parameter / return all copy the cell.
    var a = Box::new(1)
    let b = a
    a.set(2)
    println("let_copy: a={} b={}", a, b)
    var c = Box::new(10)
    var d = Box::new(20)
    d = c
    d.set(30)
    println("assign_copy: c={} d={}", c, d)
    var pb = Box::new(Point { x: 1, y: 2 })
    println("param_copy: mutated={} caller={}", mutate_copy(pb), pb)
    let original = bump(START)
    println("return_copy: bump={} start={}", original, START)
    // get() returns a clone; field assignment on the clone cannot affect the Box.
    var got = pb.get()
    got.x = 5
    println("get_clone: pb={} got={}", pb, got)
    pb.set(got)
    println("set_clone: pb={}", pb)
    // const usage clones too.
    var origin = ORIGIN
    origin.set(Point { x: 3, y: 4 })
    println("const_clone: ORIGIN={} local={}", ORIGIN, origin)
    // Box<String>, Box<Float>, Box<Bool>.
    var s = Box::new("hello")
    let s_copy = s
    s.set("world")
    println("string: s={} copy={} eq={}", s, s_copy, s == Box::new("world"))
    var f = Box::new(1.5)
    f.set(2.25)
    println("float: f={} get={}", f, f.get())
    var flag = Box::new(true)
    flag.set(false)
    println("bool: flag={} get={}", flag, flag.get())
    // Box<Array<Int>> and Box<Map<String, Int>>.
    var ba = Box::new( [1, 2, 3])
    let ba_copy = ba
    var ba_inner = ba.get()
    ba_inner.push(4)
    ba.set(ba_inner)
    println("array: ba={} copy={} eq={}", ba, ba_copy,
        ba == Box::new( [1, 2, 3, 4]))
    var bm = Box::new(Map { "k": 1 })
    let bm_copy = bm
    var bm_inner = bm.get()
    bm_inner["k"] = 9
    bm.set(bm_inner)
    println("map: bm={} copy={} eq={}", bm, bm_copy, bm == Box::new(Map { "k": 9 }))
    // Nested Box<Box<Int>>: get() and set() are deep.
    var bb = Box::new(Box::new(1))
    let bb_copy = bb
    let inner = bb.get()
    var inner_mut = bb.get()
    inner_mut.set(5)
    bb.set(Box::new(9))
    println("nested: bb={} copy={} inner={} inner_mut={}", bb, bb_copy, inner, inner_mut)
    // Enum payload and struct field clones.
    let w1 = Wrap::One(Box::new(5))
    let w2 = Wrap::Two(Box::new(Point { x: 7, y: 8 }))
    println("enum: w1={} w2={} eq={}", w1, w2, w1 == Wrap::One(Box::new(5)))
    let holder = Holder { tag: "h", boxed: Box::new(Point { x: 1, y: 1 }) }
    var holder2 = holder
    holder2.boxed.set(Point { x: 2, y: 2 })
    println("field: holder={} holder2={}", holder, holder2)
    // Array element and filled_array clones; mutating through one Box is safe.
    var arr = [Box::new(1), Box::new(2)]
    let arr_copy = arr
    arr[0].set(100)
    println("array_elem: arr={} copy={}", arr, arr_copy)
    var filled = filled_array(Box::new(Point { x: 1, y: 1 }), 2)
    filled[0].set(Point { x: 2, y: 2 })
    println("filled: {}", filled)
    // Map values are cloned as well.
    var m: Map<String, Box<Int>> = Map { "k": Box::new(1) }
    let m_copy = m
    m["k"].set(5)
    println("map_elem: m={} copy={}", m, m_copy)
    // Box values stored in struct fields through a mutable root.
    var holder3 = Holder { tag: "m", boxed: Box::new(Point { x: 0, y: 0 }) }
    holder3.boxed.set(Point { x: 6, y: 7 })
    println("field_set: {}", holder3)
    // Closure capture clones at capture time.
    var cap = Box::new(50)
    let getter = || cap.get()
    cap.set(60)
    println("closure: getter={} cap={}", getter(), cap)
    // Generic struct / function / trait impl.
    let pair = Pair { left: Box::new("x"), right: Box::new("y") }
    println("generic_struct: pair={} swapped={}", pair, swap_pair(pair))
    println("generic_fn: bump={} start={}", bump(START), START)
    println("show: {} {}", Box::new(42).show(), Box::new(Box::new(7)).show())
    // Option<Box<T>> with ? and unwrap.
    let found = first_point(Option::Some(Box::new(Point { x: 4, y: 5 })))
    println("option: found={} none={}", found.unwrap(), first_point(Option::None).is_none())
    // Formatting: str, println, dynamic format, eprintln.
    let fmt = "{}"
    println("format: str={} dyn={}", str(Box::new(Point { x: 8, y: 9 })), format(fmt, Box::new( [1, 2])))
    eprintln("eprint: {}", Box::new(3.5))
}
