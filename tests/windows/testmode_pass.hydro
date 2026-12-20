// Windows W2 test mode (built with --test-mode): each test block runs on a
// worker thread; the runner prints the per-test lines and the summary.
fn add(a: Int, b: Int) -> Int { a + b }

test "addition" {
    assert(add(2, 3) == 5)
    assert(add(-1, 1) == 0)
}

test "strings" {
    assert("abc".len() == 3)
    assert("abc".to_upper() == "ABC")
}
