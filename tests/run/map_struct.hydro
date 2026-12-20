struct Point { x: Int, y: Int }

fn main() -> Int {
    var m = Map { "p": Point { x: 1, y: 2 } }
    m["p"].x = 5
    m["p"].y += 3
    println("{}", m["p"])
    let p = m.get("p")
    println("{}", p)
    let missing = m.get("q")
    println("{}", missing)
    var b = Map { true: "yes", false: "no" }
    println("{} {}", b[true], b.get(false))
    var f = Map { 1.5: "x" }
    println("{}", f[1.5])
    0
}
