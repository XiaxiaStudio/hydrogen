struct Box<T> { value: T }
impl <T> Box<T> { fn make<U>(self) -> Box<U> { Box { value: panic("no") } } }
fn main() { let b = Box { value: 1 }; let c = b.make() }
