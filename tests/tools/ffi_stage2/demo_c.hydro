extern "C" fn sc_add(a: Int, b: Int) -> Int;
extern "C" fn sc_neg(x: Int) -> Int;
extern "C" fn sc_umul(a: Int, b: Int) -> Int;
extern "C" fn sc_big(x: Int) -> Int;
extern "C" fn sc_strlen(s: String) -> Int;
extern "C" fn sc_scale(x: Float, y: Float) -> Float;
extern "C" fn sc_greeting() -> String;
extern "C" fn sc_is_even(x: Int) -> Bool;
extern "C" fn sc_noop() -> Unit;
extern "C" fn sc_many(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int) -> Int;
extern "C" fn sc_macro_ignored(x: Int) -> Int;
extern "C" fn sc_point_ptr(x: Int) -> Int;
extern "C" fn sc_point_sum(p: Int) -> Int;

fn main() {
    println("add={}", sc_add(-20, 3))
    println("neg={}", sc_neg(7))
    println("umul={}", sc_umul(3000000000, 2))
    println("big={}", sc_big(5000000000))
    println("strlen={}", sc_strlen("hydrogen"))
    println("scale={}", sc_scale(2.5, 4.0))
    println("greeting={}", sc_greeting())
    println("even4={} even5={}", sc_is_even(4), sc_is_even(5))
    sc_noop()
    println("noop=ok")
    println("many={}", sc_many(1, 2, 3, 4, 5, 6))
    println("macro={}", sc_macro_ignored(5))
    let p = sc_point_ptr(20)
    println("point={}", sc_point_sum(p))
}
