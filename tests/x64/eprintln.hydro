// eprintln writes formatted output to stderr (fd 2) with a trailing newline.
fn helper() {}

fn main() {
    println("to stdout")
    let kinds = "{} {} {} {}"
    eprintln()
    eprintln("single arg")
    eprintln("plain error")
    eprintln("num={} bool={} str={} unit={}", 7, true, "e", helper())
    eprintln(kinds, 1, true, "x", helper())
    let f = "dyn={} {}"
    eprintln(f, "a", 2)
    println("still stdout")
}
