/* Overrides the compiler's built-in `abs` ABI entry (int -> s32) with the
 * header prototype's 64-bit signed return (long -> s64). The fixture library
 * defines a global `abs` that wins over libc because user libraries are
 * emitted before the default libc DT_NEEDED entry. */
#ifndef STAGE2_OVERRIDE_H
#define STAGE2_OVERRIDE_H
long abs(long x);
#endif
