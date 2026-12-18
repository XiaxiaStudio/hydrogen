// 探针：int()/float() 合法范围内转换（含 Bool/Int/Float 互转）
fn main() {
    println("{} {} {}", int(3.9), int(-3.9), int(0.0))
    println("{} {} {}", int(true), int(false), int(42))
    println("{} {}", float(7) == 7.0, float(-3) == -3.0)
    println("{} {}", 3.9.to_int(), 7.to_string())
}
