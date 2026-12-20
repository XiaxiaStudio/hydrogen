// 探针：浮点取模的符号与精度（-0.0 % 1.0 的符号；5.0 % 0.1 应与 fmod 一致而非 0）
fn main() {
    let nz = -0.0
    println("neg_zero_mod_sign={}", 1.0 / (nz % 1.0) < 0.0)
    println("mod_5_0.1_eq_zero={}", 5.0 % 0.1 == 0.0)
    println("mod_5_0.1_scaled={}", int(1e16 * (5.0 % 0.1)))
    println("mod_1e20_3_eq_zero={}", 1e20 % 3.0 == 0.0)
    println("mod_exact={} {}", 7.5 % 2.5 == 0.0, 5.5 % 0.5 == 0.0)
}
