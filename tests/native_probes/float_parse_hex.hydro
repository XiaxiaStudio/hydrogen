// 探针：parse_float/float(String) 的 hex-float、次正规 ERANGE 与普通十进制语义（对照 std::stod）
fn main() {
    let hexsub = "0x1p-1074".parse_float().unwrap_or(-1.0)
    let hexmin = "0x1p-1022".parse_float().unwrap_or(-1.0)
    println("basic={} {} {}", "0x1p0".parse_float().unwrap_or(-9.0) == 1.0, "0x1.8p1".parse_float().unwrap_or(-9.0) == 3.0, "0x1.921fb54442d18p+1".parse_float().unwrap_or(-9.0) == PI)
    println("neg_case={} {}", "-0x1.8p1".parse_float().unwrap_or(0.0) == -3.0, "0x1.8P1".parse_float().unwrap_or(0.0) == 3.0)
    println("hex_sub={} {} {}", "0x1p-1074".parse_float().is_some(), hexsub > 0.0, hexmin > hexsub)
    println("dec_sub_none={} min_normal={}", "5e-324".parse_float().is_some(), "2.2250738585072014e-308".parse_float().is_some())
    println("under_over={} {} {}", "1e-400".parse_float().is_some(), "1e400".parse_float().is_some(), "0x1p1024".parse_float().is_some())
    println("bad={} {} {} {}", "0x1p".parse_float().is_some(), "0x".parse_float().is_some(), "0x1p+".parse_float().is_some(), "0x1.8p1x".parse_float().is_some())
    println("builtin={} {} {}", float("0x1.8p1") == 3.0, float("0x1p-1074") > 0.0, float("0x1p-1022") > float("0x1p-1074"))
}
