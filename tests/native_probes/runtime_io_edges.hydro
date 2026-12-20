// 探针：系统内建边界（read_file 目录、write_file 目录错误、exec 缺失/目录/失败/ENOEXEC shell 回退；依赖 native_diff.py 在 work cwd 准备的 noexec_fixture）
fn main() {
    match read_file(".") {
        Result::Ok(s) => println("dir_ok=[{}]", s),
        Result::Err(e) => println("dir_err={}", e),
    }
    match write_file(".", "x") {
        Result::Ok(_) => println("write_dir=ok"),
        Result::Err(e) => println("write_dir_err={}", e),
    }
    match exec("definitely_missing_cmd_xyz_12345", []) {
        Result::Ok(o) => println("missing=ok[{}]", o),
        Result::Err(e) => println("missing_err={}", e),
    }
    match exec("/bin/true", []) {
        Result::Ok(o) => println("true_ok=[{}]", o),
        Result::Err(e) => println("true_err={}", e),
    }
    match exec("/bin/false", []) {
        Result::Ok(o) => println("false_ok=[{}]", o),
        Result::Err(e) => println("false_err={}", e),
    }
    match exec("/tmp", []) {
        Result::Ok(o) => println("dir_exec_ok=[{}]", o),
        Result::Err(e) => println("dir_exec_err={}", e),
    }
    match exec("echo", ["a b", "c"]) {
        Result::Ok(o) => println("echo_ok=[{}]", o.trim()),
        Result::Err(e) => println("echo_err={}", e),
    }
    match exec("./noexec_fixture", ["a", "b"]) {
        Result::Ok(o) => println("noexec_ok=[{}]", o.trim()),
        Result::Err(e) => println("noexec_err={}", e),
    }
    match exec("./noexec_fixture", []) {
        Result::Ok(o) => println("noexec_empty=[{}]", o.trim()),
        Result::Err(e) => println("noexec_empty_err={}", e),
    }
    match exec("./missing_fixture_xyz", []) {
        Result::Ok(o) => println("missing_fixture_ok=[{}]", o),
        Result::Err(e) => println("missing_fixture_err={}", e),
    }
}
