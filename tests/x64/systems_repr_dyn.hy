// dyn Trait objects whose payload is a repr(C)/repr(packed) struct exercise
// the layout-aware clone/equality/formatting thunks stored in the vtable.
trait Counter {
    fn get(self) -> Int
}

#[repr(C)]
struct CItem { flag: Bool, n: Int, label: String }

#[repr(packed)]
struct PItem { tag: Bool, n: Int }

impl Counter for CItem {
    fn get(self) -> Int {
        if self.flag { self.n } else { 0 - self.n }
    }
}

impl Counter for PItem {
    fn get(self) -> Int { self.n }
}

fn main() {
    var c = CItem { flag: true, n: 7, label: "c" }
    let d: dyn Counter = c
    c.n = 9
    let copy = d
    println("dyn {} {} {}", d.get(), copy.get(), c.n)
    println("fmt {} | {}", d, copy)
    let d2: dyn Counter = CItem { flag: true, n: 7, label: "c" }
    println("eq {} {} {}", d == d2, d == copy, d != d2)

    var p = PItem { tag: false, n: 41 }
    let pd: dyn Counter = p
    p.n = 42
    let pcopy = pd
    println("pdyn {} {} {}", pd.get(), pcopy.get(), p.n)
    println("pfmt {} | {}", pd, pcopy)
    let pd2: dyn Counter = PItem { tag: false, n: 41 }
    println("peq {} {}", pd == pd2, pd == pcopy)

    let arr: Array<dyn Counter> = [
        CItem { flag: true, n: 3, label: "a" },
        PItem { tag: true, n: 4 },
    ]
    let arr2 = arr
    println("arrdyn {} {} {}", arr2[0].get(), arr2[1].get(), arr[0] == arr2[0])

    var boxed: Box<dyn Counter> = Box::new(CItem { flag: true, n: 5, label: "b" })
    let bx2 = boxed
    boxed.set(PItem { tag: true, n: 6 })
    println("boxdyn {} {}", boxed.get().get(), bx2.get().get())
}
