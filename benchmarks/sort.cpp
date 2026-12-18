#include <algorithm>
#include <cstdint>
#include <iostream>
#include <vector>
int main() {
    const int64_t n = 2000000;
    std::vector<int64_t> arr;
    arr.reserve(n);
    int64_t x = 123456789;
    for (int64_t i = 0; i < n; ++i) {
        x = (x * 48271) % 2147483647LL;
        arr.push_back(x);
    }
    std::sort(arr.begin(), arr.end());
    int64_t checksum = 0;
    for (int64_t i = 0; i < n; ++i) {
        checksum = (checksum + (i + 1) * arr[i]) % 1000000007LL;
    }
    std::cout << checksum << "\n";
}
