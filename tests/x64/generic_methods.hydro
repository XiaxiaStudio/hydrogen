// Methods on generic data types: generic impls, instance + associated
// (static) functions, method-level type parameters and trait bounds,
// generic enums, nested generic types and recursive methods.

trait Show {
    fn show(self) -> String
}

impl Show for Int {
    fn show(self) -> String { "I" + str(self) }
}

impl Show for String {
    fn show(self) -> String { "S" + self }
}

struct Box<T> { value: T }
struct Pair<A, B> { a: A, b: B }
struct Big { base: Int }

impl <T> Box<T> {
    fn get(self) -> T { self.value }
    fn set(self, v: T) -> Box<T> { Box { value: v } }
    fn new(v: T) -> Box<T> { Box { value: v } }
    fn map<U>(self, f: fn (T) -> U) -> Box<U> { Box { value: f(self.value) } }
    fn pair_with<V>(self, other: V) -> Pair<T, V> { Pair { a: self.value, b: other } }
    fn make_pair<U>(a: T, b: U) -> Pair<T, U> { Pair { a: a, b: b } }
    fn show_with<U: Show>(self, other: U) -> String { other.show() }
    fn twice(self) -> Pair<T, T> { Pair { a: self.value, b: self.value } }
    fn replace<U>(self, u: U) -> Box<U> { Box { value: u } }
    fn recurse<U: Show>(self, u: U, n: Int) -> String {
        if n == 0 {
            str(self.value) + "/" + u.show()
        } else {
            self.recurse(u, n - 1)
        }
    }
}

impl <A, B> Pair<A, B> {
    fn swap(self) -> Pair<B, A> { Pair { a: self.b, b: self.a } }
    fn first(self) -> A { self.a }
    fn second(self) -> B { self.b }
    fn make(a: A, b: B) -> Pair<A, B> { Pair { a: a, b: b } }
    fn keep_first<C>(self, c: C) -> Pair<A, C> { Pair { a: self.a, b: c } }
}

impl Big {
    fn mix(self, a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Float, i: Float, s: String, arr: Array<Int>) -> String {
        format("{} {} {} {} {} {} {} {} {} {} {} {}", self.base, a, b, c, d, e, f, g, h, i, s, arr)
    }
}

impl Big {
    fn sum8(self, a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int) -> Int {
        self.base + a + b + c + d + e + f + g
    }
}

impl Show for Big {
    fn show(self) -> String { "B" + str(self.base) }
}

enum Tree<T> {
    Leaf(T),
    Empty,
    Node(T, T),
}

impl <T> Tree<T> {
    fn get(self) -> Option<T> {
        match self {
            Tree::Leaf(v) => Option::Some(v),
            Tree::Node(a, _) => Option::Some(a),
            Tree::Empty => Option::None,
        }
    }
    fn leaf(x: T) -> Tree<T> { Tree::Leaf(x) }
    fn pair<U>(x: T, u: U) -> Pair<T, U> { Pair { a: x, b: u } }
}

fn unwrap_tree<T>(t: Tree<T>, d: T) -> T {
    match t {
        Tree::Leaf(v) => v,
        Tree::Node(a, _) => a,
        Tree::Empty => d,
    }
}

struct Nat { n: Int }
impl Nat {
    fn sum_to(self) -> Int {
        if self.n == 0 {
            0
        } else {
            Nat { n: self.n - 1 }.sum_to() + self.n
        }
    }
}

fn relay<T>(v: T) -> Box<T> { Box::new(v) }

fn main() {
    let b = Box { value: 21 }
    println("{} {} {}", b, b.get(), b.set(9).get())
    println("{}", Box::new("made"))
    println("{}", b.map(|x| x * 2).get())
    println("{}", b.map(|x| str(x) + "!").get())
    let p = b.pair_with("hi")
    println("{} {} {}", p, p.a, p.b)
    println("{}", Box::make_pair(1, "x"))
    println("{}", b.show_with(Point { x: 3 }))
    println("{}", b.recurse("u", 2))
    println("{}", b.twice())
    println("{}", b.replace( [7, 8]))
    println("{}", Box { value: Box { value: 5 } }.get().get())
    println("{}", Box { value: [1, 2] }.map(|a| a.len()).get())
    println("{}", b.map(|x| x).get())
    let sw = p.swap()
    println("{} {} {}", sw, sw.first(), sw.second())
    println("{}", Pair::make("k", 4))
    println("{}", p.keep_first(true))
    let big = Big { base: 100 }
    println("{}", big.sum8(1, 2, 3, 4, 5, 6, 7))
    println("{}", big.mix(1, 2, 3, 4, 5, 6, 7, 1.5, 2.5, "x", [9]))
    let t: Tree<Int> = Tree::leaf(5)
    let empty: Tree<String> = Tree::Empty
    println("{} {} {}", t, t.get(), unwrap_tree(t, 0))
    println("{} {}", empty, unwrap_tree(empty, "d"))
    println("{}", Tree::pair(1, "one"))
    println("{}", Tree::Node( [1], [2]).get())
    println("{}", Nat { n: 10 }.sum_to())
    println("{}", relay("r"))
    println("{}", relay(Box { value: 1 }).get().get())
}

struct Point { x: Int }

impl Show for Point {
    fn show(self) -> String { "P" + str(self.x) }
}
