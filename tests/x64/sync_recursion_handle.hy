// Recursive value types through synchronization handles: Mutex<T> is heap
// indirection, so a struct may contain Mutex<Option<Self>> (and
// Mutex<Array<Self>>); copying the struct copies the handle, not the lock.
struct Node {
    value: Int,
    next: Mutex<Option<Node>>,
}

struct Wrapper {
    items: Mutex<Array<Wrapper>>,
}

fn sum(n: Node) -> Int {
    let nxt = n.next.with(|o| o)
    match nxt {
        Option::Some(x) => n.value + sum(x),
        Option::None => n.value,
    }
}

fn next_value(n: Node) -> Int {
    let nxt = n.next.with(|o| o)
    match nxt {
        Option::Some(x) => x.value,
        Option::None => -1,
    }
}

fn main() {
    let tail = Node { value: 2, next: Mutex::new(Option::None) }
    let mid = Node { value: 1, next: Mutex::new(Option::Some(tail)) }
    let head = Node { value: 0, next: Mutex::new(Option::Some(mid)) }
    println("sum={}", sum(head))
    let head2 = head
    let copy = head2.next.with(|o| o)
    match copy {
        Option::Some(x) => println("copy={} next={}", x.value, next_value(x)),
        Option::None => println("none"),
    }

    // head2 shares the next lock with head: replacing the payload is seen by
    // both, while head2's own `value` field is an independent copy.
    var g = head2.next.lock()
    g.set(Option::Some(Node { value: 9, next: Mutex::new(Option::None) }))
    g.unlock()
    let after = head.next.with(|o| o)
    match after {
        Option::Some(x) => println("shared={} sum={} head2={}", x.value, sum(head), head2.value),
        Option::None => println("none"),
    }

    let empty: Array<Wrapper> = []
    let w = Wrapper { items: Mutex::new(empty) }
    let w2 = w
    let _r = w2.items.with(|a| {
            var b = a
            let inner_cell: Array<Wrapper> = []
            b.push(Wrapper { items: Mutex::new(inner_cell) })
            b
        })
    let len1 = w.items.with(|a| a).len()
    let expanded = w.items.with(|a| {
            var b = a
            let leaf: Array<Wrapper> = []
            b.push(Wrapper { items: Mutex::new(leaf) })
            b
        })
    println("wrapper_len={} expanded={}", len1, expanded.len())
}
