// W1 args(): GetCommandLineW + shell32 CommandLineToArgvW + LocalFree, then
// UTF-16 -> UTF-8.  args.args carries a quoted argument with a space, an
// empty argument, embedded quotes, a backslash+quote argument, a trailing
// backslash after a space, a backslash path and Unicode (including an astral
// emoji outside the BMP).
fn main() {
    let a = args()
    println("len={}", a.len())
    println("has_prog={}", a[0].len() > 0)
    for i in 1..a.len() {
        println("arg[{}]=[{}]", i, a[i])
    }
    println("empty_is_empty={}", a[2].len() == 0)
    println("quote_ok={}", a[3] == "say \"hi\"")
    println("unicode_ok={}", a[5] == "héllo 世界 🚀")
}
