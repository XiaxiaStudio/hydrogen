// W0 eprintln: fd 2 maps to GetStdHandle(STD_ERROR_HANDLE).
fn main() {
    println("to stdout")
    eprintln("to stderr")
    eprintln("num={} bool={} str={}", 7, true, "e")
    println("still stdout")
}
