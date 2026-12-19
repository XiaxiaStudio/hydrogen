#include "stage2_c.h"
#include "stage2_override.h"

#include <string.h>

int sc_add(int a, int b) { return a + b; }
int sc_neg(int x) { return -x; }
unsigned int sc_umul(unsigned int a, unsigned int b) { return a * b; }
long long sc_big(long long x) { return x; }
size_t sc_strlen(const char *s) { return strlen(s); }
double sc_scale(double x, double y) { return x * y; }
const char *sc_greeting(void) { return "hello from C"; }
bool sc_is_even(int x) { return x % 2 == 0; }
void sc_noop(void) {}
int sc_many(int a, int b, int c, int d, int e, int f) { return a + b + c + d + e + f; }

static struct sc_point g_point;
struct sc_point *sc_point_ptr(int x) {
    g_point.x = x;
    g_point.y = x * 2;
    return &g_point;
}
int sc_point_sum(struct sc_point *p) { return p ? p->x + p->y : -1; }

int sc_macro_ignored(int x) { return x + 100; }
int sc_callback(int (*cb)(int), int value) { return cb ? cb(value) : -1; }
float sc_float_ret(float x) { return x * 2.0f; }
float sc_float_zero(void) { return 0.0f; }

long abs(long x) { return x == -5 ? 5000000000L : x; }
