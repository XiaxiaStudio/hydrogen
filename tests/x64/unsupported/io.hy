fn main() {
    let r = write_file("/tmp/hydrogen_x64_io_test.txt", "hello\n")
    match r {
        Result::Ok(_) => println("write ok"),
        Result::Err(e) => println("write error: {}", e),
    }
}
