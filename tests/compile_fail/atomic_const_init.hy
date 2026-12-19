// There is no static/const atomic initialization: atomic cells are created at
// runtime by Atomic*::new (const Ordering values are allowed).
const COUNTER: AtomicU32 = AtomicU32::new(0)

fn main() {
    println("{}", COUNTER.load(Ordering::Relaxed))
}
