extern "C" fn GetCurrentProcessId() -> Int;
extern "C" fn GetTickCount64() -> Int;
// Six parameters: the first four (cp, flags, src, cb) go in RCX/RDX/R8/R9,
// dst and cch are stack arguments at [RSP+32] and [RSP+40] (Win64 ABI).
extern "C" fn MultiByteToWideChar(cp: Int, flags: Int, src: String, cb: Int, dst: Int, cch: Int) -> Int;

fn main() {
    let pid = GetCurrentProcessId()
    let ticks = GetTickCount64()
    // Length query: dst = NULL, cch = 0 -> UTF-16 code units incl. NUL.
    let n1 = MultiByteToWideChar(65001, 0, "héllo",-1, 0, 0)
    let n3 = MultiByteToWideChar(65001, 0, "abc",-1, 0, 0)
    // dst = NULL with cch != 0 is invalid -> 0.  If the two stack arguments
    // were swapped this would be a length query returning 4.
    let n2 = MultiByteToWideChar(65001, 0, "abc",-1, 0, 999)
    println("pid_ok={} ticks_ok={} mb={} {} {}", pid > 0, ticks > 0, n1, n3, n2)
}
