// Mirrors the runtime heapsort in src/native_rt_str.cpp (emitArrSort) on the
// sort.hydro input and reports the number of comparator calls and sift steps.
// This is how the instruction model in docs/PERF_PLAN.md is derived.
#include <cstdint>
#include <cstdio>
#include <vector>
int main() {
    const int n = 2000000;
    std::vector<int64_t> a;
    a.reserve(n);
    int64_t x = 123456789;
    for (int i = 0; i < n; i++) { x = (x * 48271) % 2147483647LL; a.push_back(x); }
    long long steps = 0, rightExists = 0, rightChosen = 0, swaps = 0, cmps = 0;
    auto cmp = [&](int64_t u, int64_t v) {
        cmps++;
        return u < v ? -1 : (u > v ? 1 : 0);
    };
    auto sift = [&](int64_t start, int64_t end) {
        int64_t root = start;
        while (true) {
            steps++;
            int64_t child = 2 * root + 1;
            if (child >= end) break;
            int64_t right = child + 1;
            if (right < end) {
                rightExists++;
                if (cmp(a[right], a[child]) > 0) { child = right; rightChosen++; }
            }
            if (cmp(a[child], a[root]) > 0) {
                std::swap(a[child], a[root]);
                swaps++;
                root = child;
            } else {
                break;
            }
        }
    };
    for (int64_t start = n / 2 - 1; start >= 0; start--) sift(start, n);
    for (int64_t end = n - 1; end > 0; end--) { std::swap(a[0], a[end]); swaps++; sift(0, end); }
    long long checksum = 0;
    for (int64_t i = 0; i < n; i++) checksum = (checksum + (i + 1) * a[i]) % 1000000007LL;
    std::printf("sift_steps=%lld right_exists=%lld right_chosen=%lld swaps=%lld comparisons=%lld checksum=%lld\n",
                steps, rightExists, rightChosen, swaps, cmps, checksum);
    return 0;
}
