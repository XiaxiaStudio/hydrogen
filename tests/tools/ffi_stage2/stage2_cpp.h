/* stage2_cpp.h - C++ shared library with extern "C" wrappers. */
#ifndef STAGE2_CPP_H
#define STAGE2_CPP_H

#ifdef __cplusplus
extern "C" {
#endif

int scpp_add(int a, int b);
int scpp_neg(int x);
long scpp_scale(long x);
int scpp_str_len(const char *s);
int scpp_catch(int x);
bool scpp_is_positive(int x);
const char *scpp_null_str(void);

#ifdef __cplusplus
}
#endif

#endif /* STAGE2_CPP_H */
