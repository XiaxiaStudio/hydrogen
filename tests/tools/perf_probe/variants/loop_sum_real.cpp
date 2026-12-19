// C++ real-loop reference: volatile n defeats final-value replacement, so the
// loop actually executes (g++ -O3 unrolls/vectorizes it).
#include <cstdint>
#include <cstdio>
int main() {
    volatile int64_t n = 50000000;
    int64_t s = 0;
    for (int64_t i = 1; i <= n; ++i) s += i;
    std::printf("%lld\n", (long long)s);
    return 0;
}
