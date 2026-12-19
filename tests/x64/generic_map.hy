fn id<T>(x: T) -> T { x }

const M: Map<String, Int> = Map { "a": 1 }

fn main() {
    println("{}", id(M))
}
