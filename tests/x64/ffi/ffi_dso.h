/* ffi_dso.h - C prototypes for tests/x64/ffi/libhffi_dso.so.
 *
 * Used by the x64 FFI tests to exercise --include header ABI inference
 * (int -> s32, unsigned int -> u32, long long -> s64, size_t -> u64,
 * double -> f64, bool -> bool, const char* -> cstr, void -> void), signature
 * validation and the --ffi-abi override precedence.  The library implements
 * every function except hf_declared_only (used for the missing-symbol
 * compile-time diagnostic).
 */
#ifndef HFFI_DSO_H
#define HFFI_DSO_H

#include <stdbool.h>
#include <stddef.h>

int hf_add(int a, int b);
int hf_neg(int x);
unsigned int hf_umul(unsigned int a, unsigned int b);
long long hf_big(long long x);
size_t hf_strlen(const char *s);
const char *hf_greeting(void);
const char *hf_null_cstr(void);
bool hf_is_even(int x);
bool hf_truthy(void);
bool hf_lowzero(void);
void hf_noop(void);
double hf_scale(double x, double y);
double hf_mix(int a, double x, int b, double y);
long long hf_sum6(long long a, long long b, long long c, long long d, long long e,
                  long long f);
long long hf_sum10(long long a, long long b, long long c, long long d, long long e,
                   long long f, long long g, long long h, long long i, long long j);
double hf_sum9d(double a, double b, double c, double d, double e, double f, double g,
                double h, double i);
double hf_mix_stack(long long a, long long b, long long c, long long d, long long e,
                    long long f, long long g, double x1, double x2, double x3, double x4,
                    double x5, double x6, double x7, double x8, double x9);

/* Declared here but deliberately NOT defined by libhffi_dso.so: used to check
 * the compile-time "not defined by the linked libraries" diagnostic. */
int hf_declared_only(int x);

#endif /* HFFI_DSO_H */
