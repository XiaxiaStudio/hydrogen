// W1 exec(): CreatePipe + CreateProcessW (stdout to the pipe, stdin/stderr
// inherited) + ReadFile until EOF + WaitForSingleObject/GetExitCodeProcess.
// Windows has no /bin/sh or echo builtin, so shell builtins go through
// cmd.exe; missing/unstartable commands report exit code 127 like the Linux
// candidate search.
fn main() {
    match exec("cmd", ["/c", "echo hello hydrogen"]) {
        Result::Ok(o) => println("echo_ok=[{}]", o.trim()),
        Result::Err(e) => println("echo_err={}", e),
    }
    match exec("cmd", ["/c", "echo a b c"]) {
        Result::Ok(o) => println("args_ok=[{}]", o.trim()),
        Result::Err(e) => println("args_err={}", e),
    }
    match exec("cmd", ["/c", "exit 3"]) {
        Result::Ok(_) => println("exit3_unexpected"),
        Result::Err(e) => println("exit3_err={}", e),
    }
    match exec("cmd", ["/c", "exit 0"]) {
        Result::Ok(o) => println("exit0_ok=[{}]", o),
        Result::Err(e) => println("exit0_err={}", e),
    }
    match exec("definitely_missing_cmd_xyz_12345", []) {
        Result::Ok(_) => println("missing_unexpected"),
        Result::Err(e) => println("missing_err={}", e),
    }
    match exec(".", []) {
        Result::Ok(_) => println("dir_unexpected"),
        Result::Err(e) => println("dir_err={}", e),
    }
    match exec("cmd", ["/c", "echo out & echo err 1>&2"]) {
        Result::Ok(o) => println("split_ok=[{}]", o.trim()),
        Result::Err(e) => println("split_err={}", e),
    }
    // The child inherits the parent's stdin (exec.in) and stderr; 500 echoed
    // lines exceed the pipe buffer and exercise the ReadFile growth loop.
    match exec("cmd", ["/c", "findstr .*"]) {
        Result::Ok(o) => println("stdin_ok=[{}]", o.trim().replace("\r", "")),
        Result::Err(e) => println("stdin_err={}", e),
    }
    match exec("cmd", ["/c", "for /l %i in (1,1,500) do @echo x"]) {
        Result::Ok(o) => println("big_lines={} big_ok={}", o.trim().split("\n").len(), o.len() > 900),
        Result::Err(e) => println("big_err={}", e),
    }
}
