fn main() {
    println("{} {}", [1, 2, 3].slice(0,-1), "abc".slice(0,-1))
    println("{} {}", [1, 2, 3].slice(-5, 2), "abc".slice(-5, 2))
    println("{} {}", [1, 2, 3].slice(2, 100), "abc".slice(2, 100))
    println("{} {}", [1, 2, 3].slice(2, 1), "abc".slice(2, 1))
}
