fn show_fd(r: Result<Int, String>, what: String) {
    match r {
        Result::Ok(v) => println("{}: ok {}", what, v >= 0),
        Result::Err(e) => println("{}: err {}", what, e),
    }
}

fn main() {
    show_fd(tcp_connect("999.1.1.1", 39484), "999.1.1.1")
    show_fd(tcp_connect("1.2.3", 39484), "1.2.3")
    show_fd(tcp_connect("1.2.3.4.5", 39484), "1.2.3.4.5")
    show_fd(tcp_connect("1.2.3.999", 39484), "1.2.3.999")
    show_fd(tcp_connect("1..2", 39484), "1..2")
    show_fd(tcp_connect("1234", 39484), "1234")
    show_fd(tcp_connect("999.", 39484), "999.")
}
