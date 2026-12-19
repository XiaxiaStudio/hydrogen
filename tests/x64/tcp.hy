fn main() {
    match tcp_listen(0) {
        Result::Ok(_) => println("ok"),
        Result::Err(e) => println("err {}", e),
    }
}
