// Mutex<dyn Trait>: constructing a trait-object payload, get()/with() deep
// cloning the trait object (its Mutex fields stay shared handles), set()
// replacing it through a directed coercion, passing dyn payloads through
// functions, and the <unprintable> formatting fallback.
trait Show {
    fn show(self) -> String
}

struct Entry {
    label: String,
    count: Mutex<Int>,
}

struct Plain {
    name: String,
}

impl Show for Entry {
    fn show(self) -> String {
        self.label + ":" + self.count.with(|v| v).to_string()
    }
}

impl Show for Plain {
    fn show(self) -> String {
        "plain:" + self.name
    }
}

fn show_it(d: dyn Show) -> String {
    d.show()
}

fn id_dyn(d: dyn Show) -> dyn Show {
    d
}

fn main() {
    let entry = Entry { label: "e", count: Mutex::new(1) }
    let m: Mutex<dyn Show> = Mutex::new(entry)
    let g0 = m.lock()
    let d0 = g0.get()
    let s0 = d0.show()
    g0.unlock()
    println("d0={} via_fn={}", s0, show_it(d0))

    var g = m.lock()
    let d = g.get()
    println("dyn={}", d.show())
    g.unlock()
    let _r = entry.count.with(|v| v + 1)
    let d2 = m.with(|x| x)
    println("after={} fmt={}", d2.show(), d2)
    let _r2 = entry.count.with(|v| v + 1)
    println("shared={} {}", d.show(), d2.show())

    // set() replaces the payload; the trait object owns its new value.
    var gset = m.lock()
    gset.set(Plain { name: "p" })
    gset.unlock()
    let d3 = m.with(|x| x)
    println("set={} id={}", d3.show(), id_dyn(d3).show())

    // with() sees the replacement and returns a deep clone of the payload.
    let d4 = m.with(|x| x)
    println("with={}", d4.show())
}
