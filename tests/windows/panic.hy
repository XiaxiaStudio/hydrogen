// W0 panic: "panic: <msg>\n" on stderr and exit code 101.
fn main() {
    println("before panic")
    panic("boom")
}
