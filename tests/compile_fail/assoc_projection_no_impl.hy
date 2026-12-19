trait Container {
    type Item;
    fn first(self) -> Option<Self::Item>
    }

struct Wrap { value: Int }

fn get_item(w: Wrap) -> Wrap::Item { w.value }

fn main() {}
