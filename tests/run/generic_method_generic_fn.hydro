struct Box<T> { value: T }

impl <T> Box<T> {
    fn get(self) -> T { self.value }
    fn map<U>(self, f: fn (T) -> U) -> Box<U> {
        Box { value: f(self.value) }
    }
}

fn identity_box<T>(b: Box<T>) -> Box<T> {
    b.map(|x| x)
}

fn stringify_box<T>(b: Box<T>) -> Box<String> {
    b.map(|x| str(x))
}

fn main() -> Int {
    let b = Box { value: 5 }
    let b2 = identity_box(b)
    println("{}", b2.get())
    let b3 = stringify_box(Box { value: 12 })
    println("{}", b3.get())
    let b4 = Box { value: [1, 2] }
    println("{}", identity_box(b4).get())
    0
}
