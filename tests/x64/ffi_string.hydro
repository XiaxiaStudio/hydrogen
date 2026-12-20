extern "C" fn strerror(errnum: Int) -> String;
extern "C" fn getenv(name: String) -> String;
extern "C" fn strlen(s: String) -> Int;

fn main() {
    println("err=[{}]", strerror(2))
    println("env=[{}]", getenv("HFFI_PROBE_VAR"))
    println("missing=[{}]", getenv("HFFI_NO_SUCH_VAR_XYZ"))
    let joined = "hello" + ", " + "world"
    println("joined=[{}] len={}", joined, strlen(joined))
}
