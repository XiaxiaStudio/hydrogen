// Traits and static dispatch: generic bounds, generic impls, default and
// overridden methods, `Self`, primitive/enum/struct impls and inherent vs
// trait method selection.

trait Greeter {
    fn name(self) -> String
    fn prefix(self) -> String { "Hello, " }
    fn greet(self) -> String { self.prefix() + self.name() + "!" }
    fn greet_twice(self) -> String { self.greet() + " / " + self.greet() }
    fn same(self) -> Self { self }
    fn intro(self) -> String { self.same().greet() }
    fn combine(self, other: Self) -> String { self.name() + "+" + other.name() }
    fn transform(self, f: fn (String) -> String) -> String { f(self.name()) }
    fn shout(self) -> String {
        let loud = |s: String| s + "!!"
        let me = || self.name()
        loud(me())
    }
}

trait Score {
    fn score(self) -> Int
    fn grade(self) -> String {
        var label = "?"
        if self.score() >= 10 {
            label = "high"
        } else if self.score() > 0 {
            label = "low"
        } else {
            label = "zero"
        }
        let wrap = |s: String| "(" + s + ")"
        return wrap(label)
    }
    fn bucket(self) -> String {
        match self.score() {
            0 => "zero",
            _ => "some",
        }
    }
}

trait Other {
    fn show(self) -> String
}

trait Show {
    fn show(self) -> String
}

trait Tag {
    fn tag(self) -> String
}

struct Person { name: String }
struct Robot { id: Int }

impl Show for Person {
    fn show(self) -> String { "Person:" + self.name }
}

impl Tag for Person {
    fn tag(self) -> String { "person" }
}

impl Greeter for Person {
    fn name(self) -> String { self.name }
}

impl Score for Person {
    fn score(self) -> Int { self.name.len() }
}

impl Greeter for Robot {
    fn name(self) -> String { "R" + str(self.id) }
    fn prefix(self) -> String { "Beep, " }
    fn greet(self) -> String { self.prefix() + self.name() }
}

impl Tag for Robot {
    fn tag(self) -> String { "robot" }
}

enum Color { Red, Green, Blue }

impl Other for Color {
    fn show(self) -> String {
        match self {
            Color::Red => "red",
            Color::Green => "green",
            Color::Blue => "blue",
        }
    }
}

impl Greeter for Color {
    fn name(self) -> String { self.show() }
}

impl Greeter for Int {
    fn name(self) -> String { "int:" + str(self) }
}

impl Score for Int {
    fn score(self) -> Int { self }
}

impl Show for Int {
    fn show(self) -> String { "I" + str(self) }
}

impl Other for Int {
    fn show(self) -> String { "other:" + str(self) }
}

impl Show for String {
    fn show(self) -> String { "S" + self }
}

impl Show for Bool {
    fn show(self) -> String { if self { "yes" } else { "no" } }
}

struct P { x: Int }
impl P {
    fn show(self) -> String { "inherent" }
}
impl Show for P {
    fn show(self) -> String { "trait" }
}
impl Greeter for P {
    fn name(self) -> String { "P" + str(self.x) }
}

struct Wrapper<T> { inner: T }

impl <T: Greeter> Greeter for Wrapper<T> {
    fn name(self) -> String { "wrap(" + self.inner.name() + ")" }
    fn prefix(self) -> String { "[" }
}

impl <T: Show> Show for Wrapper<T> {
    fn show(self) -> String { "W(" + self.inner.show() + ")" }
}

enum Maybe<T> { Just(T), Nothing }

impl <T: Show> Show for Maybe<T> {
    fn show(self) -> String {
        match self {
            Maybe::Just(v) => "just(" + v.show() + ")",
            Maybe::Nothing => "nothing",
        }
    }
}

fn welcome<T: Greeter>(x: T) -> String {
    x.greet() + " | " + x.greet_twice() + " | " + x.intro()
}

fn show_twice<T: Show>(x: T) -> String { x.show() + "/" + x.show() }

fn score_of<T: Score>(x: T) -> String { x.grade() + " " + x.bucket() }

fn welcome_tag < T: Greeter + Tag >(x: T) -> String { x.greet() + "#" + x.tag() }

fn main() {
    let p = Person { name: "Ada" }
    println("{}", p.greet())
    println("{}", p.greet_twice())
    println("{}", p.intro())
    println("{}", p.combine(Person { name: "Bob" }))
    println("{}", p.transform(|s| "<" + s + ">"))
    println("{}", welcome(p))
    println("{}", p.shout())
    println("{}", welcome_tag(p))
    println("{} {}", p.grade(), p.bucket())
    let r = Robot { id: 7 }
    println("{}", r.greet())
    println("{}", welcome(r))
    println("{}", welcome_tag(r))
    let c = Color::Green
    println("{} {}", c.show(), c.greet())
    println("{}", welcome(c))
    println("{}", welcome(5))
    println("{} {}", (12).grade(), (12).bucket())
    println("{} {}", (0).grade(), (0).bucket())
    let w = Wrapper { inner: Person { name: "Zoe" } }
    println("{}", w.shout())
    println("{}", w.greet())
    println("{}", welcome(w))
    let ww = Wrapper { inner: Wrapper { inner: Robot { id: 9 } } }
    println("{}", welcome(ww))
    println("{}", show_twice(w))
    let m: Maybe<Int> = Maybe::Just(4)
    let mn: Maybe<Int> = Maybe::Nothing
    println("{} {} {}", show_twice(m), show_twice(mn), show_twice(Wrapper { inner: "s" }))
    println("{}", show_twice(true))
    println("{}", show_twice(5))
    println("{}", show_twice(P { x: 1 }))
    let pp = P { x: 2 }
    println("{}", pp.show())
    println("{}", show_twice(pp))
    println("{}", score_of(p))
    println("{}", score_of(3))
    println("{}", p.same().name())
    println("{}", w.same().name())
}
