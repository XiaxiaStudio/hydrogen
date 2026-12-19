// Minimal libc heap/pointer helpers shared by the optional FFI backends
// (x11.hy, alsa.hy).  Declared without a C header, so the native FFI uses the
// default raw-64 ABI: Int handles for pointers, String as a C string pointer.
//
// NOTE: only one module may declare these `extern "C"` names (top-level names
// are unique in the flat namespace), which is why they live here instead of
// being repeated in x11.hy and alsa.hy.
//
// `memmove` returns its destination as a String: the FFI copies bytes from
// `dst` up to the first NUL, so the backends read one byte at a time into a
// scratch buffer (see x11_read_byte_scratch / alsa_read_byte_scratch) and
// never rely on reading a whole 8-byte pointer at once (pointers may contain
// NUL bytes).
extern "C" fn malloc(n: Int) -> Int;
extern "C" fn free(p: Int) -> Unit;
extern "C" fn memset(dst: Int, c: Int, n: Int) -> Int;
extern "C" fn memcpy(dst: Int, src: String, n: Int) -> Int;
extern "C" fn memmove(dst: Int, src: Int, n: Int) -> String;
