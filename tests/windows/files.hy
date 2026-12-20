// W1 files: write_file/read_file via CreateFileW/ReadFile/WriteFile/
// CloseHandle with UTF-8 paths converted to UTF-16.  Covers UTF-8 content,
// CreateFileW truncation, an embedded NUL + 0xFF byte roundtrip, empty
// files, reading a directory as Ok("") and the Linux-compatible error texts.
fn main() {
    match write_file(".hydrogen/w1_files.txt", "hello\nworld café\n") {
        Result::Ok(_) => println("write=ok"),
        Result::Err(e) => println("write_err={}", e),
    }
    match read_file(".hydrogen/w1_files.txt") {
        Result::Ok(s) => println("read=[{}] len={}", s, s.len()),
        Result::Err(e) => println("read_err={}", e),
    }
    match write_file(".hydrogen/w1_files.txt", "replaced") {
        Result::Ok(_) => println("overwrite=ok"),
        Result::Err(e) => println("overwrite_err={}", e),
    }
    println("short={}", read_file(".hydrogen/w1_files.txt"))
    let bin = "a\x00b\xff"
    match write_file(".hydrogen/w1_bin.dat", bin) {
        Result::Ok(_) => println("bin_write=ok"),
        Result::Err(e) => println("bin_write_err={}", e),
    }
    match read_file(".hydrogen/w1_bin.dat") {
        Result::Ok(s) => println("bin_len={} eq={}", s.len(), s == bin),
        Result::Err(e) => println("bin_read_err={}", e),
    }
    println("missing={}", read_file(".hydrogen/w1_missing.txt"))
    println("dir={}", read_file("."))
    println("write_dir={}", write_file(".", "x"))
    match write_file(".hydrogen/w1_empty.txt", "") {
        Result::Ok(_) => println("empty_write=ok"),
        Result::Err(e) => println("empty_write_err={}", e),
    }
    match read_file(".hydrogen/w1_empty.txt") {
        Result::Ok(s) => println("empty_len={}", s.len()),
        Result::Err(e) => println("empty_err={}", e),
    }
}
