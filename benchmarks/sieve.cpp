#include <cstdint>
#include <iostream>
#include <vector>
int main() {
    const int64_t n = 10000000;
    std::vector<bool> is_prime(n + 1, true);
    is_prime[0] = false;
    is_prime[1] = false;
    for (int64_t p = 2; p * p <= n; ++p) {
        if (is_prime[p]) {
            for (int64_t j = p * p; j <= n; j += p) is_prime[j] = false;
        }
    }
    int64_t count = 0;
    for (int64_t i = 2; i <= n; ++i) if (is_prime[i]) ++count;
    std::cout << count << "\n";
}
