// #[panic_handler] custom output/exit path for a panic raised deep inside a
// function with a dynamically formatted message String.
#[panic_handler]
fn on_panic(msg: String) -> Never {
    println("handled[{}]", msg)
    exit(13)
}

fn explode(n: Int) -> Never {
    panic(format("boom-{}", n))
}

fn main() {
    println("before")
    let x = 4 + 3
    explode(x)
    println("unreachable")
}
