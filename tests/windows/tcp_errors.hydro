fn show_fd(r: Result<Int, String>, what: String) {
    match r {
        Result::Ok(v) => println("{}: ok {}", what, v >= 0),
        Result::Err(e) => println("{}: err {}", what, e),
    }
}

fn show_unit(r: Result<Unit, String>, what: String) {
    match r {
        Result::Ok(_) => println("{}: ok", what),
        Result::Err(e) => println("{}: err {}", what, e),
    }
}

fn show_str(r: Result<String, String>, what: String) {
    match r {
        Result::Ok(v) => println("{}: ok [{}]", what, v),
        Result::Err(e) => println("{}: err {}", what, e),
    }
}

fn main() {
    show_fd(tcp_listen(-1), "listen negative")
    show_fd(tcp_listen(65536), "listen too big")
    show_fd(tcp_connect("127.0.0.1",-1), "connect negative port")
    show_fd(tcp_connect("127.0.0.1", 65536), "connect too-big port")
    show_fd(tcp_connect("127.0.0.1", 39483), "connect refused ipv4")
    show_fd(tcp_connect("localhost", 39483), "connect refused localhost")
    show_fd(tcp_connect("localhost.", 39483), "connect refused localhost dot")
    show_fd(tcp_connect("LOCALHOST", 39483), "connect refused LOCALHOST")
    show_fd(tcp_connect("::1", 39483), "connect refused ipv6")
    show_fd(tcp_connect("[::1]", 39483), "connect refused bracket ipv6")
    show_fd(tcp_connect("0:0:0:0:0:0:0:1", 39483), "connect refused full ipv6")
    show_fd(tcp_connect("::ffff:127.0.0.1", 39483), "connect refused mapped ipv6")
    show_fd(tcp_connect("bad host", 39483), "connect host with space")
    show_fd(tcp_connect("", 39483), "connect empty host")
    show_fd(tcp_connect("::g", 39483), "connect bad ipv6 digit")
    show_fd(tcp_connect("1::2::3", 39483), "connect double double-colon")
    show_fd(tcp_connect("[::1", 39483), "connect unclosed bracket")
    show_fd(tcp_connect("[127.0.0.1]", 39483), "connect bracket ipv4")
    show_fd(tcp_connect("1234", 39483), "connect numeric host")
    match tcp_listen(39483) {
        Result::Ok(l) => {
            println("listen: ok")
            show_fd(tcp_listen(39483), "listen duplicate")
            show_unit(tcp_close(l), "close listener")
            show_fd(tcp_accept(l), "accept closed")
            show_unit(tcp_write(l, "x"), "write closed")
            show_str(tcp_read(l, 4), "read closed")
            show_unit(tcp_close(l), "close closed")
        }
        Result::Err(e) => println("listen: err {}", e),
    }
    show_fd(tcp_accept(999), "accept bad fd")
    show_unit(tcp_write(999, "x"), "write bad fd")
    show_str(tcp_read(999, 4), "read bad fd")
    show_unit(tcp_close(999), "close bad fd")
}
