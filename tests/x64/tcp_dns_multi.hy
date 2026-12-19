fn show_fd(r: Result<Int, String>, what: String) {
    match r {
        Result::Ok(v) => println("{}: ok {}", what, v >= 0),
        Result::Err(e) => println("{}: err {}", what, e),
    }
}

fn main() {
    match tcp_listen(39315) {
        Result::Ok(l) => {
            println("listen: ok")
            show_fd(tcp_connect("multi.test", 39315), "multi.test")
            match tcp_close(l) {
                Result::Ok(_) => println("close listener: ok"),
                Result::Err(e) => println("close listener: err {}", e),
            }
        }
        Result::Err(e) => println("listen: err {}", e),
    }
}
