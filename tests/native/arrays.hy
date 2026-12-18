fn sum_arr(a: Array<Int>) -> Int {
    var s = 0
    for x in a { s += x }
    s
}

fn main() {
    let a = [3, 1, 4, 1, 5]
    println("{} {} {}", a.len(), len(a), a[0] + a[4])
    println("{}", sum_arr(a))
    var b: Array<Int> = []
    for i in 0..5 { b.push(i * i) }
    println("{} {} {}", b.len(), b[0], b[4])
    var c = filled_array(7, 4)
    c[2] = 9
    println("{} {} {}", c.len(), c[2], c[3])
    var flags = filled_array(false, 5)
    flags[1] = true
    flags[3] = true
    var t = 0
    for f in flags { if f { t += 1 } }
    println("{} {} {}", flags[0], flags[1], t)
    var names = ["b", "a", "c"]
    names.push("d")
    println("{} {} {}", names[0], names[1], names[3])
    var nums = [5, 2, 9, 1, 7, 3]
    nums.sort()
    println("{} {} {} {}", nums[0], nums[1], nums[2], nums[5])
    var empty: Array<Int> = []
    println("{} {}", empty.len(), empty.is_empty())
    var grid_sum = 0
    for v in [10, 20, 30] { grid_sum += v }
    println("{}", grid_sum)
}
