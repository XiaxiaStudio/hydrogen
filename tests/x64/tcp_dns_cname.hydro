fn show_fd(r: Result<Int, String>, what: String) {
    match r {
        Result::Ok(v) => println("{}: ok {}", what, v >= 0),
        Result::Err(e) => println("{}: err {}", what, e),
    }
}

fn main() {
    match tcp_listen(39314) {
        Result::Ok(l) => {
            println("listen: ok")
            show_fd(tcp_connect("cname.test", 39314), "cname.test")
            match tcp_close(l) {
                Result::Ok(_) => println("close listener: ok"),
                Result::Err(e) => println("close listener: err {}", e),
            }
        }
        Result::Err(e) => println("listen: err {}", e),
    }
}
