// 探针：float(String)/parse_float 的小数、指数、特殊值与非法输入（对照 C++ stod）
fn main() {
    println("{} {} {} {}", float("1.5"), "1.5".parse_float().unwrap_or(-9.0), "0.25".parse_float().unwrap_or(-9.0), "-1.5".parse_float().unwrap_or(-9.0))
    println("{} {} {}", "1e2".parse_float().unwrap_or(-9.0), "1.5e2".parse_float().unwrap_or(-9.0), "1e-2".parse_float().unwrap_or(-9.0))
    println("{} {} {}", "inf".parse_float().unwrap_or(-9.0), "nan".parse_float().unwrap_or(-9.0), "-inf".parse_float().unwrap_or(-9.0))
    println("{} {}", "3.5".parse_float().is_some(), "abc".parse_float().is_some())
    println("{} {}", "3.5".parse_float().unwrap_or(0.0) == 3.5, "1.5".parse_float().unwrap_or(0.0) == 1.5)
    println("{} {} {}", "12.9".parse_int().is_some(), "12".parse_int().unwrap_or(-1), float("7"))
}
