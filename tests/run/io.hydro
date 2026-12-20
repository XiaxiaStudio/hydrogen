fn main() -> Int {
    let a = args()
    println("argc={} arg1={}", a.len(), a[1])
    let w = write_file(".hydrogen/io_test.txt", "hello hydrogen\n")
    match w {
        Result::Ok(_) => println("write ok"),
        Result::Err(e) => println("write error: {}", e),
    }
    let r = read_file(".hydrogen/io_test.txt")
    match r {
        Result::Ok(s) => println("read: {}", s.trim()),
        Result::Err(e) => println("read error: {}", e),
    }
    let missing = read_file(".hydrogen/definitely_missing_file.txt")
    println("missing is_err={}", missing.is_err())
    let line = read_line()
    println("line={}", line)
    let e = env("HYDROGEN_TEST_ENV")
    println("env={}", e)
    0
}
