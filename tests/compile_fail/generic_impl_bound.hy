trait Show { fn show(self) -> String }
struct Box<T> { value: T }
impl <T: Show> Show for Box<T> { fn show(self) -> String { self.value.show() } }
fn show_twice<T: Show>(v: T) -> String { v.show() }
fn main() { let s = show_twice(Box { value: 1 }) }
