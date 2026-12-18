fn main() {
    let n = 2000000
    var arr: Array<Int> = []
    var x = 123456789
    for i in 0..n {
        x = (x * 48271) % 2147483647
        arr.push(x)
    }
    arr.sort()
    var checksum = 0
    for i in 0..n {
        checksum = (checksum + (i + 1) * arr[i]) % 1000000007
    }
    println("{}", checksum)
}
