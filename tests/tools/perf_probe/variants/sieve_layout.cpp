// C++ sieve with three Bool-array representations.
// argv[1]: 0 = vector<uint8_t> (byte per flag), 1 = vector<int64_t> (H's
// current 8-byte slot layout), 2 = vector<bool> (bit packed, like
// benchmarks/sieve.cpp).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
template <typename T>
__attribute__((noinline)) int64_t run() {
    const int64_t n = 10000000;
    std::vector<T> isp(n + 1, (T)1);
    isp[0] = 0; isp[1] = 0;
    int64_t p = 2;
    while (p * p <= n) {
        if (isp[p]) {
            int64_t j = p * p;
            while (j <= n) { isp[j] = 0; j += p; }
        }
        p++;
    }
    int64_t count = 0;
    for (int64_t i = 2; i <= n; i++) if (isp[i]) count++;
    return count;
}
int main(int argc, char **argv) {
    int which = argc > 1 ? std::atoi(argv[1]) : 2;
    if (which == 0) std::printf("%lld\n", (long long)run<uint8_t>());
    else if (which == 1) std::printf("%lld\n", (long long)run<int64_t>());
    else std::printf("%lld\n", (long long)run<bool>());
    return 0;
}
