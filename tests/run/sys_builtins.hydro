fn main() {
    let t0 = monotonic_ms()
    sleep_ms(30)
    let t1 = monotonic_ms()
    println("slept={}", t1 - t0 >= 25)
    println("now_positive={}", now_ms() > 1700000000000)
    match exec("echo", ["hello", "hydrogen"]) {
        Result::Ok(out) => println("exec_ok={}", out.trim()),
        Result::Err(e) => println("exec_err={}", e),
    }
    match exec("/bin/false", []) {
        Result::Ok(_) => println("unexpected"),
        Result::Err(e) => println("false_err={}", e),
    }
    match exec("echo", ["one", "two", "three"]) {
        Result::Ok(out) => {
            let parts = out.trim().split(" ")
            println("parts={} first={} last={}", parts.len(), parts[0], parts[2])
        }
        Result::Err(e) => println("err={}", e),
    }
}
