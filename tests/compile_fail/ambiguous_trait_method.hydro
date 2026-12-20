trait A { fn f(self) -> Int }
trait B { fn f(self) -> Int }
struct P { x: Int }
impl A for P { fn f(self) -> Int { 1 } }
impl B for P { fn f(self) -> Int { 2 } }
fn main() { let p = P { x: 1 }; p.f() }
