// Binary trees through the built-in Box<T> (`Option<Box<Tree>>` children).

struct Tree { value: Int, left: Option<Box<Tree>>, right: Option<Box<Tree>> }

fn leaf(v: Int) -> Option<Box<Tree>> {
    Option::Some(Box::new(Tree { value: v, left: Option::None, right: Option::None }))
}

fn insert(t: Option<Box<Tree>>, v: Int) -> Option<Box<Tree>> {
    match t {
        Option::None => leaf(v),
        Option::Some(b) => {
            let n = b.get()
            if v < n.value {
                Option::Some(Box::new(Tree { value: n.value, left: insert(n.left, v), right: n.right }))
            } else if v > n.value {
                Option::Some(Box::new(Tree { value: n.value, left: n.left, right: insert(n.right, v) }))
            } else {
                Option::Some(Box::new(n))
            }
        }
    }
}

fn size(t: Option<Box<Tree>>) -> Int {
    match t {
        Option::Some(b) => {
            let n = b.get()
            1 + size(n.left) + size(n.right)
        }
        Option::None => 0,
    }
}

fn sum(t: Option<Box<Tree>>) -> Int {
    match t {
        Option::Some(b) => {
            let n = b.get()
            n.value + sum(n.left) + sum(n.right)
        }
        Option::None => 0,
    }
}

fn depth(t: Option<Box<Tree>>) -> Int {
    match t {
        Option::Some(b) => {
            let n = b.get()
            let l = depth(n.left)
            let r = depth(n.right)
            1 + (if l > r { l } else { r })
        }
        Option::None => 0,
    }
}

fn contains(t: Option<Box<Tree>>, v: Int) -> Bool {
    match t {
        Option::Some(b) => {
            let n = b.get()
            if v == n.value { true }
            else if v < n.value { contains(n.left, v) }
            else { contains(n.right, v) }
        }
        Option::None => false,
    }
}

fn inorder(t: Option<Box<Tree>>) -> Array<Int> {
    var out: Array<Int> = []
    match t {
        Option::Some(b) => {
            let n = b.get()
            for x in inorder(n.left) { out.push(x) }
            out.push(n.value)
            for x in inorder(n.right) { out.push(x) }
        }
        Option::None => {}
    }
    out
}

fn find(t: Option<Box<Tree>>, v: Int) -> Option<Box<Tree>> {
    let b = t?
    let n = b.get()
    if n.value == v { Option::Some(Box::new(n)) }
    else if v < n.value { find(n.left, v) }
    else { find(n.right, v) }
}

struct Pair<T> { left: Box<T>, right: Box<T> }

fn swap_pair<T>(p: Pair<T>) -> Pair<T> {
    Pair { left: p.right, right: p.left }
}

fn main() {
    var tree: Option<Box<Tree>> = Option::None
    for v in [8, 3, 10, 1, 6, 14, 4, 7, 13] {
        tree = insert(tree, v)
    }
    println("size={} sum={} depth={}", size(tree), sum(tree), depth(tree))
    println("inorder={}", inorder(tree))
    println("contains 6={} contains 9={}", contains(tree, 6), contains(tree, 9))
    if let Option::Some(root) = tree {
        println("root={} left={} right={}", root.get().value, root.get().left.unwrap().get().value,
            root.get().right.unwrap().get().value)
        println("tree={}", root)
    }
    println("find 7={} find 9={}", find(tree, 7).unwrap().get().value, find(tree, 9).is_none())
    let copy = tree
    println("eq_copy={} eq_other={}", tree == copy, tree == insert(tree, 99))
    // Box<Option<Box<Tree>>>: nest the optional child in a Box as well.
    let wrapped: Box<Option<Box<Tree>>> = Box::new(tree)
    let inner = wrapped.get()
    println("wrapped_some={} wrapped_size={}", inner.is_some(), size(inner))
    println("wrapped={}", wrapped)
    // Arrays of Option<Box<Tree>>.
    let forest: Array<Option<Box<Tree>>> = [leaf(1), Option::None, insert(Option::None, 2)]
    println("forest_sizes={} {} {}", size(forest[0]), size(forest[1]), size(forest[2]))
    // Generic struct with Box fields, cloned and swapped by value.
    let pair = Pair { left: Box::new("left"), right: Box::new("right") }
    let swapped = swap_pair(pair)
    println("pair={} swapped={}", pair, swapped)
    // Box<Box<Tree>> and mutation through get/set.
    var bb = Box::new(leaf(5).unwrap())
    let before = bb
    var inner_tree = bb.get().get()
    inner_tree.value = 55
    bb.set(Box::new(inner_tree))
    println("bb_value={} before_value={} eq={}", bb.get().get().value, before.get().get().value,
        bb == Box::new(Box::new(Tree { value: 55, left: Option::None, right: Option::None })))
}
