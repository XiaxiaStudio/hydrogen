fn main() {
    match tcp_listen(39320) {
        Result::Ok(l) => {
            match tcp_connect("127.0.0.1", 39320) {
                Result::Ok(c) => {
                    match tcp_accept(l) {
                        Result::Ok(s) => {
                            let payload: String = "0123456789abcdef".repeat(2048)
                            match tcp_write(c, payload) {
                                Result::Ok(_) => println("write ok"),
                                Result::Err(e) => println("write err {}", e),
                            }
                            match tcp_close(c) {
                                Result::Ok(_) => println("close c ok"),
                                Result::Err(e) => println("close c err {}", e),
                            }
                            var got = ""
                            var done = false
                            while !done {
                                match tcp_read(s, 4096) {
                                    Result::Ok(d) => {
                                        if d.len() == 0 {
                                            done = true
                                        } else {
                                            got = got + d
                                        }
                                    }
                                    Result::Err(e) => {
                                        println("read err {}", e)
                                        done = true
                                    }
                                }
                            }
                            println("len={}", got.len())
                            println("eq={}", got == payload)
                            match tcp_read(s, 10) {
                                Result::Ok(d) => println("eof len={}", d.len()),
                                Result::Err(e) => println("eof err {}", e),
                            }
                            match tcp_close(s) {
                                Result::Ok(_) => println("close s ok"),
                                Result::Err(e) => println("close s err {}", e),
                            }
                        }
                        Result::Err(e) => println("accept err {}", e),
                    }
                }
                Result::Err(e) => println("connect err {}", e),
            }
            match tcp_close(l) {
                Result::Ok(_) => println("close l ok"),
                Result::Err(e) => println("close l err {}", e),
            }
        }
        Result::Err(e) => println("listen err {}", e),
    }
}
