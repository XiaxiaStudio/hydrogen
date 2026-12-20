// Bool parameters are lowered to 0/1 integers (matching the Linux x64 FFI
// path).  `abs` is resolved from ucrtbase.dll; string.h has no abs prototype,
// so no header signature check applies and the H Bool declaration drives the
// argument lowering.
extern "C" fn abs(x: Bool) -> Int;

fn main() {
    println("{} {}", abs(true), abs(false))
}
