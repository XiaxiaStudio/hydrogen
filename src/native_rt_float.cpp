#include "native_rt_float.hpp"

// Implementation notes
// --------------------
// h_rt_float_to_str converts an IEEE-754 binary64 bit pattern to the exact
// text produced by `std::ostream << std::setprecision(15) << v`, i.e. glibc's
// `printf("%.15g", v)` in the C locale.
//
// The conversion is exact (correctly rounded to 15 significant decimal digits,
// round-half-to-even) and uses only integer arithmetic on a small fixed-size
// big integer, so no libc/libm is needed:
//
//   1. Unpack the double into m * 2^e with m a <= 53-bit integer (subnormals
//      use e = -1074). Special values (zero/inf/nan) are handled up front.
//   2. Produce an exact decimal integer M and a shift f such that
//      |v| = M * 10^-f:
//        * e >= 0: M = m << e,              f = 0;
//        * e <  0: M = m * 5^(-e),          f = -e.
//      M is stored in 96 32-bit limbs (held in 8-byte stack slots).
//   3. Extract M's decimal digits by repeated division of the big integer by
//      10^9.  M has at most 767 digits for any finite double.
//   4. Let D be the number of digits of M; the decimal exponent of the most
//      significant digit is k = D - 1 - f. Round the digit string to 15
//      significant digits (half-to-even), propagating a carry into k if all
//      leading digits were 9.
//   5. Format per %g with precision 15: scientific when k < -4 or k >= 15,
//      otherwise fixed; strip trailing fractional zeros; exponent in
//      scientific form has a sign and at least two digits ("e+15", "e-05").
//   6. Copy the short result into a heap String (h_rt_alloc(len + 8), length
//      header at the allocation base, bytes at base + 8).
//
// Register use inside the generated routine:
//   x19 = sign (0/1)                 x20 = f (decimal shift)
//   x21 = chunk count C              x22 = decimal exponent k
//   x23 = digit count D              x24 = effective digits nd / misc
//   x25 = output pointer             x26 = limbs base
//   x27 = chunks base                x28 = digits base
//   x0-x18 are scratch; x29/x30 and x19-x28 are saved/restored.
//
// The routine is self-contained: it uses no data labels and calls only
// `h_rt_alloc` (emitted by emitNativeRuntime).

namespace {

using namespace a64;

// Stack frame layout, relative to SP after the frame allocation:
//   [   0,  768)  limbs:  96 x 8-byte slots, low 32 bits = one big-int limb
//   [ 768, 1536)  chunks: base-10^9 chunks of M, 96 x 8-byte slots
//   [1536, 2336)  digits: decimal digits of M, most significant first (<=767)
//   [2336, 2368)  out:    formatted output bytes (<= 22 used)
constexpr int kLimbsOff = 0;
constexpr int kChunksOff = 768;
constexpr int kDigitsOff = 1536;
constexpr int kOutOff = 2336;
constexpr int kFrameBytes = 2368;
constexpr int kSlots = 96;

}  // namespace

void emitNativeFloatRuntime(Asm& a) {
    // Label declarations for forward branches (bound in emission order below).
    const std::string l_tail = a.newLabel("ftf_tail");
    const std::string l_inf = a.newLabel("ftf_inf");
    const std::string l_nan = a.newLabel("ftf_nan");
    const std::string l_zero = a.newLabel("ftf_zero");
    const std::string l_finite = a.newLabel("ftf_finite");
    const std::string l_subnormal = a.newLabel("ftf_subnormal");
    const std::string l_normal = a.newLabel("ftf_normal");
    const std::string l_negE = a.newLabel("ftf_nege");
    const std::string l_unpacked = a.newLabel("ftf_unpacked");
    const std::string l_shiftChk = a.newLabel("ftf_shiftchk");
    const std::string l_m13 = a.newLabel("ftf_m13");
    const std::string l_m1 = a.newLabel("ftf_m1");
    const std::string l_mulDone = a.newLabel("ftf_muldone");
    const std::string l_shiftLoop = a.newLabel("ftf_shiftloop");
    const std::string l_noSrc = a.newLabel("ftf_nosrc");
    const std::string l_storeV = a.newLabel("ftf_storev");
    const std::string l_extract = a.newLabel("ftf_extract");
    const std::string l_findTop = a.newLabel("ftf_findtop");
    const std::string l_findTopDone = a.newLabel("ftf_findtopdone");
    const std::string l_divChunk = a.newLabel("ftf_divchunk");
    const std::string l_divLimb = a.newLabel("ftf_divlimb");
    const std::string l_divLimbDone = a.newLabel("ftf_divlimbdone");
    const std::string l_shrinkTop = a.newLabel("ftf_shrinktop");
    const std::string l_extractDone = a.newLabel("ftf_extractdone");
    const std::string l_msLoop = a.newLabel("ftf_msloop");
    const std::string l_msDone = a.newLabel("ftf_msdone");
    const std::string l_fillChunk = a.newLabel("ftf_fillchunk");
    const std::string l_fillCntOk = a.newLabel("ftf_fillcntok");
    const std::string l_fillDigit = a.newLabel("ftf_filldigit");
    const std::string l_fillNext = a.newLabel("ftf_fillnext");
    const std::string l_fillDone = a.newLabel("ftf_filldone");
    const std::string l_roundDone = a.newLabel("ftf_rounddone");
    const std::string l_restLoop = a.newLabel("ftf_restloop");
    const std::string l_restNone = a.newLabel("ftf_restnone");
    const std::string l_doRoundUp = a.newLabel("ftf_doroundup");
    const std::string l_carryLoop = a.newLabel("ftf_carryloop");
    const std::string l_carryInc = a.newLabel("ftf_carryinc");
    const std::string l_carryAllNine = a.newLabel("ftf_carryallnine");
    const std::string l_zeroD = a.newLabel("ftf_zeroD");
    const std::string l_noMinus = a.newLabel("ftf_nominus");
    const std::string l_sci = a.newLabel("ftf_sci");
    const std::string l_fixedNeg = a.newLabel("ftf_fixedneg");
    const std::string l_intLoop = a.newLabel("ftf_intloop");
    const std::string l_intDone = a.newLabel("ftf_intdone");
    const std::string l_fracScan = a.newLabel("ftf_fracscan");
    const std::string l_fracNext = a.newLabel("ftf_fracnext");
    const std::string l_fracScanDone = a.newLabel("ftf_fracscandone");
    const std::string l_fracOut = a.newLabel("ftf_fracout");
    const std::string l_zeroLoop = a.newLabel("ftf_zeroloop");
    const std::string l_zeroDone = a.newLabel("ftf_zerodone");
    const std::string l_negLast = a.newLabel("ftf_neglast");
    const std::string l_negLastNext = a.newLabel("ftf_neglastnext");
    const std::string l_negLastDone = a.newLabel("ftf_neglastdone");
    const std::string l_negOut = a.newLabel("ftf_negout");
    const std::string l_sciLastLoop = a.newLabel("ftf_scilastloop");
    const std::string l_sciNext = a.newLabel("ftf_scinext");
    const std::string l_sciLastDone = a.newLabel("ftf_scilastdone");
    const std::string l_sciFrac = a.newLabel("ftf_scifrac");
    const std::string l_sciExp = a.newLabel("ftf_sciexp");
    const std::string l_sciPos = a.newLabel("ftf_scipos");
    const std::string l_sciExpDigits = a.newLabel("ftf_sciexpdigits");
    const std::string l_sciTwo = a.newLabel("ftf_scitwo");
    const std::string l_copy = a.newLabel("ftf_copy");
    const std::string l_copyDone = a.newLabel("ftf_copydone");

    // ---------------------------------------------------------------- prologue
    a.bind("h_rt_float_to_str");
    a.stpPre(X29, X30, SP, -16);
    a.subi(SP, SP, 96);
    for (int i = 0; i < 10; ++i) a.str(X19 + i, SP, static_cast<uint32_t>(i * 8));
    a.subi(SP, SP, kFrameBytes);

    a.addi(X26, SP, kLimbsOff);   // limbs base
    a.addi(X27, SP, kChunksOff);  // chunks base
    a.addi(X28, SP, kDigitsOff);  // digits base

    // ------------------------------------------------------- unpack / classify
    // sign = bits >> 63
    a.movz(X16, 63);
    a.lsrv(X19, X0, X16);
    // abs = bits << 1 >> 1
    a.movz(X16, 1);
    a.lslv(X0, X0, X16);
    a.lsrv(X0, X0, X16);
    // expField = abs >> 52, frac = abs & ((1 << 52) - 1)
    a.movz(X16, 52);
    a.lsrv(X9, X0, X16);
    a.movImm(X17, 0x000FFFFFFFFFFFFFULL);
    a.and_(X10, X0, X17);

    a.cmpi(X9, 0x7FF);
    a.bcond(NE, l_finite);
    a.cbz(X10, l_inf);
    a.b(l_nan);

    a.bind(l_finite);
    a.cbnz(X9, l_normal);
    a.cbnz(X10, l_subnormal);
    a.b(l_zero);

    a.bind(l_subnormal);
    a.mov(X11, X10);          // m = frac
    a.movImm(X20, 1074);      // f = 1074
    a.movz(X13, 0);           // shift = 0
    a.b(l_unpacked);

    a.bind(l_normal);
    a.movImm(X17, 1ULL << 52);
    a.orr(X11, X10, X17);     // m = frac | 2^52
    a.movImm(X17, 1075);
    a.sub(X12, X9, X17);      // e = expField - 1075
    a.cmpi(X12, 0);
    a.bcond(LT, l_negE);
    a.movz(X20, 0);           // f = 0
    a.mov(X13, X12);          // shift = e
    a.b(l_unpacked);
    a.bind(l_negE);
    a.neg(X20, X12);          // f = -e
    a.movz(X13, 0);
    a.bind(l_unpacked);

    // ------------------------------------------------------- M = m * 2^e / 5^f
    // limbs[0] = m & 0xffffffff, limbs[1] = m >> 32, rest = 0.
    a.movImm(X17, 0xFFFFFFFFULL);
    a.and_(X9, X11, X17);
    a.str(X9, X26, 0);
    a.movz(X16, 32);
    a.lsrv(X9, X11, X16);
    a.str(X9, X26, 8);
    a.movz(X9, 0);
    for (int i = 2; i < kSlots; ++i) a.str(X9, X26, static_cast<uint32_t>(i * 8));

    // Inline big-int multiply by the small value in X15:
    //   for i in 0..95: t = limb[i] * X15 + carry; limb[i] = t; carry = t >> 32
    // Uses X9 (carry), X10 (i), X11 (t), X12 (low), X16 (=32), X17 (mask).
    auto emitMulSmall = [&]() {
        const std::string loop = a.newLabel("ftf_ms");
        a.movz(X9, 0);
        a.movz(X10, 0);
        a.bind(loop);
        a.ldrReg(X11, X26, X10);
        a.mul(X11, X11, X15);
        a.add(X11, X11, X9);
        a.and_(X12, X11, X17);
        a.strReg(X12, X26, X10);
        a.lsrv(X9, X11, X16);
        a.addi(X10, X10, 1);
        a.cmpi(X10, kSlots);
        a.bcond(LT, loop);
    };

    a.cbz(X20, l_shiftChk);
    // Case e < 0: M = m * 5^f. X20 = f.
    a.mov(X14, X20);                 // remaining power of 5
    a.movImm(X15, 1220703125ULL);     // 5^13
    a.movz(X16, 32);
    a.movImm(X17, 0xFFFFFFFFULL);
    a.bind(l_m13);
    a.cmpi(X14, 13);
    a.bcond(LT, l_m1);
    emitMulSmall();
    a.subi(X14, X14, 13);
    a.b(l_m13);
    a.bind(l_m1);
    a.cbz(X14, l_mulDone);
    a.movz(X15, 5);
    emitMulSmall();
    a.subi(X14, X14, 1);
    a.b(l_m1);
    a.bind(l_mulDone);
    a.b(l_extract);

    // Case e >= 0: M = m << e (X13 = shift).
    a.bind(l_shiftChk);
    a.cbz(X13, l_extract);
    a.movz(X16, 5);
    a.lsrv(X14, X13, X16);           // ws = e >> 5
    a.movImm(X17, 31);
    a.and_(X15, X13, X17);           // bs = e & 31
    a.movImm(X17, 0xFFFFFFFFULL);    // mask
    a.movz(X9, kSlots - 1);          // i = 95
    a.bind(l_shiftLoop);
    a.sub(X10, X9, X14);             // src = i - ws
    a.cmpi(X10, 0);
    a.bcond(LT, l_noSrc);
    a.ldrReg(X11, X26, X10);
    a.lslv(X11, X11, X15);
    a.cmpi(X15, 0);
    a.bcond(EQ, l_storeV);
    a.cmpi(X10, 0);
    a.bcond(EQ, l_storeV);
    a.subi(X12, X10, 1);
    a.ldrReg(X12, X26, X12);
    a.movz(X16, 32);
    a.sub(X16, X16, X15);
    a.lsrv(X12, X12, X16);
    a.orr(X11, X11, X12);
    a.b(l_storeV);
    a.bind(l_noSrc);
    a.movz(X11, 0);
    a.bind(l_storeV);
    a.and_(X11, X11, X17);
    a.strReg(X11, X26, X9);
    a.cbz(X9, l_extract);
    a.subi(X9, X9, 1);
    a.b(l_shiftLoop);

    // ------------------------------------------- extract base-10^9 chunks of M
    a.bind(l_extract);
    // top = index of highest nonzero limb + 1 (value is nonzero).
    a.movz(X9, kSlots);
    a.bind(l_findTop);
    a.cbz(X9, l_findTopDone);
    a.subi(X10, X9, 1);
    a.ldrReg(X11, X26, X10);
    a.cbnz(X11, l_findTopDone);
    a.subi(X9, X9, 1);
    a.b(l_findTop);
    a.bind(l_findTopDone);
    a.mov(X24, X9);                   // top
    a.movz(X21, 0);                   // C = 0
    a.movImm(X15, 1000000000ULL);     // 10^9
    a.bind(l_divChunk);
    a.movz(X9, 0);                    // rem
    a.subi(X10, X24, 1);              // i = top - 1
    a.movz(X16, 32);
    a.bind(l_divLimb);
    a.lslv(X11, X9, X16);             // rem << 32
    a.ldrReg(X12, X26, X10);          // limb[i]
    a.orr(X11, X11, X12);             // t
    a.udiv(X12, X11, X15);            // q = t / 10^9
    a.mul(X13, X12, X15);
    a.sub(X9, X11, X13);              // rem = t - q * 10^9
    a.strReg(X12, X26, X10);          // limbs[i] = q
    a.cbz(X10, l_divLimbDone);
    a.subi(X10, X10, 1);
    a.b(l_divLimb);
    a.bind(l_divLimbDone);
    a.strReg(X9, X27, X21);           // chunks[C] = rem
    a.addi(X21, X21, 1);
    a.bind(l_shrinkTop);
    a.cbz(X24, l_extractDone);
    a.subi(X10, X24, 1);
    a.ldrReg(X11, X26, X10);
    a.cbnz(X11, l_divChunk);          // top still nonzero -> next chunk
    a.subi(X24, X24, 1);
    a.b(l_shrinkTop);
    a.bind(l_extractDone);

    // ------------------------------------------------ digits of M, most first
    // msDigits = number of decimal digits in the most significant chunk.
    a.subi(X9, X21, 1);
    a.ldrReg(X11, X27, X9);           // ms = chunks[C-1]
    a.movImm(X14, 1);
    a.mov(X12, X11);
    a.movz(X15, 10);
    a.bind(l_msLoop);
    a.cmpi(X12, 10);
    a.bcond(LT, l_msDone);
    a.udiv(X12, X12, X15);
    a.addi(X14, X14, 1);
    a.b(l_msLoop);
    a.bind(l_msDone);
    a.mov(X24, X14);                  // msDigits
    // D = (C - 1) * 9 + msDigits
    a.subi(X9, X21, 1);
    a.movz(X10, 9);
    a.mul(X23, X9, X10);
    a.add(X23, X23, X14);

    // Expand chunks (least significant first) into digits[0..D-1], MSB first.
    a.mov(X14, X23);                  // pos = D
    a.movz(X10, 0);                   // j = 0
    a.movz(X15, 10);
    a.bind(l_fillChunk);
    a.cmp(X10, X21);
    a.bcond(GE, l_fillDone);
    a.ldrReg(X11, X27, X10);          // val = chunks[j]
    a.movz(X12, 9);                   // cnt = 9
    a.addi(X13, X10, 1);
    a.cmp(X13, X21);
    a.bcond(NE, l_fillCntOk);
    a.mov(X12, X24);                  // top chunk uses msDigits
    a.bind(l_fillCntOk);
    a.movz(X13, 0);                   // t = 0
    a.bind(l_fillDigit);
    a.cmp(X13, X12);
    a.bcond(GE, l_fillNext);
    a.udiv(X16, X11, X15);            // q = val / 10
    a.msub(X17, X16, X15, X11);       // rem = val - q * 10
    a.mov(X11, X16);
    a.subi(X14, X14, 1);              // pos--
    a.add(X16, X28, X14);
    a.strb(X17, X16, 0);              // digits[pos] = rem
    a.addi(X13, X13, 1);
    a.b(l_fillDigit);
    a.bind(l_fillNext);
    a.addi(X10, X10, 1);
    a.b(l_fillChunk);
    a.bind(l_fillDone);

    // ------------------------------------------------ exponent k and rounding
    // k = D - 1 - f
    a.subi(X9, X23, 1);
    a.sub(X22, X9, X20);
    // nd = min(D, 15)
    a.movz(X9, 15);
    a.cmp(X23, X9);
    a.csel(X24, X23, X9, LE);         // nd

    a.cmpi(X23, 15);
    a.bcond(LE, l_roundDone);         // D <= 15: exact, nothing to round
    // d16 = digits[15]
    a.addi(X9, X28, 15);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 5);
    a.bcond(GT, l_doRoundUp);
    a.bcond(LT, l_roundDone);
    // d16 == 5: look for any nonzero digit after it
    a.movz(X9, 16);
    a.bind(l_restLoop);
    a.cmp(X9, X23);
    a.bcond(GE, l_restNone);
    a.add(X11, X28, X9);
    a.ldrb(X12, X11, 0);
    a.cbnz(X12, l_doRoundUp);
    a.addi(X9, X9, 1);
    a.b(l_restLoop);
    a.bind(l_restNone);
    // Exact tie: round up iff the 15th digit (digits[14]) is odd.
    a.addi(X11, X28, 14);
    a.ldrb(X12, X11, 0);
    a.movz(X13, 1);
    a.and_(X12, X12, X13);
    a.cbnz(X12, l_doRoundUp);
    a.b(l_roundDone);

    a.bind(l_doRoundUp);
    a.movz(X9, 14);                   // carry position
    a.bind(l_carryLoop);
    a.add(X11, X28, X9);
    a.ldrb(X12, X11, 0);
    a.cmpi(X12, 9);
    a.bcond(NE, l_carryInc);
    a.movz(X13, 0);
    a.strb(X13, X11, 0);
    a.cbz(X9, l_carryAllNine);
    a.subi(X9, X9, 1);
    a.b(l_carryLoop);
    a.bind(l_carryInc);
    a.addi(X12, X12, 1);
    a.strb(X12, X11, 0);
    a.b(l_roundDone);
    a.bind(l_carryAllNine);
    // 999...9 -> 1000...0: digits[0] = 1, digits[1..14] = 0, k++.
    a.movz(X13, 1);
    a.strb(X13, X28, 0);
    a.movz(X13, 0);
    a.movz(X9, 1);
    a.bind(l_zeroD);
    a.add(X11, X28, X9);
    a.strb(X13, X11, 0);
    a.addi(X9, X9, 1);
    a.cmpi(X9, 15);
    a.bcond(LT, l_zeroD);
    a.addi(X22, X22, 1);
    a.bind(l_roundDone);

    // ------------------------------------------------------------- formatting
    a.addi(X25, SP, kOutOff);
    a.cbz(X19, l_noMinus);
    a.movz(X9, 45);                   // '-'
    a.strb(X9, X25, 0);
    a.addi(X25, X25, 1);
    a.bind(l_noMinus);
    // scientific iff k < -4 || k >= 15
    a.movImm(X9, static_cast<uint64_t>(static_cast<int64_t>(-4)));
    a.cmp(X22, X9);
    a.bcond(LT, l_sci);
    a.cmpi(X22, 15);
    a.bcond(GE, l_sci);
    // fixed notation: k < 0 ? "0.000ddd" : "ddd.ddd"
    a.cmpi(X22, 0);
    a.bcond(LT, l_fixedNeg);

    // Fixed, k in [0, 14]: integer part digits[0..k].
    a.movz(X10, 0);
    a.bind(l_intLoop);
    a.cmp(X10, X22);
    a.bcond(GT, l_intDone);
    a.add(X11, X28, X10);
    a.ldrb(X12, X11, 0);
    a.addi(X12, X12, 48);
    a.strb(X12, X25, 0);
    a.addi(X25, X25, 1);
    a.addi(X10, X10, 1);
    a.b(l_intLoop);
    a.bind(l_intDone);
    // Fractional part digits[k+1..nd-1], trailing zeros stripped.
    a.addi(X9, X22, 1);               // start = k + 1
    a.cmp(X9, X24);
    a.bcond(GE, l_tail);              // no fractional digits at all
    a.movz(X14, 0);                   // found-nonzero flag
    a.mov(X13, X9);                   // last nonzero index
    a.mov(X10, X9);
    a.bind(l_fracScan);
    a.cmp(X10, X24);
    a.bcond(GE, l_fracScanDone);
    a.add(X11, X28, X10);
    a.ldrb(X12, X11, 0);
    a.cbz(X12, l_fracNext);
    a.mov(X13, X10);
    a.movz(X14, 1);
    a.bind(l_fracNext);
    a.addi(X10, X10, 1);
    a.b(l_fracScan);
    a.bind(l_fracScanDone);
    a.cbz(X14, l_tail);
    a.movz(X11, 46);                  // '.'
    a.strb(X11, X25, 0);
    a.addi(X25, X25, 1);
    a.mov(X10, X9);
    a.bind(l_fracOut);
    a.cmp(X10, X13);
    a.bcond(GT, l_tail);
    a.add(X11, X28, X10);
    a.ldrb(X12, X11, 0);
    a.addi(X12, X12, 48);
    a.strb(X12, X25, 0);
    a.addi(X25, X25, 1);
    a.addi(X10, X10, 1);
    a.b(l_fracOut);

    // Fixed, k in [-4, -1]: "0." + (-k-1) zeros + significant digits.
    a.bind(l_fixedNeg);
    a.movz(X9, 48);                   // '0'
    a.strb(X9, X25, 0);
    a.addi(X25, X25, 1);
    a.movz(X9, 46);                   // '.'
    a.strb(X9, X25, 0);
    a.addi(X25, X25, 1);
    a.neg(X9, X22);
    a.subi(X9, X9, 1);                // zero count = -k - 1
    a.movz(X10, 0);
    a.bind(l_zeroLoop);
    a.cmp(X10, X9);
    a.bcond(GE, l_zeroDone);
    a.movz(X11, 48);
    a.strb(X11, X25, 0);
    a.addi(X25, X25, 1);
    a.addi(X10, X10, 1);
    a.b(l_zeroLoop);
    a.bind(l_zeroDone);
    // last nonzero digit in [0, nd-1] (digits[0] is always nonzero)
    a.movz(X13, 0);
    a.movz(X10, 0);
    a.bind(l_negLast);
    a.cmp(X10, X24);
    a.bcond(GE, l_negLastDone);
    a.add(X11, X28, X10);
    a.ldrb(X12, X11, 0);
    a.cbz(X12, l_negLastNext);
    a.mov(X13, X10);
    a.bind(l_negLastNext);
    a.addi(X10, X10, 1);
    a.b(l_negLast);
    a.bind(l_negLastDone);
    a.movz(X10, 0);
    a.bind(l_negOut);
    a.cmp(X10, X13);
    a.bcond(GT, l_tail);
    a.add(X11, X28, X10);
    a.ldrb(X12, X11, 0);
    a.addi(X12, X12, 48);
    a.strb(X12, X25, 0);
    a.addi(X25, X25, 1);
    a.addi(X10, X10, 1);
    a.b(l_negOut);

    // Scientific: d[0][.d[1..last]]e{+,-}XX[X].
    a.bind(l_sci);
    a.ldrb(X9, X28, 0);
    a.addi(X9, X9, 48);
    a.strb(X9, X25, 0);
    a.addi(X25, X25, 1);
    a.movz(X9, 0);                    // last nonzero in [1, nd-1]
    a.movz(X10, 1);
    a.bind(l_sciLastLoop);
    a.cmp(X10, X24);
    a.bcond(GE, l_sciLastDone);
    a.add(X11, X28, X10);
    a.ldrb(X12, X11, 0);
    a.cbz(X12, l_sciNext);
    a.mov(X9, X10);
    a.bind(l_sciNext);
    a.addi(X10, X10, 1);
    a.b(l_sciLastLoop);
    a.bind(l_sciLastDone);
    a.cbz(X9, l_sciExp);
    a.movz(X10, 46);                  // '.'
    a.strb(X10, X25, 0);
    a.addi(X25, X25, 1);
    a.movz(X10, 1);
    a.bind(l_sciFrac);
    a.cmp(X10, X9);
    a.bcond(GT, l_sciExp);
    a.add(X11, X28, X10);
    a.ldrb(X12, X11, 0);
    a.addi(X12, X12, 48);
    a.strb(X12, X25, 0);
    a.addi(X25, X25, 1);
    a.addi(X10, X10, 1);
    a.b(l_sciFrac);
    a.bind(l_sciExp);
    a.movz(X10, 101);                 // 'e'
    a.strb(X10, X25, 0);
    a.addi(X25, X25, 1);
    a.mov(X11, X22);                  // k
    a.cmpi(X11, 0);
    a.bcond(GE, l_sciPos);
    a.movz(X10, 45);                  // '-'
    a.strb(X10, X25, 0);
    a.addi(X25, X25, 1);
    a.neg(X11, X11);
    a.b(l_sciExpDigits);
    a.bind(l_sciPos);
    a.movz(X10, 43);                  // '+'
    a.strb(X10, X25, 0);
    a.addi(X25, X25, 1);
    a.bind(l_sciExpDigits);
    a.cmpi(X11, 100);
    a.bcond(LT, l_sciTwo);
    a.movz(X12, 100);
    a.udiv(X13, X11, X12);
    a.msub(X11, X13, X12, X11);       // remainder
    a.addi(X13, X13, 48);
    a.strb(X13, X25, 0);
    a.addi(X25, X25, 1);
    a.bind(l_sciTwo);
    a.movz(X12, 10);
    a.udiv(X13, X11, X12);
    a.msub(X14, X13, X12, X11);
    a.addi(X13, X13, 48);
    a.strb(X13, X25, 0);
    a.addi(X25, X25, 1);
    a.addi(X14, X14, 48);
    a.strb(X14, X25, 0);
    a.addi(X25, X25, 1);
    a.b(l_tail);

    // ------------------------------------------------- special literal output
    // Sign is in X19; X25 walks the output buffer.
    auto emitSpecialLit = [&](const char* lit, const std::string& entryLabel) {
        a.bind(entryLabel);
        a.addi(X25, SP, kOutOff);
        const std::string noSign = a.newLabel("ftf_specsign");
        a.cbz(X19, noSign);
        a.movz(X9, 45);
        a.strb(X9, X25, 0);
        a.addi(X25, X25, 1);
        a.bind(noSign);
        for (const char* p = lit; *p; ++p) {
            a.movz(X9, static_cast<uint16_t>(static_cast<unsigned char>(*p)));
            a.strb(X9, X25, 0);
            a.addi(X25, X25, 1);
        }
        a.b(l_tail);
    };
    emitSpecialLit("inf", l_inf);
    emitSpecialLit("nan", l_nan);
    emitSpecialLit("0", l_zero);

    // -------------------------------------------- copy result to heap String
    a.bind(l_tail);
    a.addi(X9, SP, kOutOff);
    a.sub(X10, X25, X9);              // L = outPtr - outBase
    a.mov(X24, X10);                  // save L
    a.addi(X0, X10, 8);
    a.bl("h_rt_alloc");
    a.str(X24, X0, 0);                // [base] = length
    a.addi(X1, X0, 8);                // destination bytes
    a.addi(X9, SP, kOutOff);          // source bytes
    a.mov(X10, X1);
    a.movz(X11, 0);
    a.bind(l_copy);
    a.cmp(X11, X24);
    a.bcond(GE, l_copyDone);
    a.add(X12, X9, X11);
    a.ldrb(X13, X12, 0);
    a.add(X14, X10, X11);
    a.strb(X13, X14, 0);
    a.addi(X11, X11, 1);
    a.b(l_copy);
    a.bind(l_copyDone);
    a.addi(X0, X0, 8);                // return H String pointer

    // ---------------------------------------------------------------- epilogue
    a.addi(SP, SP, kFrameBytes);
    for (int i = 0; i < 10; ++i) a.ldr(X19 + i, SP, static_cast<uint32_t>(i * 8));
    a.addi(SP, SP, 96);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();
}
