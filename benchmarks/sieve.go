package main

import "fmt"

func countPrimes(n int64) int64 {
	isPrime := make([]bool, n+1)
	for i := range isPrime {
		isPrime[i] = true
	}
	isPrime[0] = false
	if n >= 1 {
		isPrime[1] = false
	}
	for p := int64(2); p*p <= n; p++ {
		if isPrime[p] {
			for j := p * p; j <= n; j += p {
				isPrime[j] = false
			}
		}
	}
	var count int64 = 0
	for i := int64(2); i <= n; i++ {
		if isPrime[i] {
			count++
		}
	}
	return count
}

func main() {
	fmt.Println(countPrimes(10000000))
}
