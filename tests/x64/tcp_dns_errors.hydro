fn show_fd(r: Result<Int, String>, what: String) {
    match r {
        Result::Ok(v) => println("{}: ok {}", what, v >= 0),
        Result::Err(e) => println("{}: err {}", what, e),
    }
}

fn main() {
    show_fd(tcp_connect("nxdomain.test", 39319), "nxdomain.test")
    show_fd(tcp_connect("unknown.test", 39319), "unknown.test")
    show_fd(tcp_connect("badreply.test", 39319), "badreply.test")
}
