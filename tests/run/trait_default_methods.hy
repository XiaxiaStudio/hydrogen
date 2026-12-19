// Trait default methods: default bodies, overrides, multiple traits, generic
// bounds, generic impls, Self substitution, struct/enum/primitive impls.

trait Greeter {
    fn name(self) -> String
    fn prefix(self) -> String { "Hello, " }
    fn greet(self) -> String { self.prefix() + self.name() + "!" }
    fn greet_twice(self) -> String { self.greet() + " / " + self.greet() }
    fn same(self) -> Self {
        let copy: Self = self
        copy
    }
    fn intro(self) -> String { self.same().greet() }
    fn combine(self, other: Self) -> String { self.name() + "+" + other.name() }
    fn combine_greet(self, other: Self) -> String {
        self.combine(other) + ":" + other.greet()
    }
}

trait Fancy {
    fn show(self) -> String
    fn decorate(self) -> String { "[" + self.show() + "]" }
    fn double_decorate(self) -> String { self.decorate() + self.decorate() }
}

trait Report {
    fn title(self) -> String
    fn report(self) { println("report: {}", self.title()) }
    fn report_twice(self) {
        self.report()
        self.report()
    }
}

trait Classify {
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

struct Person { name: String }

impl Greeter for Person {
    fn name(self) -> String { self.name }
}

impl Report for Person {
    fn title(self) -> String { "Person " + self.name }
}

impl Classify for Person {
    fn score(self) -> Int { self.name.len() }
}

struct Robot { id: Int }

impl Greeter for Robot {
    fn name(self) -> String { "R" + str(self.id) }
    fn prefix(self) -> String { "Beep, " }
    fn greet(self) -> String { self.prefix() + self.name() }
}

enum Color { Red, Green, Blue }

impl Fancy for Color {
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

impl Report for Color {
    fn title(self) -> String { "Color " + self.show() }
}

impl Greeter for Int {
    fn name(self) -> String { "int:" + str(self) }
}

impl Classify for Int {
    fn score(self) -> Int { self }
}

struct Box<T> { value: T }

impl <T: Greeter> Greeter for Box<T> {
    fn name(self) -> String { "Box(" + self.value.name() + ")" }
}

fn welcome<T: Greeter>(x: T) -> String {
    x.greet() + " | " + x.greet_twice() + " | " + x.intro()
}

fn fancy_twice<T: Fancy>(x: T) -> String {
    x.decorate() + " " + x.double_decorate()
}

fn main() -> Int {
    let p = Person { name: "Ada" }
    println("{}", p.greet())
    println("{}", p.greet_twice())
    println("{}", p.intro())
    println("{}", p.combine(p))
    println("{}", p.combine_greet(Person { name: "Bob" }))
    println("{}", welcome(p))
    println("{} {}", p.grade(), p.bucket())
    p.report_twice()

    let r = Robot { id: 7 }
    println("{}", r.greet())
    println("{}", r.greet_twice())
    println("{}", welcome(r))

    let c = Color::Green
    println("{}", c.decorate())
    println("{}", c.greet())
    println("{}", c.combine_greet(Color::Blue))
    println("{}", fancy_twice(c))
    println("{}", welcome(c))
    c.report()

    println("{}", (5).greet())
    println("{}", (5).intro())
    println("{}", welcome(5))
    println("{} {}", (12).grade(), (12).bucket())
    println("{} {}", (0).grade(), (0).bucket())

    let b = Box { value: Person { name: "Bob" } }
    println("{}", b.greet())
    println("{}", b.combine_greet(Box { value: Person { name: "Zoe" } }))
    println("{}", welcome(b))
    let bb = Box { value: Box { value: Robot { id: 9 } } }
    println("{}", bb.greet())
    println("{}", welcome(bb))
    println("{}", p.same().name())
    0
}
