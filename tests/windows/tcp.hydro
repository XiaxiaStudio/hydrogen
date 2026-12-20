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
    match tcp_listen(39480) {
        Result::Ok(l) => {
            println("listen: ok")
            show_fd(tcp_listen(39480), "listen duplicate")
            match tcp_connect("localhost", 39480) {
                Result::Ok(c) => {
                    println("connect localhost: ok")
                    match tcp_accept(l) {
                        Result::Ok(s) => {
                            println("accept: ok")
                            show_unit(tcp_write(c, "hello world"), "write 11")
                            show_str(tcp_read(s, 5), "read 5")
                            show_str(tcp_read(s, 100), "read rest")
                            show_unit(tcp_close(c), "close client")
                            show_str(tcp_read(s, 10), "read eof")
                            show_unit(tcp_write(s, ""), "write empty")
                            show_unit(tcp_close(s), "close server")
                        }
                        Result::Err(e) => println("accept: err {}", e),
                    }
                }
                Result::Err(e) => println("connect localhost: err {}", e),
            }
            show_unit(tcp_close(l), "close listener")
        }
        Result::Err(e) => println("listen: err {}", e),
    }
    match tcp_listen(39480) {
        Result::Ok(l) => {
            println("relisten: ok")
            match tcp_connect("127.0.0.1", 39480) {
                Result::Ok(c) => {
                    println("connect 127.0.0.1: ok")
                    match tcp_accept(l) {
                        Result::Ok(s) => {
                            println("accept2: ok")
                            show_unit(tcp_write(s, "abc"), "write 3")
                            show_str(tcp_read(c, 0), "read zero-max")
                            show_unit(tcp_close(s), "close server2")
                            show_str(tcp_read(c, 5), "read eof2")
                            show_unit(tcp_close(c), "close client2")
                        }
                        Result::Err(e) => println("accept2: err {}", e),
                    }
                }
                Result::Err(e) => println("connect 127.0.0.1: err {}", e),
            }
            show_unit(tcp_close(l), "close listener2")
        }
        Result::Err(e) => println("relisten: err {}", e),
    }
}
