// Iterator values follow H value semantics: copies are independent snapshots.
struct Holder { it: Iterator<Int>, name: String }
struct Boxed<T> { items: Array<T> }

trait Show { fn show(self) -> String }
impl Show for Int { fn show(self) -> String { "i" + str(self) } }
struct Dog { name: String }
impl Show for Dog { fn show(self) -> String { "dog:" + self.name } }

fn show_all<T: Show>(it: Iterator<T>) -> Array<String> { it.map(|x| x.show()).collect() }
fn map_generic<T, U>(it: Iterator<T>, f: (T) -> U) -> Iterator<U> { it.map(f) }
fn collect_generic<T>(it: Iterator<T>) -> Array<T> { it.collect() }
fn filter_generic<T>(it: Iterator<T>, f: (T) -> Bool) -> Iterator<T> { it.filter(f) }
fn chain3<T>(a: Iterator<T>, b: Iterator<T>, c: Iterator<T>) -> Iterator<T> { a.chain(b).chain(c) }
fn make_iter(n: Int) -> Iterator<Int> { (0..n).iter().map(|x| x + 1) }
fn first_of(it: Iterator<Int>) -> Option<Int> {
    for x in it { return Option::Some(x) }
    Option::None
}

fn main() {
    // copies are independent state machines
    var it = [1, 2, 3].iter()
    var copy = it
    println("{} {}", it.next().unwrap(), copy.next().unwrap())
    println("{} {}", it.next().unwrap(), copy.next().unwrap())
    println("{} {}", it.collect(), copy.collect())

    // adapters snapshot the receiver
    var base = (0..3).iter()
    let mapped = base.map(|x| x * 10)
    println("{} {}", mapped.collect(), base.collect())

    // struct fields clone deeply
    var h = Holder { it: (0..5).iter(), name: "h" }
    var hcopy = h
    println("{} {}", h.it.next().unwrap(), hcopy.it.next().unwrap())
    println("{} {}", h.it.next().unwrap(), hcopy.it.next().unwrap())

    // arrays of iterators clone elementwise; assignment replaces one element
    var holders: Array<Iterator<Int>> = [ [1, 2].iter(), [3, 4].iter()]
    var holders_copy = holders
    println("{} {} {}", holders[0].next().unwrap(), holders[1].next().unwrap(), holders_copy[0].next().unwrap())
    holders[0] = [9].iter()
    println("{} {}", holders[0].next().unwrap(), holders_copy[0].next().unwrap())

    // Option<Iterator<T>> clones its payload
    var opt: Option<Iterator<Int>> = Option::Some( (10..12).iter())
    let opt_copy = opt
    match opt {
        Option::Some(state) => {
            var t = state
            println("opt {}", t.next().unwrap())
        },
        Option::None => println("none"),
    }
    match opt_copy {
        Option::Some(state) => {
            var t = state
            println("optc {}", t.next().unwrap())
        },
        Option::None => println("none"),
    }

    // IterPair / Indexed are ordinary structs (field access, patterns, equality)
    let pairs = [1, 2].iter().zip( ["a", "b"].iter()).collect()
    match pairs[1] {
        IterPair { first, second } => println("pair {} {}", first, second),
    }
    println("{}", pairs[0] == IterPair { first: 1, second: "a" })
    let idx = [7, 8].iter().enumerate().collect()
    match idx[0] {
        Indexed { index, value } => println("idx {} {}", index, value),
    }
    println("{}", idx[1].index + idx[1].value)

    // generic functions, generic structs, iterator returns and passing
    println("{}", collect_generic(map_generic( [1, 2, 3].iter(), |x| x * 2)))
    println("{}", collect_generic(filter_generic( [1, 2, 3, 4].iter(), |x| x % 2 == 0)))
    println("{}", collect_generic(chain3( [1].iter(), [2, 3].iter(), [4].iter())))
    println("{}", make_iter(3).collect())
    println("{}", first_of(make_iter(3)).unwrap())
    let b = Boxed { items: [1, 2] }
    println("{}", b.items.iter().map(|x| x + 1).collect())

    // into_iter aliases (values are copied, so iter == into_iter)
    println("{}", [1, 2].iter().into_iter().into_iter().collect())
    println("{}", [3, 4].into_iter().map(|x| x + 1).collect())
    println("{}", "xy".into_iter().collect())
    println("{}", (0..3).into_iter().collect())
    let m = Map { "k": 5 }
    println("{}", m.into_iter().map(|p| p.first + str(p.second)).collect())

    // closures captured by adapters are copied as pointers; deep clone copies
    // the child iterator state around them
    let bump = |x: Int| x + 1
    var it1 = [1, 2].iter().map(bump)
    var it2 = it1
    println("{} {}", it1.next().unwrap(), it2.next().unwrap())
    println("{} {}", it1.next().unwrap(), it2.next().unwrap())
    println("{} {}", it1.next().is_none(), it2.next().is_none())

    // trait-bounded generic functions over Iterator<T>
    println("{}", show_all( [1, 2].iter()))
    println("{}", show_all( [Dog { name: "a" }, Dog { name: "b" }].iter()))

    // closures may capture an iterator and iterate snapshot copies of it
    let captured = (0..3).iter()
    let sum_captured = || {
        var total = 0
        for x in captured {
            total = total + x
        }
        total
    }
    println("captured {} {}", sum_captured(), sum_captured())

    // aggregate elements are cloned out of the iterator's state
    let nested = [ [1, 2], [3]]
    var flat_copy = nested.iter().collect()
    flat_copy[0].push(9)
    println("{} {}", nested, flat_copy)
    let m2 = Map { "a": [1, 2], "b": [3] }
    var mvals = m2.values_iter().collect()
    mvals[0].push(7)
    println("{} {}", m2, mvals)
}
