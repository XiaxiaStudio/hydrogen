// dyn Trait value semantics: coercion clones borrowed payloads, copies and
// stored trait objects are deep-cloned (observable through Box<dyn> get/set
// and struct/array/Map/Option fields), plus dynamic equality and formatting
// (including <unprintable> payloads).

trait Counter {
    fn get(self) -> Int
}

struct Cell { value: Int }
struct Pair { a: Int, b: Int }
struct WithFn { f: fn (Int) -> Int, n: Int }
struct WithChan { ch: Channel<Int> }
struct Holder { item: dyn Counter }
struct Nested { inner: dyn Counter }

impl Counter for Cell {
    fn get(self) -> Int { self.value }
}

impl Counter for Pair {
    fn get(self) -> Int { self.a + self.b }
}

impl Counter for Int {
    fn get(self) -> Int { self }
}

impl Counter for WithFn {
    fn get(self) -> Int { self.n }
}

impl Counter for WithChan {
    fn get(self) -> Int { 99 }
}

impl Counter for Holder {
    fn get(self) -> Int { self.item.get() + 100 }
}

impl Counter for Nested {
    fn get(self) -> Int { self.inner.get() * 2 }
}

fn main() -> Int {
    var c = Cell { value: 1 }
    let d: dyn Counter = c
    c.value = 9
    println("{} {}", d.get(), c.value)

    var b: Box<dyn Counter> = Box::new(Cell { value: 10 })
    let bcopy = b
    let got = b.get()
    b.set(Cell { value: 20 })
    println("{} {} {}", b.get().get(), bcopy.get().get(), got.get())

    var holder = Holder { item: Pair { a: 1, b: 2 } }
    let saved = holder.item
    holder.item = Pair { a: 3, b: 4 }
    println("{} {} {}", saved.get(), holder.item.get(), holder.get())

    var arr: Array<dyn Counter> = [Cell { value: 1 }, Pair { a: 2, b: 3 }, 4]
    let first = arr[0]
    arr[0] = Cell { value: 100 }
    let a0 = arr[0]
    println("{} {} {}", first.get(), a0.get(), arr.len())

    let opt: Option<dyn Counter> = Option::Some(Pair { a: 5, b: 6 })
    let unwrapped = opt.unwrap()
    let mapped = opt.map(|x: dyn Counter| x.get() * 2)
    println("{} {} {}", opt.is_some(), unwrapped.get(), mapped.unwrap())
    let res: Result<dyn Counter, String> = Result::Ok(Cell { value: 8 })
    let okval = res.unwrap()
    println("{}", okval.get())

    let m: Map<String, dyn Counter> = Map { "a": Cell { value: 7 }, "b": Pair { a: 1, b: 1 } }
    var mcell = Cell { value: 1 }
    var m2: Map<String, dyn Counter> = Map { "k": mcell }
    mcell.value = 50
    println("{} {}", m["a"].get(), m2["k"].get())
    m2.insert("k", Cell { value: 2 })
    println("{} {} {}", m2["k"].get(), m2.len(), m.len())

    var cap = Cell { value: 5 }
    let dyn_cap: dyn Counter = cap
    cap.value = 6
    let f = |n: Int| dyn_cap.get() + n
    println("{}", f(10))

    let fcell: dyn Counter = Cell { value: 3 }
    let fpair: dyn Counter = Pair { a: 1, b: 2 }
    let fint: dyn Counter = 12
    println("{} | {} | {}", fcell, fpair, fint)
    let wf: dyn Counter = WithFn { f: |x: Int| x + 1, n: 4 }
    println("{}", wf)
    let wc: dyn Counter = WithChan { ch: channel() }
    println("{}", wc)
    println("{}", str(wf.get()))

    let a: dyn Counter = Cell { value: 1 }
    let b1: dyn Counter = Cell { value: 1 }
    let b2: dyn Counter = Cell { value: 2 }
    let p: dyn Counter = Pair { a: 1, b: 1 }
    println("{} {} {} {}", a == b1, a == b2, a == p, a != p)

    let h1: dyn Counter = Holder { item: Cell { value: 4 } }
    let h2: dyn Counter = Holder { item: Cell { value: 4 } }
    let h3: dyn Counter = Holder { item: Cell { value: 5 } }
    println("{} {} {}", h1 == h2, h1 == h3, h1)

    let n1: dyn Counter = Nested { inner: Cell { value: 6 } }
    let n2: dyn Counter = Nested { inner: Cell { value: 6 } }
    let n3: dyn Counter = Nested { inner: Pair { a: 1, b: 5 } }
    println("{} {} {} {}", n1 == n2, n1 == n3, n1.get(), n3.get())

    let o1: Option<dyn Counter> = Option::Some(Cell { value: 1 })
    let o2: Option<dyn Counter> = Option::Some(Cell { value: 1 })
    let o3: Option<dyn Counter> = Option::Some(Pair { a: 0, b: 1 })
    println("{} {}", o1 == o2, o1 == o3)
    0
}
