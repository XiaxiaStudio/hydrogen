// sieve.hy without the marking loops: measures filled_array + O(1) stores.
fn main() {
    let n = 10000000
    var is_prime = filled_array(true, n + 1)
    is_prime[0] = false
    if n >= 1 { is_prime[1] = false }
    println("{}", len(is_prime))
}
