trait Show { fn show(self) -> String }
struct Box<T> { value: T }
impl Show for Box<Int> {
    fn show(self) -> String { "int box " + str(self.value) }
}
fn show_twice<T: Show>(v: T) -> String { v.show() + "/" + v.show() }
fn main() {
    println("{}", show_twice(Box { value: 5 }))
    println("{}", Box { value: 7 }.show())
}
