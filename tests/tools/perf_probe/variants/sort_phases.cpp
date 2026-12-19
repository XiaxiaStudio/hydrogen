// C++ reference sort phases (same algorithm as benchmarks/sort.cpp).
// argv[1]: 0 = generate only, 1 = + std::sort, 2 = + checksum.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
int main(int argc, char **argv) {
    int phase = argc > 1 ? std::atoi(argv[1]) : 2;
    const int64_t n = 2000000;
    std::vector<int64_t> arr;
    arr.reserve(n);
    int64_t x = 123456789;
    for (int64_t i = 0; i < n; i++) { x = (x * 48271) % 2147483647LL; arr.push_back(x); }
    if (phase >= 1) std::sort(arr.begin(), arr.end());
    int64_t checksum = 0;
    if (phase >= 2) {
        for (int64_t i = 0; i < n; i++) checksum = (checksum + (i + 1) * arr[i]) % 1000000007LL;
    } else {
        checksum = arr[0] + arr[n - 1];
    }
    std::printf("%lld\n", (long long)checksum);
    return 0;
}
