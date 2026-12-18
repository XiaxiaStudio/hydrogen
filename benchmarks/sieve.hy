fn count_primes(n: Int) -> Int {
    var is_prime = filled_array(true, n + 1)
    is_prime[0] = false
    if n >= 1 { is_prime[1] = false }
    var p = 2
    while p * p <= n {
        if is_prime[p] {
            var j = p * p
            while j <= n {
                is_prime[j] = false
                j += p
            }
        }
        p += 1
    }
    var count = 0
    for i in 2..=n {
        if is_prime[i] { count += 1 }
    }
    count
}

fn main() {
    println("{}", count_primes(10000000))
}
