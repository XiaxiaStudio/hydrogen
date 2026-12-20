extern "C" fn ffi_missing_symbol_xyz(s: String) -> Int;

fn main() {
    println("{}", ffi_missing_symbol_xyz("x"))
}
