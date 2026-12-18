type MyInt = Int

struct Outer {
    inner: Box<Inner>,
    arr: Array<Inner>,
    maybe: Option<Int>,
    alias: MyInt,
}

struct Inner { v: Int }

struct Box<T> { value: T }

impl <T> Box<T> {
    fn get(self) -> T { self.value }
}

struct Two<A, B> { a: A, b: B }

fn main() -> Int {
    let inner = Inner { v: 5 }
    let box = Box { value: inner }
    let outer = Outer {
        inner: box,
        arr: [Inner { v: 1 }, Inner { v: 2 }],
        maybe: Option::Some(9),
        alias: 7,
    }
    println("outer={}", outer)
    println("inner={} maybe={} alias={} arr1={}", outer.inner.get().v, outer.maybe, outer.alias, outer.arr[1].v)
    let b2 = Box { value: outer.inner.get().v * 2 }
    println("mapped={}", b2.get())
    let t = Two { a: 1, b: "x" }
    println("two={}", t)
    let nested: Box<Box<Array<Int>>> = Box { value: Box { value: [1, 2, 3] } }
    println("nested={}", nested.get().get())
    0
}
