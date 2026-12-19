// dyn Trait basics: dynamic dispatch across concrete types, multiple traits,
// trait default methods, and expected-type-driven coercion at let binding,
// call argument, return, struct field, enum payload, array and Box positions.

trait Show {
    fn show(self) -> String
}

trait Greeter {
    fn name(self) -> String
    fn greet(self) -> String { "Hello, " + self.name() + "!" }
    fn double_greet(self) -> String { self.greet() + self.greet() }
}

trait Tag {
    fn tag(self) -> String
}

trait Counter {
    fn count(self) -> Int
    fn describe(self) -> String { "count=" + str(self.count()) }
}

trait T1 {
    fn label(self) -> String
}

trait T2 {
    fn label(self) -> String
}

struct Dog { name: String, age: Int }
struct Robot { id: Int }
struct Display { item: dyn Show }
enum Color { Red, Green, Blue }
enum Holder { One(dyn Show), None }

impl Show for Dog {
    fn show(self) -> String { self.name + ":" + str(self.age) }
}

impl Greeter for Dog {
    fn name(self) -> String { "Dog " + self.name }
}

impl Tag for Dog {
    fn tag(self) -> String { "dog-tag" }
}

impl T1 for Dog {
    fn label(self) -> String { "T1:" + self.name }
}

impl T2 for Dog {
    fn label(self) -> String { "T2:" + self.name }
}

impl Show for Robot {
    fn show(self) -> String { "R" + str(self.id) }
}

impl Greeter for Robot {
    fn name(self) -> String { "Robot " + str(self.id) }
    fn greet(self) -> String { "Beep " + self.name() }
}

impl Show for Color {
    fn show(self) -> String {
        match self {
            Color::Red => "red",
            Color::Green => "green",
            Color::Blue => "blue",
        }
    }
}

impl Tag for Color {
    fn tag(self) -> String { self.show() + "-color" }
}

impl Show for Int {
    fn show(self) -> String { "int:" + str(self) }
}

impl Greeter for Int {
    fn name(self) -> String { "int:" + str(self) }
}

impl Counter for Int {
    fn count(self) -> Int { self }
}

impl Show for String {
    fn show(self) -> String { self }
}

fn call_show(d: dyn Show) -> String {
    d.show()
}

fn call_greet(g: dyn Greeter) -> String {
    g.double_greet()
}

fn make_greeter(flag: Bool) -> dyn Greeter {
    if flag {
        Dog { name: "Fido", age: 4 }
    } else {
        Robot { id: 9 }
    }
}

fn show_array(items: Array<dyn Show>) -> String {
    var out = ""
    for it in items {
        out = out + "[" + it.show() + "]"
    }
    out
}

fn main() -> Int {
    let d: dyn Show = Dog { name: "Rex", age: 3 }
    let r: dyn Show = Robot { id: 7 }
    let c: dyn Show = Color::Green
    let n: dyn Show = 42
    let s: dyn Show = "str-payload"
    println("{}", d.show())
    println("{}", call_show(r))
    println("{}", call_show(c))
    println("{}", call_show(n))
    println("{}", call_show(s))
    println("{}", d)
    println("{}", r)

    let g: dyn Greeter = Dog { name: "Rex", age: 3 }
    println("{}", g.greet())
    println("{}", call_greet(g))
    let tag: dyn Tag = Dog { name: "Rex", age: 3 }
    println("{}", tag.tag())
    let ctag: dyn Tag = Color::Blue
    println("{}", ctag.tag())
    let rg: dyn Greeter = Robot { id: 7 }
    println("{}", rg.greet())
    println("{}", make_greeter(true).greet())
    println("{}", call_greet(make_greeter(false)))

    let t1: dyn T1 = Dog { name: "Rex", age: 3 }
    let t2: dyn T2 = Dog { name: "Rex", age: 3 }
    println("{} | {}", t1.label(), t2.label())

    let cnt: dyn Counter = 12
    println("{} {}", cnt.count(), cnt.describe())

    println("{}", call_show(Dog { name: "Arg", age: 1 }))
    let disp = Display { item: Dog { name: "Field", age: 2 } }
    println("{}", disp.item.show())
    let holder = Holder::One(Color::Red)
    match holder {
        Holder::One(x) => println("{}", x.show()),
        Holder::None => println("none"),
    }
    let arr: Array<dyn Show> = [Dog { name: "A", age: 1 }, Robot { id: 2 }, Color::Blue, 5]
    println("{}", show_array(arr))
    let opt: Option<dyn Show> = Option::Some(Robot { id: 3 })
    match opt {
        Option::Some(x) => println("{}", x.show()),
        Option::None => println("none"),
    }
    let res: Result<dyn Show, String> = Result::Ok(6)
    match res {
        Result::Ok(x) => println("{}", x.show()),
        Result::Err(e) => println("{}", e),
    }
    let boxed: Box<dyn Show> = Box::new(Dog { name: "Boxed", age: 8 })
    println("{}", boxed.get().show())

    var slot: dyn Show = 1
    println("{}", slot.show())
    slot = Color::Green
    println("{}", slot.show())
    0
}
