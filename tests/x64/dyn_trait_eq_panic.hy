// Comparing trait objects whose concrete payload type is not
// equality-comparable panics with a controlled diagnostic (exit 101) when the
// two objects share the same concrete type.

trait Show {
    fn show(self) -> String
}

struct WithFn { f: fn (Int) -> Int, n: Int }
struct Plain { n: Int }

impl Show for WithFn {
    fn show(self) -> String { "wf" + str(self.n) }
}

impl Show for Plain {
    fn show(self) -> String { "p" + str(self.n) }
}

fn main() -> Int {
    let a: dyn Show = WithFn { f: |x: Int| x + 1, n: 1 }
    let b: dyn Show = WithFn { f: |x: Int| x + 2, n: 2 }
    let p: dyn Show = Plain { n: 3 }
    let same = a == p
    if same {
        println("unexpected")
    }
    println("{}", a == b)
    0
}
