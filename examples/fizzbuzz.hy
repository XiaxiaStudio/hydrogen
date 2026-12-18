fn fizzbuzz(n: Int) -> String {
    if n % 15 == 0 { "FizzBuzz" }
    else if n % 3 == 0 { "Fizz" }
    else if n % 5 == 0 { "Buzz" }
    else { str(n) }
}

fn main() {
    for i in 1..=30 {
        println(fizzbuzz(i))
    }
}
