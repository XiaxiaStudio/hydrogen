#include <cstdint>
#include <iostream>
int main() {
    const int64_t n = 50000000;
    int64_t s = 0;
    for (int64_t i = 1; i <= n; ++i) s += i;
    std::cout << s << "\n";
}
