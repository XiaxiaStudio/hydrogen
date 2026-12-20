// Windows W2 test mode: a failing assert and a panicking test are both
// captured as FAILED lines on stderr while the runner keeps going; the
// passing test still runs and the process exits 1.
test "bad" {
    assert(false)
}

test "boom" {
    panic("worker boom")
}

test "good" {
    assert(true)
}
