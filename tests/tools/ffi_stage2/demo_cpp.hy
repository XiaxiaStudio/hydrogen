extern "C" fn scpp_add(a: Int, b: Int) -> Int;
extern "C" fn scpp_neg(x: Int) -> Int;
extern "C" fn scpp_scale(x: Int) -> Int;
extern "C" fn scpp_str_len(s: String) -> Int;
extern "C" fn scpp_catch(x: Int) -> Int;
extern "C" fn scpp_is_positive(x: Int) -> Bool;
extern "C" fn scpp_null_str() -> String;

fn main() {
    println("add={}", scpp_add(20, 22))
    println("neg={}", scpp_neg(7))
    println("scale={}", scpp_scale(7))
    println("strlen={}", scpp_str_len("hydrogen"))
    println("catch={}", scpp_catch(-5))
    println("pos1={} pos0={}", scpp_is_positive(1), scpp_is_positive(0))
    println("null=[{}]", scpp_null_str())
}
