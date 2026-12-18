#include <cstdint>
#include <iostream>
static int64_t fib(int64_t n) { return n <= 1 ? n : fib(n - 1) + fib(n - 2); }
int main() { std::cout << fib(35) << "\n"; }
