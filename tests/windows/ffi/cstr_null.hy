extern "C" fn getenv(name: String) -> String;
extern "C" fn strerror(errnum: Int) -> String;
extern "C" fn strlen(s: String) -> Int;

fn main() {
    let missing = getenv("HFFI_NO_SUCH_VAR_XYZ")
    println("missing=[{}] len={}", missing, strlen(missing))
    println("err=[{}]", strerror(2))
}
