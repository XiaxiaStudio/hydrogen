// W1 env(): GetEnvironmentVariableW (UTF-16) converted to UTF-8; missing
// variables yield None.  The Windows run script sets HYDROGEN_TEST_ENV=yes
// and HYDROGEN_TEST_UNICODE (see tests/tools/remote_run.py).
fn main() {
    println("test_env={}", env("HYDROGEN_TEST_ENV"))
    println("unicode_env={}", env("HYDROGEN_TEST_UNICODE"))
    println("missing={}", env("HYDROGEN_MISSING_VAR_XYZ_987"))
    println("path_present={}", env("PATH").is_some())
}
