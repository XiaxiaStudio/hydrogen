// Regression: every tcp_connect resolves from a fresh candidate list, so an
// IPv6-only attempt after an IPv4 connection reports Connection refused.
fn conn(host: String, port: Int) -> String {
    match tcp_connect(host, port) {
        Result::Ok(fd) => {
            tcp_close(fd);
            "ok"
        }
        Result::Err(e) => "err: " + e,
    }
}

fn main() {
    let port = 39486
    match tcp_listen(port) {
        Result::Ok(l) => {
            println("c1 {}", conn("127.0.0.1", port))
            println("c2 {}", conn("[::1]", port))
            println("c3 {}", conn("127.0.0.1", port))
            tcp_close(l);
        }
        Result::Err(e) => println("listen err: {}", e),
    }
}
