struct Bump {}

impl Allocator for Bump {
    fn alloc(self, size: Int) -> *mut Bool {
        0 as *mut Bool
    }

    fn dealloc(self, ptr: *mut Bool, size: Int) {}
}

#[global_allocator]
fn first() -> Bump {
    Bump {}
}

#[global_allocator]
fn second() -> Bump {
    Bump {}
}

fn main() {}
