trait Show { fn show(self) -> String }

trait Container {
    type Item: Show;
    fn first(self) -> Option<Self::Item>
    }

struct Wrap { value: Int }

impl Container for Wrap {
    type Item = Int;
    fn first(self) -> Option<Self::Item> { Option::Some(self.value) }
}

fn main() {}
