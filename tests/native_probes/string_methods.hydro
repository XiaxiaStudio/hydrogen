// 探针：String 内建方法（trim/split/contains/starts_with/ends_with/replace/大小写/chars/repeat/slice/parse）
fn main() {
    let s = "  Hello World  "
    let t = "hello,world,again"
    println("trim=[{}] len={}", s.trim(), s.trim().len())
    println("contains={} starts={} ends={}", s.contains("World"), s.trim().starts_with("Hello"), s.trim().ends_with("World"))
    println("replace={}", s.trim().replace(" ", "_"))
    println("upper={} lower={}", "AbC".to_upper(), "AbC".to_lower())
    println("split={} {}", t.split(",").len(), t.split(",")[1])
    println("chars={} {}", "abc".chars().len(), "abc".chars()[2])
    println("repeat={} {}", "ab".repeat(3), "ab".repeat(0).len())
    println("slice={}", "abcdef".slice(1, 4))
    println("parse={} {}", "42".parse_int().unwrap_or(-1), "3.5".parse_float().unwrap_or(0.0) == 3.5)
}
