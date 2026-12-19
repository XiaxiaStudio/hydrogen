fn show_fd(r: Result<Int, String>, what: String) {
    match r {
        Result::Ok(v) => println("{}: ok {}", what, v >= 0),
        Result::Err(e) => println("{}: err {}", what, e),
    }
}

fn main() {
    match tcp_listen(39318) {
        Result::Ok(l) => {
            println("listen: ok")
            show_fd(tcp_connect("v6.mock.test", 39318), "v6.mock.test")
            match tcp_close(l) {
                Result::Ok(_) => println("close listener: ok"),
                Result::Err(e) => println("close listener: err {}", e),
            }
        }
        Result::Err(e) => println("listen: err {}", e),
    }
}
