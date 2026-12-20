trait Show { fn show(self) -> String }
struct P { x: Int }
fn show_twice<T: Show>(v: T) -> String { v.show() }
fn main() { let s = show_twice(P { x: 1 }) }
