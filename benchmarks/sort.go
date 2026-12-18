package main

import (
	"fmt"
	"sort"
)

func main() {
	const n = 2000000
	arr := make([]int, 0, n)
	var x int64 = 123456789
	for i := 0; i < n; i++ {
		x = (x * 48271) % 2147483647
		arr = append(arr, int(x))
	}
	sort.Ints(arr)
	var checksum int64 = 0
	for i := 0; i < n; i++ {
		checksum = (checksum + int64(i+1)*int64(arr[i])) % 1000000007
	}
	fmt.Println(checksum)
}
