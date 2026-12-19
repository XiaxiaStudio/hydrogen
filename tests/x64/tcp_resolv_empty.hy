fn main() {
    match tcp_connect("mock.test", 39312) {
        Result::Ok(_) => println("connect: ok"),
        Result::Err(e) => println("connect: err {}", e),
    }
}
