struct Point { x: Int, y: Int }

fn main() -> Int {
    var grid = [ [1, 2], [3, 4]]
    grid[0][1] = 20
    grid[1].push(5)
    println("grid={}", grid)
    var m = Map { "a": [1, 2], "b": [3] }
    m["a"].push(9)
    m["a"][0] += 10
    m["b"] = [7, 8]
    println("m a={} b={}", m["a"], m["b"])
    var p = Point { x: 1, y: 2 }
    p.x += 5
    var ps = [p, Point { x: 3, y: 4 }]
    ps[0].x = 100
    ps[1].y += 1
    println("ps={}", ps)
    let nested = Map { "k": Map { "x": 1 } }
    println("nested={}", nested["k"]["x"])
    var mm = Map { "k": Map { "x": 1 } }
    mm["k"]["x"] = 5
    mm["k"]["x"] += 2
    println("mm={}", mm["k"]["x"])
    var arr = [1, 2, 3]
    let u = (arr[0] = 9)
    println("assign_expr={} arr={}", u, arr)
    var f = |x: Int| x + 1
    f = |x: Int| x + 10
    println("f={}", f(5))
    var x = 17
    x /= 5
    var y = 17
    y %= 5
    var z = 7.5
    z %= 2.0
    println("div={} mod={} fmod={}", x, y, z)
    println("{{}} {}", 1)
    0
}
