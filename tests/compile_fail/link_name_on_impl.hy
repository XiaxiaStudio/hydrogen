struct S {
    v: Int,
}

#[link_name = "get"]
impl S {
    fn get(self) -> Int {
        self.v
    }
}

fn main() {
    println("{}", S { v: 1 }.get())
}
