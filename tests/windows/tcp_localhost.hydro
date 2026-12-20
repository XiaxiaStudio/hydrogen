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

fn roundtrip(l: Int, host: String, label: String) {
    match tcp_connect(host, 39485) {
        Result::Ok(c) => {
            println("connect {}: ok", label)
            match tcp_accept(l) {
                Result::Ok(s) => {
                    println("accept {}: ok", label)
                    show_unit(tcp_write(c, "hi"), "write")
                    show_str(tcp_read(s, 2), "read")
                    show_unit(tcp_close(c), "close client")
                    show_unit(tcp_close(s), "close server")
                }
                Result::Err(e) => println("accept {}: err {}", label, e),
            }
        }
        Result::Err(e) => println("connect {}: err {}", label, e),
    }
}

fn main() {
    match tcp_listen(39485) {
        Result::Ok(l) => {
            println("listen: ok")
            roundtrip(l, "localhost", "localhost")
            roundtrip(l, "LOCALHOST", "LOCALHOST")
            roundtrip(l, "localhost.", "localhost dot")
            roundtrip(l, "127.0.0.1", "127.0.0.1")
            show_unit(tcp_close(l), "close listener")
        }
        Result::Err(e) => println("listen: err {}", e),
    }
    show_fd(tcp_connect("localhost", 39485), "refused localhost")
    show_fd(tcp_connect("LOCALHOST", 39485), "refused LOCALHOST")
    show_fd(tcp_connect("localhost.", 39485), "refused localhost dot")
    show_fd(tcp_connect("127.0.0.1", 39485), "refused 127.0.0.1")
}
