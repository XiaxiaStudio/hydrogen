// Box<T> edge cases: Float/String/Bool payloads, nested Box, Option<Box<T>>,
// Box::set through fields/arrays/maps, structural equality and formatting.

trait Show { fn show(self) -> String }

impl Show for Int {
    fn show(self) -> String { "i" + self.to_string() }
}

impl <T: Show> Show for Box<T> {
    fn show(self) -> String { "B(" + self.get().show() + ")" }
}

struct Holder { tag: String, cell: Box<Float>, opt: Box<Option<Int>> }
struct Pair<T> { left: Box<T>, right: Box<T> }
enum Slot { Full(Box<String>), Empty }
type IntBox = Box<Int>
    const SEED: IntBox = Box::new(11)

fn unwrap_box(b: Option<Box<Int>>) -> Int {
    match b {
        Option::Some(c) => c.get(),
        Option::None => -1,
    }
}

fn main() {
    // Float payload: get/set/format/equality (NaN != NaN, -0.0 == 0.0).
    var f = Box::new(1.25)
    let f_copy = f
    f.set(2.5)
    println("float: f={} get={} copy={} eq={}", f, f.get(), f_copy, f == Box::new(2.5))
    let nan = Box::new(0.0 / 0.0)
    println("float_nan: eq_self={} eq_other={} fmt={}", nan == nan, nan == Box::new(0.0 / 0.0), nan)
    println("float_zero: eq={} fmt={}", Box::new(-0.0) == Box::new(0.0), Box::new(-0.0))
    // String payload: clone at set/copy, structural equality, format.
    var s = Box::new("alpha")
    let s_copy = s
    s.set("beta")
    println("string: s={} copy={} get={} eq={} neq={}", s, s_copy, s.get(),
        s == Box::new("beta"), s != s_copy)
    // Bool payload.
    var b = Box::new(true)
    let b_copy = b
    b.set(false)
    println("bool: b={} copy={} eq={}", b, b_copy, b == Box::new(false))
    // Nested Box<Box<Int>> and Box<Option<Box<Int>>>.
    var nn = Box::new(Box::new(1))
    let nn_copy = nn
    var inner = nn.get()
    inner.set(7)
    nn.set(inner)
    println("nested: nn={} copy={} eq={} inner={}", nn, nn_copy,
        nn == Box::new(Box::new(7)), nn.get().get())
    let opt_none: Box<Option<Int>> = Box::new(Option::None)
    let opt_some: Box<Option<Int>> = Box::new(Option::Some(3))
    println("box_option: none={} some={} eq={} neq={}", opt_none, opt_some,
        opt_some == Box::new(Option::Some(3)), opt_none == opt_some)
    let deep: Box<Option<Box<Int>>> = Box::new(Option::Some(Box::new(9)))
    println("box_option_box: deep={} inner={} eq={}", deep,
        deep.get().unwrap().get(), deep == Box::new(Option::Some(Box::new(9))))
    // Option<Box<T>> pattern bindings and if let.
    let present: Option<Box<Int>> = Option::Some(Box::new(41))
    println("option_box: unwrap_box={} none={}", unwrap_box(present), unwrap_box(Option::None))
    if let Option::Some(cell) = present {
        println("if_let: {}", cell.get())
    }
    // Box::set through a struct field, an array element, and a map value.
    var h = Holder { tag: "h", cell: Box::new(0.5), opt: Box::new(Option::Some(1)) }
    let h_copy = h
    h.cell.set(3.75)
    h.opt.set(Option::Some(2))
    println("field_set: h={} copy={}", h, h_copy)
    var arr = [Box::new(10), Box::new(20)]
    let arr_copy = arr
    arr[0].set(11)
    println("array_set: arr={} copy={}", arr, arr_copy)
    var m: Map<String, Box<Int>> = Map { "a": Box::new(1), "b": Box::new(2) }
    let m_copy = m
    m["a"].set(100)
    println("map_set: m={} copy={} eq={}", m, m_copy,
        m == Map { "a": Box::new(100), "b": Box::new(2) })
    // Enum payload and generic struct with Box fields; const clone.
    let slot = Slot::Full(Box::new("full"))
    println("enum: slot={} eq={}", slot, slot == Slot::Full(Box::new("full")))
    let pair = Pair { left: Box::new("L"), right: Box::new("R") }
    println("pair: {} {}", pair, pair.left == Box::new("L"))
    var seed = SEED
    seed.set(99)
    println("const: seed={} SEED={}", seed, SEED)
    // Trait impl for Box<T> and formatting via str/format.
    println("show: {} {} {}", Box::new(5).show(), Box::new(Box::new(6)).show(), str(Box::new(7.5)))
    println("fmt: {} {}", format("{}", Box::new("s")), format("{}", Box::new(Option::Some(8))))
    // Box<Array<Int>> and Box<Map<String, Int>> deep clones.
    var ba = Box::new( [1, 2])
    let ba_copy = ba
    var ba_inner = ba.get()
    ba_inner.push(3)
    ba.set(ba_inner)
    println("box_array: ba={} copy={} eq={}", ba, ba_copy, ba == Box::new( [1, 2, 3]))
    var bm = Box::new(Map { "k": 1 })
    let bm_copy = bm
    var bm_inner = bm.get()
    bm_inner["k"] = 5
    bm.set(bm_inner)
    println("box_map: bm={} copy={} eq={}", bm, bm_copy, bm == Box::new(Map { "k": 5 }))
}
