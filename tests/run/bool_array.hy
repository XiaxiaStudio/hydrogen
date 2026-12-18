fn main() -> Int {
    var flags = [true, false, true, false]
    println("flags={} len={} at={}", flags, flags.len(), flags[1])
    flags[1] = true
    flags[0] = false
    flags.push(true)
    let popped = flags.pop()
    let mapped = flags.map(|b| !b)
    let filtered = flags.filter(|b| b)
    let found = flags.find(|b| b)
    println("flags={} pop={} mapped={} filtered={} found={} any={} all={} contains={}",
        flags, popped, mapped, filtered, found, flags.any(|b| b), flags.all(|b| b), flags.contains(true))
    println("first={} last={} slice={}", flags.first(), flags.last(), flags.slice(1, 3))
    for b in flags {
        print("{} ", b)
    }
    println()
    let opt: Option<Bool> = Option::Some(true)
    println("{} {} {}", opt, str(true), (false).to_string())
    var arr2 = [true]
    arr2.insert(0, false)
    println("arr2={} eq={}", arr2, arr2 == [false, true])
    0
}
