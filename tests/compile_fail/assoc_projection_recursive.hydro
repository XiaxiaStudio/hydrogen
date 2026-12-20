trait Container {
    type Item;
    fn first(self) -> Option<Self::Item>
    }

struct Wrap { value: Int }

impl Container for Wrap {
    type Item = Array<Self::Item>;
    fn first(self) -> Option<Self::Item> { Option::None }
}

fn main() {}
