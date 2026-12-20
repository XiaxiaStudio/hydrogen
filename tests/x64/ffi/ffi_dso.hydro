extern "C" fn hf_add(a: Int, b: Int) -> Int;
extern "C" fn hf_neg(x: Int) -> Int;
extern "C" fn hf_umul(a: Int, b: Int) -> Int;
extern "C" fn hf_big(x: Int) -> Int;
extern "C" fn hf_strlen(s: String) -> Int;
extern "C" fn hf_greeting() -> String;
extern "C" fn hf_null_cstr() -> String;
extern "C" fn hf_is_even(x: Int) -> Bool;
extern "C" fn hf_truthy() -> Bool;
extern "C" fn hf_lowzero() -> Bool;
extern "C" fn hf_noop() -> Unit;
extern "C" fn hf_scale(x: Float, y: Float) -> Float;
extern "C" fn hf_mix(a: Int, x: Float, b: Int, y: Float) -> Float;
extern "C" fn hf_sum6(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int) -> Int;
extern "C" fn hf_sum10(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int, j: Int) -> Int;
extern "C" fn hf_sum9d(a: Float, b: Float, c: Float, d: Float, e: Float, f: Float, g: Float, h: Float, i: Float) -> Float;
extern "C" fn hf_mix_stack(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, x1: Float, x2: Float, x3: Float, x4: Float, x5: Float, x6: Float, x7: Float, x8: Float, x9: Float) -> Float;

fn main() {
    println("add={}", hf_add(-20, 3))
    println("neg={}", hf_neg(7))
    println("umul={}", hf_umul(3000000000, 2))
    println("big={}", hf_big(5000000000))
    println("strlen={}", hf_strlen("hydrogen"))
    let cat = "ab" + "cd"
    println("catlen={} utf8={}", hf_strlen(cat), hf_strlen("héllo"))
    println("greeting={}", hf_greeting())
    println("null=[{}]", hf_null_cstr())
    println("even4={} even5={}", hf_is_even(4), hf_is_even(5))
    println("truthy={} lowzero={}", hf_truthy(), hf_lowzero())
    hf_noop()
    println("noop=ok")
    println("scale={} mix={}", hf_scale(2.5, 4.0), hf_mix(3, 2.5, 4, 0.5))
    println("sum6={} sum10={}", hf_sum6(1, 2, 3, 4, 5, 6), hf_sum10(1, 2, 3, 4, 5, 6, 7, 8, 9, 10))
    println("sum9d={}", hf_sum9d(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0))
    println("mixstack={}", hf_mix_stack(1, 2, 3, 4, 5, 6, 7, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0))
}
