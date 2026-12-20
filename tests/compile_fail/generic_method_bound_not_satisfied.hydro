trait Show { fn show(self) -> String }
struct Box<T> { value: T }
impl <T> Box<T> { fn show_with<U: Show>(self, other: U) -> String { other.show() } }
fn main() { let b = Box { value: 1 }; let s = b.show_with(2) }
