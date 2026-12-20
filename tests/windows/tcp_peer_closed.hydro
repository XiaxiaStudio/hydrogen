fn showu(r: Result<Unit, String>, what: String) {
    match r {
        Result::Ok(_) => println("{}: ok", what),
        Result::Err(e) => println("{}: err {}", what, e),
    }
}
fn shows(r: Result<String, String>, what: String) {
    match r {
        Result::Ok(v) => println("{}: ok len={}", what, v.len()),
        Result::Err(e) => println("{}: err {}", what, e),
    }
}
fn main() {
    match tcp_listen(39482) {
        Result::Ok(l) => {
            match tcp_connect("127.0.0.1", 39482) {
                Result::Ok(c) => {
                    match tcp_accept(l) {
                        Result::Ok(s) => {
                            match tcp_close(s) {
                                Result::Ok(_) => println("close s: ok"),
                                Result::Err(e) => println("close s: err {}", e),
                            }
                            showu(tcp_write(c, "abc"), "write1")
                            shows(tcp_read(c, 10), "read1")
                            showu(tcp_write(c, "def"), "write2")
                            showu(tcp_write(c, "ghi"), "write3")
                            shows(tcp_read(c, 10), "read2")
                            showu(tcp_close(c), "close c")
                        }
                        Result::Err(e) => println("accept err {}", e),
                    }
                }
                Result::Err(e) => println("connect err {}", e),
            }
            match tcp_close(l) {
                Result::Ok(_) => println("close l: ok"),
                Result::Err(e) => println("close l: err {}", e),
            }
        }
        Result::Err(e) => println("listen err {}", e),
    }
}
