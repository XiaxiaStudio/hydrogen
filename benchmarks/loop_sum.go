package main

import "fmt"

func main() {
	const n int64 = 50000000
	var s int64 = 0
	for i := int64(1); i <= n; i++ {
		s += i
	}
	fmt.Println(s)
}
