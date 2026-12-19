// W0 exit: the program exit code is the value passed to exit().
fn main() {
    println("before exit")
    print("partial ")
    exit(7)
    println("unreachable")
}
