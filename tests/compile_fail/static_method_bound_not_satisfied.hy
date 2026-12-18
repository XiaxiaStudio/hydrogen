trait Show { fn show(self) -> String }
struct Box<T> { value: T }
impl <T: Show> Box<T> { fn show_static(x: T) -> String { x.show() } }
fn main() { let s = Box::show_static(1) }
