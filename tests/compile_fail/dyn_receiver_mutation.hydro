trait Bump {
    fn bump(self) -> Int
}

struct Counter { value: Int }

impl Bump for Counter {
    fn bump(self) -> Int {
        self.value = self.value + 1
        self.value
    }
}

fn main() -> Int {
    let b: dyn Bump = Counter { value: 1 }
    b.bump()
}
