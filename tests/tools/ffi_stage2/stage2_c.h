/* stage2_c.h - fixture for the FFI stage-2 integration test.
 *
 * Exercises the header scanner: comments, preprocessor lines, extern "C"
 * blocks, attributes, multi-line prototypes, typedef spellings, pointers and
 * declarations that must be skipped safely.
 */
#ifndef STAGE2_C_H
#define STAGE2_C_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Basic integer returns: the header must infer int -> s32 (negative values!).
int sc_add(int a, int b);
int sc_neg(int x) __attribute__((unused));
unsigned int sc_umul(unsigned int a, unsigned int b);

/* 64-bit integer / size_t returns. */
long long sc_big(long long x);
size_t sc_strlen(const char *s);

// double / bool / char* / void
double sc_scale(double x, double y);
const char *sc_greeting(void);
bool sc_is_even(int x);
void sc_noop(void);

// Multi-line declaration (parameters continue on the next line).
int sc_many(int a, int b, int c,
            int d, int e, int f);

/* A macro-generated declaration: the raw text cannot be understood without a
 * C preprocessor, so it is skipped and the symbol keeps its fallback ABI. */
#define SC_DECLARE_MACRO_FN(name) int name(int)
SC_DECLARE_MACRO_FN(sc_macro_ignored);

/* Opaque struct handle: pointer parameters/returns are compatible with Int. */
struct sc_point { int x; int y; };
struct sc_point *sc_point_ptr(int x);
int sc_point_sum(struct sc_point *p);

/* Complex declarations that must be skipped without breaking the rest. */
int sc_callback(int (*cb)(int), int value);

/* C float: explicitly unsupported for H Float (which is IEEE double). */
float sc_float_ret(float x);
float sc_float_zero(void);

/* Declared in this header but deliberately NOT defined by the fixture
 * library: used to test compile-time missing-symbol diagnostics. */
int sc_declared_only(int x);

#ifdef __cplusplus
}
#endif

#endif /* STAGE2_C_H */
