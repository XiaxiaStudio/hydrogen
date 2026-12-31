// Regression: each tcp_connect resolves from a fresh candidate list.  The
// ARM64 resolver workspace lives in a reused stack frame; stale candidates
// from an earlier call used to survive and could satisfy a later hostname/
// IPv6-only connect (here [::1] wrongly connecting to the earlier IPv4
// candidate).  Both backends must report the IPv6-only attempt as refused.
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
    let port = 39417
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
