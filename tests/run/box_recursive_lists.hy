// Recursive linked lists through the built-in Box<T>.
//
// `Node` reaches itself only through `Option<Box<Node>>`; the Box cell is a
// single 8-byte heap slot, so the struct layout stays finite while values
// still follow H's deep-clone value semantics.

struct Node { value: Int, next: Option<Box<Node>> }

trait Show { fn show(self) -> String }

impl Show for Int {
    fn show(self) -> String { "Int(" + self.to_string() + ")" }
}

impl Show for Node {
    fn show(self) -> String {
        let tail = match self.next {
            Option::Some(b) => b.show(),
            Option::None => "None",
        }
        "Node(" + self.value.to_string() + ", " + tail + ")"
    }
}

impl <T: Show> Show for Box<T> {
    fn show(self) -> String { "Box<" + self.get().show() + ">" }
}

fn from_array(xs: Array<Int>) -> Option<Box<Node>> {
    var head: Option<Box<Node>> = Option::None
    for i in 0..xs.len() {
        let idx = xs.len() - 1 - i
        head = Option::Some(Box::new(Node { value: xs[idx], next: head }))
    }
    head
}

fn length(head: Option<Box<Node>>) -> Int {
    match head {
        Option::Some(b) => 1 + length(b.get().next),
        Option::None => 0,
    }
}

fn sum(head: Option<Box<Node>>) -> Int {
    match head {
        Option::Some(b) => {
            let n = b.get()
            n.value + sum(n.next)
        }
        Option::None => 0,
    }
}

fn contains(head: Option<Box<Node>>, v: Int) -> Bool {
    match head {
        Option::Some(b) => {
            let n = b.get()
            if n.value == v { true } else { contains(n.next, v) }
        }
        Option::None => false,
    }
}

fn update(head: Option<Box<Node>>, idx: Int, val: Int) -> Option<Box<Node>> {
    match head {
        Option::Some(b) => {
            let n = b.get()
            if idx == 0 {
                Option::Some(Box::new(Node { value: val, next: n.next }))
            } else {
                Option::Some(Box::new(Node { value: n.value, next: update(n.next, idx - 1, val) }))
            }
        }
        Option::None => Option::None,
    }
}

fn first(head: Option<Box<Node>>) -> Option<Int> {
    let b = head?
    Option::Some(b.get().value)
}

fn boxed_value<T>(b: Box<T>) -> T { b.get() }

fn wrap<T>(v: T) -> Box<T> { Box::new(v) }

fn main() {
    let list = from_array( [10, 20, 30, 40])
    println("length={} sum={}", length(list), sum(list))
    println("contains 20={} contains 99={}", contains(list, 20), contains(list, 99))
    println("list={}", list.unwrap())
    println("first={} empty_first={}", first(list).unwrap(), first(Option::None).unwrap_or(-1))
    if let Option::Some(head) = list {
        println("head={} tail_sum={}", head.get().value, sum(head.get().next))
    } else {
        println("empty")
    }
    let updated = update(list, 2, 300)
    println("updated={} old={}", updated.unwrap(), list.unwrap())
    println("eq_same={} eq_diff={}", list == list, list == updated)
    let copy = list
    println("eq_copy={}", list == copy)
    // Mutation through get+set never affects another Box value.
    var cell = Box::new(Node { value: 1, next: Option::None })
    let snapshot = cell
    var node = cell.get()
    node.value = 2
    node.next = Option::Some(Box::new(Node { value: 3, next: Option::None }))
    cell.set(node)
    println("cell={} snapshot={}", cell, snapshot)
    // Nested Box<Box<T>> and Box<String>.
    let nested = Box::new(Box::new("deep"))
    println("nested={} inner={}", nested, nested.get().get())
    // Arrays of Box and filled_array clone each element.
    var boxes = [Box::new(1), Box::new(2), Box::new(3)]
    let boxes_copy = boxes
    boxes[1].set(20)
    println("boxes={} copy={}", boxes, boxes_copy)
    let filled = filled_array(Box::new(Node { value: 7, next: Option::None }), 2)
    println("filled={}", filled)
    // Closures capture Box values by value (deep clone).
    var captured = Box::new(5)
    let reader = || captured.get() + 1
    captured.set(50)
    println("closure={} captured={}", reader(), captured)
    // Generic functions and trait Show for Box<T>.
    println("generic={} {}", boxed_value(wrap(42)), boxed_value(wrap("str")))
    println("show={} {}", wrap(9).show(), Box::new(wrap(8)).show())
    println("box_show={}", list.unwrap().show())
    let strs = [Box::new("a"), Box::new("b")]
    println("strs={} eq={}", strs, strs == [Box::new("a"), Box::new("b")])
}
