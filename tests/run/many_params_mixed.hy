struct Counter { base: Int }

impl Counter {
    fn total(self, a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int,
        j: Int) -> Int {
        self.base + a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10
    }

    fn fmix(self, x: Float, a: Int, y: Float, b: Int, z: Float, c: Int, w: Float, d: Int,
        v: Float, e: Int, u: Float, f: Int, t: Float, g: Int, s: Float, h: Int, r: Float, i: Int,
        q: Float) -> Float {
        float(self.base + a + b + c + d + e + f + g + h + i) + x + y + z + w + v + u + t + s + r +
            q
    }

    fn create(base: Int, a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int,
        i: Int) -> Counter {
        Counter { base: base + a + b + c + d + e + f + g + h + i }
    }
}

fn sum10f(a: Float, b: Float, c: Float, d: Float, e: Float, f: Float, g: Float, h: Float, i: Float,
    j: Float) -> Float {
    a + b + c + d + e + f + g + h + i + j
}

fn mix_float(a: Int, p: Float, b: Int, q: Float, c: Int, r: Float, d: Int, s: Float, e: Int,
    t: Float, f: Int, u: Float, g: Int, v: Float, h: Int, w: Float, i: Int, x: Float,
    y: Float) -> Float {
    float(a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9) + p * 100.0 +
        q * 200.0 + r * 300.0 + s * 400.0 + t * 500.0 + u * 600.0 + v * 700.0 + w * 800.0 +
        x * 900.0 + y * 1000.0
}

fn apply10(f: fn (Int, Int, Int, Int, Int, Int, Int, Int, Int, Int) -> Int) -> Int {
    f(1, 2, 3, 4, 5, 6, 7, 8, 9, 10)
}

fn apply10f(f: fn (Float, Float, Float, Float, Float, Float, Float, Float, Float, Float) -> Float) -> Float {
    f(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0)
}

fn main() -> Int {
    println("sum10f={}", sum10f(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0))
    println("mix_float={}", mix_float(1, 1.0, 2, 1.0, 3, 1.0, 4, 1.0, 5, 1.0, 6, 1.0, 7, 1.0, 8,
        1.0, 9, 1.0, 1.0))
    let c = Counter { base: 100 }
    println("method={}", c.total(1, 2, 3, 4, 5, 6, 7, 8, 9, 10))
    println("method_fmix={}", c.fmix(1.0, 1, 1.0, 2, 1.0, 3, 1.0, 4, 1.0, 5, 1.0, 6, 1.0, 7, 1.0,
        8, 1.0, 9, 1.0))
    println("static={}", Counter::create(0, 1, 2, 3, 4, 5, 6, 7, 8, 9).base)
    let base = 1000
    let lam10: fn (Int, Int, Int, Int, Int, Int, Int, Int, Int, Int) -> Int =
        |a, b, c, d, e, f, g, h, i, j| base + a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 +
        h * 8 + i * 9 + j * 10
    println("lambda={}", apply10(lam10))
    println("lambda_direct={}", lam10(10, 9, 8, 7, 6, 5, 4, 3, 2, 1))
    let lam10f: fn (Float, Float, Float, Float, Float, Float, Float, Float, Float, Float) -> Float =
        |a, b, c, d, e, f, g, h, i, j| a + b + c + d + e + f + g + h + i + j
    println("lambda_f={}", apply10f(lam10f))
    0
}
