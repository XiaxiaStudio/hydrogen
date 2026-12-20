struct Bump {}

impl Allocator for Bump {
    fn alloc(self, size: Int) -> *mut Bool {
        0 as *mut Bool
    }
}

fn main() {}
