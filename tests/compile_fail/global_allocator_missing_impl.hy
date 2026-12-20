struct NotAlloc {
    x: Int,
}

#[global_allocator]
fn make_alloc() -> NotAlloc {
    NotAlloc { x: 1 }
}

fn main() {}
