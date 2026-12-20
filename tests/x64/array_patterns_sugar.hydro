struct Item {
    value: Int,
    tags: Array<Int>,
}

fn main() {
    let xs = [1, 2, 3, 4, 5]
    if let [first, second,..rest] = xs {
        println("iflet {} {} {} {}", first, second, rest.len(), rest)
    } else {
        println("iflet no")
    }
    if let [a, b, c, d, e, f] = xs {
        println("unexpected")
    } else {
        println("iflet miss")
    }
    var lists: Array<Array<Int>> = [ [10, 11], [20], [30, 31, 32]]
    var i = 0
    while let [head,..tail] = lists[i] {
        println("while {} {} {}", head, tail, i)
        i += 1
        if i == lists.len() {
            break
        }
    }
    // Matching does not consume or mutate the scrutinee, and bindings are
    // deep clones: mutating the source elements afterwards leaves `first`
    // and `rest` unchanged.
    var items = [Item { value: 1, tags: [1, 2] }, Item { value: 2, tags: [3] }]
    let summary = match items {
        [first,..rest] => {
            items[0].value = 99
            items[0].tags.push(7)
            format("{} {} {} {}", first, rest, items[0].value, items[0].tags)
        }
        _ => "",
    }
    println("{}", summary)
    var nested = [ [1, 2], [3, 4, 5]]
    let snapshot = match nested {
        [..all] => {
            nested[0].push(9)
            format("all={} nested={}", all, nested)
        }
    }
    println("{}", snapshot)
    // The rest binding is an Array<T> snapshot of the middle slice.
    var ys = [1, 2, 3]
    let middle = match ys {
        [h,..mid, t] => {
            ys.push(4)
            format("{} {} {} {}", h, mid, t, ys)
        }
        _ => "",
    }
    println("{}", middle)
    // Guards run after bindings; or-patterns and literal/range element
    // patterns combine with rest patterns.
    let g = match [2, 4] {
        [a, b] if a + b == 6 => a * b,
        _ => 0,
    }
    println("{}", g)
    let h = match [2, 4, 5] {
        [1 | 2, 3..=4, last] => last,
        _ => -1,
    }
    println("{}", h)
}
