fn show_fd(r: Result<Int, String>, what: String) {
    match r {
        Result::Ok(v) => println("{}: ok {}", what, v >= 0),
        Result::Err(e) => println("{}: err {}", what, e),
    }
}

fn main() {
    match tcp_listen(39313) {
        Result::Ok(l) => {
            println("listen: ok")
            show_fd(tcp_connect("a.mock.test", 39313), "a.mock.test")
            show_fd(tcp_connect("MOCK.TEST.", 39313), "MOCK.TEST.")
            match tcp_close(l) {
                Result::Ok(_) => println("close listener: ok"),
                Result::Err(e) => println("close listener: err {}", e),
            }
        }
        Result::Err(e) => println("listen: err {}", e),
    }
}
