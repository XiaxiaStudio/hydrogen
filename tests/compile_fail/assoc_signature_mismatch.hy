trait Container {
    type Item;
    fn first(self) -> Option<Self::Item>
    }

struct Wrap { value: Int }

impl Container for Wrap {
    type Item = String;
    fn first(self) -> Option<Int> { Option::Some(self.value) }
}

fn main() {}
