#include "native_rt_math.hpp"

// Implementation of the native double-precision math runtime.
// See native_rt_math.hpp for the public ABI, algorithms, accuracy and known
// limitations.  This file only uses the public a64::Asm API (including the
// double FMA forms fmadd/fmsub); every routine is emitted as AArch64 machine
// code and the module is self-contained (no libc/libm, no syscalls, no
// external runtime helpers).
//
// Layout of the emitted code:
//   .rtm_sincos_core   internal: x0 = bits -> x0 = sin bits, x1 = cos bits,
//                      x2 = quadrant q (0..3).  Saves x19-x30/SP.
//   h_rt_sin/cos/tan    public wrappers around the core (tan = sin / cos).
//   h_rt_log           public; self-contained.
//   h_rt_exp           public; self-contained.
//   h_rt_pow           public; calls h_rt_log / h_rt_exp from this module.
//   .bytes_N           read-only 1344-bit table of 2/pi (two leading zero
//                      bits + t_1..t_1280, padded) emitted via addBytes and
//                      used by the Payne-Hanek large-argument reduction.
//
// All double constants are loaded from their IEEE-754 bit patterns with
// movImm + fmovDX; no data loads are needed except the 2/pi table.

#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace a64;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

// Save/restore X29/X30 plus the requested callee-saved registers, keeping SP
// 16-byte aligned across the frame (same convention as native_runtime.cpp and
// the other native_rt_* modules).
void saveRegs(Asm& a, const std::vector<int>& regs) {
    a.stpPre(X29, X30, SP, -16);
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    if (bytes > 0) {
        a.subi(SP, SP, static_cast<uint32_t>(bytes));
        for (size_t i = 0; i < regs.size(); ++i)
            a.str(regs[i], SP, static_cast<uint32_t>(i * 8));
    }
}

void restoreRegs(Asm& a, const std::vector<int>& regs) {
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    if (bytes > 0) {
        for (size_t i = 0; i < regs.size(); ++i)
            a.ldr(regs[i], SP, static_cast<uint32_t>(i * 8));
        a.addi(SP, SP, static_cast<uint32_t>(bytes));
    }
    a.ldpPost(X29, X30, SP, 16);
}

// Load the double whose IEEE-754 bit pattern is `bits` into d.  Clobbers X16.
void loadConst(Asm& a, int d, uint64_t bits) {
    a.movImm(X16, bits);
    a.fmovDX(d, X16);
}

// IEEE-754 binary64 bit patterns of the constants used below.
constexpr uint64_t kOne = 0x3FF0000000000000ULL;
constexpr uint64_t kHalf = 0x3FE0000000000000ULL;
constexpr uint64_t kNegInf = 0xFFF0000000000000ULL;
constexpr uint64_t kPosInf = 0x7FF0000000000000ULL;
constexpr uint64_t kQuietNaN = 0x7FF8000000000000ULL;
constexpr uint64_t kSignBit = 0x8000000000000000ULL;
constexpr uint64_t kAbsMask = 0x7FFFFFFFFFFFFFFFULL;
constexpr uint64_t kExpMask = 0x7FF0000000000000ULL;
constexpr uint64_t kMantMask = 0x000FFFFFFFFFFFFFULL;

// pi/2 split into three doubles (Cody-Waite): exact FMA products k*PIO2_i are
// subtracted from x in sequence, yielding r = x - k*pi/2 accurately.
constexpr uint64_t kInvPio2 = 0x3FE45F306DC9C883ULL;  // 2/pi
constexpr uint64_t kPio2_1 = 0x3FF921FB54442D18ULL;   // nearest double to pi/2
constexpr uint64_t kPio2_2 = 0x3C91A62633145C07ULL;   // pi/2 - PIO2_1
constexpr uint64_t kPio2_3 = 0xB91F1976B7ED8FBCULL;   // pi/2 - PIO2_1 - PIO2_2
constexpr uint64_t kPio4 = 0x3FE921FB54442D18ULL;     // pi/4
constexpr uint64_t kNegPio4 = 0xBFE921FB54442D18ULL;

// ln(2) split for log/exp:
//   kLn2Hi has 42 significant bits (multiple of 2^-42), so e*kLn2Hi is exact
//   for every binary64 exponent e in [-1074, 1023];
//   kLn2Lo = ln(2) - kLn2Hi rounded to double.
constexpr uint64_t kLn2Hi = 0x3FE62E42FEFA3800ULL;
constexpr uint64_t kLn2Lo = 0x3D2EF35793C76730ULL;
constexpr uint64_t kLog2E = 0x3FF71547652B82FEULL;   // 1/ln(2)
constexpr uint64_t kSqrt2 = 0x3FF6A09E667F3BCDULL;   // sqrt(2)

// Taylor coefficients for sin(r) = r + r^3 * P_s(r^2):
//   c_k = (-1)^k / (2k+1)!, k = 1..9 (r^3 .. r^19), stored low -> high.
constexpr uint64_t kSinCoeffs[9] = {
    0xBFC5555555555555ULL,  // -1/3!
    0x3F81111111111111ULL,  // +1/5!
    0xBF2A01A01A01A01AULL,  // -1/7!
    0x3EC71DE3A556C734ULL,  // +1/9!
    0xBE5AE64567F544E4ULL,  // -1/11!
    0x3DE6124613A86D09ULL,  // +1/13!
    0xBD6AE7F3E733B81FULL,  // -1/15!
    0x3CE952C77030AD4AULL,  // +1/17!
    0xBC62F49B46814157ULL,  // -1/19!
};
// Taylor coefficients for cos(r) = 1 + r^2 * P_c(r^2):
//   c_k = (-1)^k / (2k)!, k = 1..9 (r^2 .. r^18), stored low -> high.
constexpr uint64_t kCosCoeffs[9] = {
    0xBFE0000000000000ULL,  // -1/2!
    0x3FA5555555555555ULL,  // +1/4!
    0xBF56C16C16C16C17ULL,  // -1/6!
    0x3EFA01A01A01A01AULL,  // +1/8!
    0xBE927E4FB7789F5CULL,  // -1/10!
    0x3E21EED8EFF8D898ULL,  // +1/12!
    0xBDA93974A8C07C9DULL,  // -1/14!
    0x3D2AE7F3E733B81FULL,  // +1/16!
    0xBCA6827863B97D97ULL,  // -1/18!
};
// Taylor coefficients 1/i! for exp(r), i = 0..14 (stored low -> high).
constexpr uint64_t kExpCoeffs[15] = {
    0x3FF0000000000000ULL,  // 1/0!
    0x3FF0000000000000ULL,  // 1/1!
    0x3FE0000000000000ULL,  // 1/2!
    0x3FC5555555555555ULL,  // 1/3!
    0x3FA5555555555555ULL,  // 1/4!
    0x3F81111111111111ULL,  // 1/5!
    0x3F56C16C16C16C17ULL,  // 1/6!
    0x3F2A01A01A01A01AULL,  // 1/7!
    0x3EFA01A01A01A01AULL,  // 1/8!
    0x3EC71DE3A556C734ULL,  // 1/9!
    0x3E927E4FB7789F5CULL,  // 1/10!
    0x3E5AE64567F544E4ULL,  // 1/11!
    0x3E21EED8EFF8D898ULL,  // 1/12!
    0x3DE6124613A86D09ULL,  // 1/13!
    0x3DA93974A8C07C9DULL,  // 1/14!
};
// atanh series coefficients 1/(2k+1), k = 0..10 (stored low -> high):
//   ln(m) = 2u * sum_{k=0..10} u^(2k)/(2k+1), u = (m-1)/(m+1).
constexpr uint64_t kLogCoeffs[11] = {
    0x3FF0000000000000ULL,  // 1/1
    0x3FD5555555555555ULL,  // 1/3
    0x3FC999999999999AULL,  // 1/5
    0x3FC2492492492492ULL,  // 1/7
    0x3FBC71C71C71C71CULL,  // 1/9
    0x3FB745D1745D1746ULL,  // 1/11
    0x3FB3B13B13B13B14ULL,  // 1/13
    0x3FB1111111111111ULL,  // 1/15
    0x3FAE1E1E1E1E1E1EULL,  // 1/17
    0x3FAAF286BCA1AF28ULL,  // 1/19
    0x3FA8618618618618ULL,  // 1/21
};

// 2/pi = 0.t_1 t_2 t_3 ... ; the table stores a 1344-bit prefix prefixed with
// two leading zero bits (so t_1 is bit 2, t_k is bit k+1 when counted from the
// MSB of the 1344-bit string).  Each 64-bit word is stored little-endian in
// the data segment and loaded as a u64; word[0] holds the most significant 64
// bits.  The leading zeros let the Payne-Hanek window at bit offset E-2 be
// read with the same "extract 128 bits starting at bit offset E" routine for
// all exponents E >= 0 (E = unbiased exponent - 52).
constexpr uint64_t kTwoOverPiWords[21] = {
    0x28BE60DB9391054AULL,  // 00 t_1 .. t_62
    0x7F09D5F47D4D3770ULL,
    0x36D8A5664F10E410ULL,
    0x7F9458EAF7AEF158ULL,
    0x6DC91B8E909374B8ULL,
    0x01924BBA82746487ULL,
    0x3F877AC72C4A69CFULL,
    0xBA208D7D4BAED121ULL,
    0x3A671C09AD17DF90ULL,
    0x4E64758E60D4CE7DULL,
    0x272117E2EF7E4A0EULL,
    0xC7FE25FFF7816603ULL,
    0xFBCBC462D6829B47ULL,
    0xDB4D9FB3C9F2C26DULL,
    0xD3D18FD9A797FA8BULL,
    0x5D49EEB1FAF97C5EULL,
    0xCF41CE7DE294A4BAULL,
    0x9AFED7EC47E35742ULL,
    0x1580CC11BF1EDAEAULL,
    0xFC33EF0826BD0D87ULL,
    0x4000000000000000ULL,
};

// Emit one limb step of the 53x128-bit product used by Payne-Hanek:
//
//   raw = m0 * uCur + (hasPrev ? m1 * uPrev : 0) + carry
//   limbOut = raw & 0xFFFFFFFF
//   carry   = (raw >> 32) + (raw >= 2^64 ? 2^32 : 0)
//
// X14 holds the incoming/outgoing carry, X16 = 0xFFFFFFFF, X17 = 32, X25 =
// m0, X26 = m1.  X0-X7 are scratch; uCur/uPrev/limbOut must not alias them.
void emitMulStep(Asm& a, int m0, int m1, int uCur, int uPrev, bool hasPrev, int limbOut) {
    a.mul(X0, m0, uCur);
    if (hasPrev) {
        a.mul(X1, m1, uPrev);
        a.add(X2, X0, X1);
        a.cmp(X2, X0);
        a.cset(X3, CC);  // c1 = (s + t) overflowed
        a.add(X4, X2, X14);
        a.cmp(X4, X2);
        a.cset(X5, CC);  // c2 = (+ carry) overflowed (c1 and c2 are exclusive)
        a.orr(X3, X3, X5);
        a.mov(X6, X4);
    } else {
        a.add(X6, X0, X14);
        a.cmp(X6, X0);
        a.cset(X3, CC);
    }
    a.and_(limbOut, X6, X16);
    a.lsrv(X7, X6, X17);
    a.lslv(X3, X3, X17);
    a.orr(X14, X7, X3);
}

// ---------------------------------------------------------------------------
// sin/cos/tan: shared reduction + polynomial core
// ---------------------------------------------------------------------------
void emitSincosCore(Asm& a, const std::string& twoOverPiLabel) {
    const std::vector<int> saved = {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28};
    const std::string l_zero = a.newLabel("rtm_sc_zero");
    const std::string l_nonfinite = a.newLabel("rtm_sc_nonfinite");
    const std::string l_ph = a.newLabel("rtm_sc_ph");
    const std::string l_ph_b0 = a.newLabel("rtm_sc_ph_b0");
    const std::string l_ph_shift_done = a.newLabel("rtm_sc_ph_shift");
    const std::string l_ph_no_adj = a.newLabel("rtm_sc_ph_noadj");
    const std::string l_ph_neg = a.newLabel("rtm_sc_ph_neg");
    const std::string l_adj = a.newLabel("rtm_sc_adj");
    const std::string l_adj_pos = a.newLabel("rtm_sc_adj_pos");
    const std::string l_adj_neg = a.newLabel("rtm_sc_adj_neg");
    const std::string l_adj_done = a.newLabel("rtm_sc_adj_done");
    const std::string l_compute_sc = a.newLabel("rtm_sc_compute");
    const std::string l_epilogue = a.newLabel("rtm_sc_epilogue");
    const std::string l_nan_in = a.newLabel("rtm_sc_nanin");

    // Internal: x0 = bits(x); returns x0 = bits(sin x), x1 = bits(cos x),
    // x2 = quadrant q = round(x*2/pi) mod 4.  Preserves x19-x30 and SP.
    a.bind(".rtm_sincos_core");
    saveRegs(a, saved);

    a.mov(X19, X0);  // original input bits (sign preserved)
    a.movImm(X5, kAbsMask);
    a.and_(X4, X19, X5);  // |x| bits

    // Exact zero: sin(±0) = ±0, cos(±0) = 1 (explicit to preserve -0).
    a.cbz(X4, l_zero);
    // Infinity or NaN: sin/cos are NaN.
    a.movImm(X5, kExpMask);
    a.cmp(X4, X5);
    a.bcond(GE, l_nonfinite);

    // Fast path for |x| < 2^52; Payne-Hanek above that.
    a.movImm(X5, 0x4330000000000000ULL);  // 2^52
    a.cmp(X4, X5);
    a.bcond(GE, l_ph);

    // ---------------- Cody-Waite path ----------------
    // k = round(x * 2/pi) (frinta = round to nearest, ties away from zero)
    a.fmovDX(D0, X19);
    loadConst(a, D1, kInvPio2);
    a.fmul(D2, D0, D1);
    a.frinta(D3, D2);
    a.fcvtzs(X6, D3);  // k (int64); exact since |k| < 2^52
    // r = ((x - k*PIO2_1) - k*PIO2_2) - k*PIO2_3, each product exact in FMA.
    loadConst(a, D4, kPio2_1);
    loadConst(a, D5, kPio2_2);
    loadConst(a, D6, kPio2_3);
    a.fmsub(D10, D3, D4, D0);
    a.fmsub(D10, D3, D5, D10);
    a.fmsub(D10, D3, D6, D10);

    // Correct k if the rounded k was off by one: move r into [-pi/4, pi/4].
    loadConst(a, D7, kPio4);
    loadConst(a, D8, kNegPio4);
    a.bind(l_adj);
    a.fcmp(D10, D7);
    a.bcond(GT, l_adj_pos);
    a.fcmp(D10, D8);
    a.bcond(LT, l_adj_neg);
    a.b(l_adj_done);
    a.bind(l_adj_pos);
    a.fsub(D10, D10, D4);
    a.fsub(D10, D10, D5);
    a.addi(X6, X6, 1);
    a.b(l_adj);
    a.bind(l_adj_neg);
    a.fadd(D10, D10, D4);
    a.fadd(D10, D10, D5);
    a.subi(X6, X6, 1);
    a.b(l_adj);
    a.bind(l_adj_done);
    a.movz(X7, 3);
    a.and_(X2, X6, X7);  // q = k mod 4 (two's complement: works for k < 0)
    a.b(l_compute_sc);

    // ---------------- Payne-Hanek path (|x| >= 2^52) ----------------
    // x = M * 2^E with M the 53-bit significand and E = biased_exp - 1075 >= 0.
    // The table is read at bit offset E: the first two bits are t_{E-1}, t_E,
    // followed by t_{E+1}..t_{E+126}; 128 bits of frac(2^(E-2) * 2/pi).
    // Multiplying by M and reading the product's top fractional bits yields
    // x*(2/pi) mod 4 to ~62 fractional bits.
    a.bind(l_ph);
    a.movImm(X5, 63);
    a.lsrv(X20, X19, X5);  // sign (0/1)
    a.movImm(X5, 52);
    a.lsrv(X21, X4, X5);
    a.movImm(X5, 0x7FFULL);
    a.and_(X21, X21, X5);
    a.movImm(X5, 1075);
    a.sub(X22, X21, X5);  // E
    a.movImm(X5, kMantMask);
    a.and_(X21, X4, X5);
    a.movImm(X5, 0x0010000000000000ULL);
    a.orr(X21, X21, X5);  // M
    a.movImm(X5, 0xFFFFFFFFULL);
    a.and_(X25, X21, X5);  // m0
    a.movImm(X5, 32);
    a.lsrv(X26, X21, X5);  // m1

    // Extract 128 bits of 2/pi starting at bit offset E from the table.
    a.movImm(X5, 6);
    a.lsrv(X6, X22, X5);  // w = E >> 6
    a.movImm(X5, 63);
    a.and_(X7, X22, X5);  // b = E & 63
    a.movAbs(X23, twoOverPiLabel);
    a.movz(X5, 3);
    a.lslv(X8, X6, X5);
    a.add(X8, X23, X8);   // &table[w]
    a.ldr(X9, X8, 0);     // A
    a.ldr(X10, X8, 8);    // B
    a.ldr(X11, X8, 16);   // C
    a.cbz(X7, l_ph_b0);
    a.movImm(X5, 64);
    a.sub(X6, X5, X7);    // 64 - b
    a.lslv(X9, X9, X7);
    a.lsrv(X12, X10, X6);
    a.orr(X24, X9, X12);  // X_hi = (A << b) | (B >> (64-b))
    a.lslv(X10, X10, X7);
    a.lsrv(X13, X11, X6);
    a.orr(X15, X10, X13);  // X_lo = (B << b) | (C >> (64-b))
    a.b(l_ph_shift_done);
    a.bind(l_ph_b0);
    a.mov(X24, X9);
    a.mov(X15, X10);
    a.bind(l_ph_shift_done);

    // 32-bit limbs of the 128-bit window: u0..u3.
    a.movImm(X5, 0xFFFFFFFFULL);
    a.and_(X27, X15, X5);  // u0
    a.movImm(X5, 32);
    a.lsrv(X28, X15, X5);  // u1
    a.movImm(X5, 0xFFFFFFFFULL);
    a.and_(X12, X24, X5);  // u2
    a.movImm(X5, 32);
    a.lsrv(X13, X24, X5);  // u3

    // P = M * window (up to 181 bits) in 32-bit limbs; we need limbs 2,3,4.
    a.movImm(X16, 0xFFFFFFFFULL);
    a.movImm(X17, 32);
    a.movz(X14, 0);  // carry
    emitMulStep(a, X25, X26, X27, -1, false, X11);  // k=0 (limb0 discarded)
    emitMulStep(a, X25, X26, X28, X27, true, X11);  // k=1 (limb1 discarded)
    emitMulStep(a, X25, X26, X12, X28, true, X8);   // k=2 -> limb2
    emitMulStep(a, X25, X26, X13, X12, true, X9);   // k=3 -> limb3
    a.mul(X0, X26, X13);  // k=4: m1*u3 + carry -> limb4 (low 2 bits used)
    a.add(X6, X0, X14);
    a.and_(X10, X6, X16);

    // q_raw = bits 127,126 of P = (limb3 >> 30) & 3.
    a.movImm(X5, 30);
    a.lsrv(X6, X9, X5);
    a.movz(X5, 3);
    a.and_(X11, X6, X5);  // q_raw
    // f = frac(y) to 62 bits: P bits 125..64, as a 62-bit integer.
    a.movImm(X5, 0x3FFFFFFFULL);
    a.and_(X6, X9, X5);
    a.movz(X5, 32);
    a.lslv(X6, X6, X5);
    a.orr(X6, X6, X8);  // V62
    a.scvtf(D0, X6);
    loadConst(a, D1, 0x3C10000000000000ULL);  // 2^-62
    a.fmul(D0, D0, D1);                       // frac in [0,1)
    loadConst(a, D2, kHalf);
    a.fcmp(D0, D2);
    a.bcond(LE, l_ph_no_adj);
    loadConst(a, D2, kOne);
    a.fsub(D0, D0, D2);  // frac -= 1
    a.addi(X11, X11, 1);
    a.bind(l_ph_no_adj);
    a.movz(X5, 3);
    a.and_(X11, X11, X5);  // q_abs
    // r_abs = frac * pi/2 using the 2-term pi/2 split.
    loadConst(a, D3, kPio2_1);
    loadConst(a, D4, kPio2_2);
    a.fmul(D10, D0, D3);
    a.fmadd(D10, D0, D4, D10);
    // Apply the sign of x: r = -r_abs, q = (-q_abs) mod 4 when x < 0.
    a.cbnz(X20, l_ph_neg);
    a.mov(X2, X11);
    a.b(l_compute_sc);
    a.bind(l_ph_neg);
    a.fneg(D10, D10);
    a.neg(X7, X11);
    a.movz(X5, 3);
    a.and_(X7, X7, X5);
    a.mov(X2, X7);
    a.b(l_compute_sc);

    // ---------------- common: sin(r), cos(r), quadrant symmetry ----------------
    // D10 = r, X2 = q.
    a.bind(l_compute_sc);
    a.fmul(D11, D10, D10);  // t = r^2
    a.fmul(D12, D10, D11);  // v = r^3
    // P_s(t) = c9 t^8 + ... + c1 (Horner, high -> low).
    loadConst(a, D0, kSinCoeffs[8]);
    for (int i = 7; i >= 0; --i) {
        loadConst(a, D1, kSinCoeffs[i]);
        a.fmadd(D0, D0, D11, D1);
    }
    a.fmadd(D2, D12, D0, D10);  // s0 = r + r^3 * P_s(t)
    // P_c(t) = c9 t^8 + ... + c1.
    loadConst(a, D0, kCosCoeffs[8]);
    for (int i = 7; i >= 0; --i) {
        loadConst(a, D1, kCosCoeffs[i]);
        a.fmadd(D0, D0, D11, D1);
    }
    loadConst(a, D1, kOne);
    a.fmadd(D3, D11, D0, D1);  // c0 = 1 + t * P_c(t)

    // Select sin/cos by quadrant using integer bit operations:
    //   bit0 = q & 1: bit0 ? (sin, cos) = (c0, -s0) : (s0, c0)
    //   bit1 = q & 2: if set, negate both.
    a.fmovXD(X3, D2);  // s0 bits
    a.fmovXD(X4, D3);  // c0 bits
    a.movImm(X5, kSignBit);
    a.eor(X6, X3, X5);  // -s0 bits
    a.eor(X7, X4, X5);  // -c0 bits
    a.movz(X8, 1);
    a.and_(X9, X2, X8);  // bit0
    a.cmpi(X9, 0);
    a.csel(X0, X4, X3, NE);  // sin: bit0 ? c0 : s0
    a.csel(X1, X6, X4, NE);  // cos: bit0 ? -s0 : c0
    a.lsrv(X9, X2, X8);  // q >> 1 = bit1 (0/1)
    a.movImm(X10, 63);
    a.lslv(X9, X9, X10);  // sign mask if bit1
    a.eor(X0, X0, X9);
    a.eor(X1, X1, X9);
    a.b(l_epilogue);

    // ---------------- special values / epilogue ----------------
    a.bind(l_zero);
    a.mov(X0, X19);  // ±0 preserved
    a.movImm(X1, kOne);
    a.movz(X2, 0);
    a.b(l_epilogue);
    a.bind(l_nonfinite);
    // NaN input: return the input NaN quieted (sign + payload preserved, like
    // glibc); +-inf: canonical positive quiet NaN.
    a.movImm(X5, kExpMask);
    a.cmp(X4, X5);
    a.bcond(NE, l_nan_in);
    a.movImm(X0, kQuietNaN);
    a.mov(X1, X0);
    a.movz(X2, 0);
    a.b(l_epilogue);
    a.bind(l_nan_in);
    a.movImm(X5, 0x0008000000000000ULL);  // quiet bit
    a.orr(X0, X19, X5);
    a.mov(X1, X0);
    a.movz(X2, 0);
    a.bind(l_epilogue);
    restoreRegs(a, saved);
    a.ret();
}

void emitTrigWrappers(Asm& a) {
    // h_rt_sin(x0 = bits) -> x0 = bits
    a.bind("h_rt_sin");
    a.stpPre(X29, X30, SP, -16);
    a.bl(".rtm_sincos_core");
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    // h_rt_cos(x0 = bits) -> x0 = bits
    a.bind("h_rt_cos");
    a.stpPre(X29, X30, SP, -16);
    a.bl(".rtm_sincos_core");
    a.mov(X0, X1);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    // h_rt_tan(x0 = bits) -> x0 = bits; tan = sin / cos (both from the core).
    a.bind("h_rt_tan");
    a.stpPre(X29, X30, SP, -16);
    a.bl(".rtm_sincos_core");
    a.fmovDX(D0, X0);
    a.fmovDX(D1, X1);
    a.fdiv(D0, D0, D1);
    a.fmovXD(X0, D0);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();
}

// ---------------------------------------------------------------------------
// h_rt_log
// ---------------------------------------------------------------------------
void emitLog(Asm& a) {
    const std::string l_epilogue = a.newLabel("rtm_log_epilogue");
    const std::string l_neginf = a.newLabel("rtm_log_neginf");
    const std::string l_nan = a.newLabel("rtm_log_nan");
    const std::string l_nan_in = a.newLabel("rtm_log_nanin");
    const std::string l_nonfinite = a.newLabel("rtm_log_nonfinite");
    const std::string l_have_e = a.newLabel("rtm_log_have_e");
    const std::string l_m_ok = a.newLabel("rtm_log_m_ok");

    a.bind("h_rt_log");
    a.stpPre(X29, X30, SP, -16);

    a.mov(X1, X0);  // bits
    a.movImm(X2, kAbsMask);
    a.and_(X3, X1, X2);  // |bits|
    a.cbz(X3, l_neginf);  // ±0 -> -inf
    a.movImm(X2, kExpMask);
    a.cmp(X3, X2);
    a.bcond(GE, l_nonfinite);
    // Negative finite numbers -> NaN.
    a.movImm(X2, 63);
    a.lsrv(X4, X1, X2);
    a.cbnz(X4, l_nan);

    // Positive finite: x = m * 2^e.
    a.fmovDX(D0, X1);
    a.movImm(X2, 52);
    a.lsrv(X5, X1, X2);
    a.movImm(X2, 0x7FFULL);
    a.and_(X5, X5, X2);  // E_field
    a.movImm(X2, 1023);
    a.sub(X6, X5, X2);  // e = E_field - 1023 (normal)
    a.cbnz(X5, l_have_e);
    // Subnormal: multiply by 2^52 (exact), then e = E_field - 1075.
    loadConst(a, D1, 0x4330000000000000ULL);  // 2^52
    a.fmul(D0, D0, D1);
    a.fmovXD(X1, D0);
    a.movImm(X2, 52);
    a.lsrv(X5, X1, X2);
    a.movImm(X2, 0x7FFULL);
    a.and_(X5, X5, X2);
    a.movImm(X2, 1075);
    a.sub(X6, X5, X2);
    a.bind(l_have_e);

    // m in [1, 2); normalize to [sqrt(1/2), sqrt(2)).
    a.movImm(X2, kMantMask);
    a.and_(X7, X1, X2);
    a.movImm(X2, 0x3FF0000000000000ULL);
    a.orr(X7, X7, X2);
    a.fmovDX(D1, X7);
    loadConst(a, D2, kSqrt2);
    a.fcmp(D1, D2);
    a.bcond(LE, l_m_ok);
    loadConst(a, D2, kHalf);
    a.fmul(D1, D1, D2);  // m *= 0.5 (exact)
    a.addi(X6, X6, 1);
    a.bind(l_m_ok);

    // u = (m-1)/(m+1), t = u^2, ln(m) = 2u * P(t).
    loadConst(a, D2, kOne);
    a.fsub(D3, D1, D2);  // m - 1 (exact for m in [sqrt(1/2), sqrt(2)])
    a.fadd(D4, D1, D2);  // m + 1
    a.fdiv(D5, D3, D4);  // u
    a.fmul(D6, D5, D5);  // t
    loadConst(a, D7, kLogCoeffs[10]);
    for (int i = 9; i >= 0; --i) {
        loadConst(a, D8, kLogCoeffs[i]);
        a.fmadd(D7, D7, D6, D8);
    }
    a.fadd(D9, D5, D5);  // 2u (exact)
    a.fmul(D9, D9, D7);  // ln(m)

    // ln(x) = e*LN2_HI + (ln(m) + e*LN2_LO).  e*LN2_HI is exact.
    a.scvtf(D10, X6);  // (double)e
    loadConst(a, D11, kLn2Hi);
    a.fmul(D12, D10, D11);  // p_hi = e*LN2_HI
    loadConst(a, D11, kLn2Lo);
    a.fmadd(D9, D10, D11, D9);  // s = ln(m) + e*LN2_LO
    a.fadd(D0, D12, D9);
    a.fmovXD(X0, D0);
    a.b(l_epilogue);

    a.bind(l_neginf);
    a.movImm(X0, kNegInf);
    a.b(l_epilogue);
    a.bind(l_nan);
    a.movImm(X0, kQuietNaN);
    a.b(l_epilogue);
    a.bind(l_nan_in);
    // NaN input: quieted input NaN (sign + payload preserved, like glibc).
    a.movImm(X2, 0x0008000000000000ULL);
    a.orr(X0, X1, X2);
    a.b(l_epilogue);
    a.bind(l_nonfinite);
    // X3 = |bits|; NaN if mantissa != 0; -inf -> NaN; +inf -> +inf.
    a.movImm(X2, kMantMask);
    a.and_(X4, X3, X2);
    a.cbnz(X4, l_nan_in);
    a.movImm(X2, 63);
    a.lsrv(X4, X1, X2);
    a.cbnz(X4, l_nan);
    a.movImm(X0, kPosInf);
    a.bind(l_epilogue);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();
}

// ---------------------------------------------------------------------------
// h_rt_exp
// ---------------------------------------------------------------------------
void emitExp(Asm& a) {
    const std::string l_epilogue = a.newLabel("rtm_exp_epilogue");
    const std::string l_nonfinite = a.newLabel("rtm_exp_nonfinite");
    const std::string l_nan = a.newLabel("rtm_exp_nan");
    const std::string l_posinf = a.newLabel("rtm_exp_posinf");
    const std::string l_zero = a.newLabel("rtm_exp_zero");
    const std::string l_kbig = a.newLabel("rtm_exp_kbig");
    const std::string l_ksmall = a.newLabel("rtm_exp_ksmall");

    a.bind("h_rt_exp");
    a.stpPre(X29, X30, SP, -16);

    a.mov(X1, X0);  // bits
    a.movImm(X2, kAbsMask);
    a.and_(X3, X1, X2);  // |bits|
    a.movImm(X2, kExpMask);
    a.cmp(X3, X2);
    a.bcond(GE, l_nonfinite);

    // Quick range cutoffs with huge margins so the general path only sees
    // |x| <= 746.  exp(x) rounds to +inf for x > 710 and to +0 for x < -746.
    a.fmovDX(D0, X1);
    loadConst(a, D1, 0x4086300000000000ULL);  // 710.0
    a.fcmp(D0, D1);
    a.bcond(GT, l_posinf);
    loadConst(a, D1, 0xC087500000000000ULL);  // -746.0
    a.fcmp(D0, D1);
    a.bcond(LT, l_zero);

    // k = round(x / ln2), r = x - k*ln2 (two-part, FMA).
    loadConst(a, D1, kLog2E);
    a.fmul(D2, D0, D1);
    a.frinta(D3, D2);
    a.fcvtzs(X4, D3);  // k, |k| <= 1077
    loadConst(a, D5, kLn2Hi);
    loadConst(a, D6, kLn2Lo);
    a.fmsub(D7, D3, D5, D0);  // r = x - k*LN2_HI
    a.fmsub(D7, D3, D6, D7);  // r -= k*LN2_LO

    // e^r = sum_{i=0..14} r^i / i! (Horner, high -> low).
    loadConst(a, D8, kExpCoeffs[14]);
    for (int i = 13; i >= 0; --i) {
        loadConst(a, D9, kExpCoeffs[i]);
        a.fmadd(D8, D8, D7, D9);
    }

    // Scale by 2^k.
    a.cmpi(X4, 1024);
    a.bcond(GE, l_kbig);
    a.movImm(X5, static_cast<uint64_t>(static_cast<int64_t>(-1022)));
    a.cmp(X4, X5);
    a.bcond(LT, l_ksmall);
    // -1022 <= k <= 1023: result = e^r * 2^k.
    a.addi(X5, X4, 1023);
    a.movz(X6, 52);
    a.lslv(X5, X5, X6);
    a.fmovDX(D10, X5);
    a.fmul(D11, D8, D10);
    a.fmovXD(X0, D11);
    a.b(l_epilogue);

    a.bind(l_kbig);
    a.cmpi(X4, 1024);
    a.bcond(GT, l_posinf);  // k >= 1025 -> overflow
    // k == 1024: (e^r * 2) * 2^1023; 2^1024 itself is not a finite double.
    a.fadd(D10, D8, D8);
    loadConst(a, D11, 0x7FE0000000000000ULL);  // 2^1023
    a.fmul(D12, D10, D11);
    a.fmovXD(X0, D12);
    a.b(l_epilogue);

    a.bind(l_ksmall);
    a.movImm(X5, static_cast<uint64_t>(static_cast<int64_t>(-1075)));
    a.cmp(X4, X5);
    a.bcond(LT, l_zero);  // k <= -1076 -> underflow to +0
    // -1075 <= k <= -1023: (e^r * 2^-1022) * 2^(k+1022).
    // e^r * 2^-1022 is normal; one rounding occurs in the final multiply,
    // which handles subnormal results and ties-to-even correctly.
    loadConst(a, D10, 0x0010000000000000ULL);  // 2^-1022
    a.fmul(D11, D8, D10);
    a.movImm(X5, 2045);  // exponent field = k + 1022 + 1023
    a.add(X6, X4, X5);
    a.movz(X7, 52);
    a.lslv(X6, X6, X7);
    a.fmovDX(D10, X6);
    a.fmul(D12, D11, D10);
    a.fmovXD(X0, D12);
    a.b(l_epilogue);

    a.bind(l_posinf);
    a.movImm(X0, kPosInf);
    a.b(l_epilogue);
    a.bind(l_zero);
    a.movz(X0, 0);
    a.b(l_epilogue);
    a.bind(l_nonfinite);
    // X3 = |bits|; NaN if mantissa != 0; -inf -> +0; +inf -> +inf.
    a.movImm(X2, kMantMask);
    a.and_(X4, X3, X2);
    a.cbnz(X4, l_nan);
    a.movImm(X2, 63);
    a.lsrv(X4, X1, X2);
    a.cbnz(X4, l_zero);
    a.b(l_posinf);
    a.bind(l_nan);
    // NaN input: quieted input NaN (sign + payload preserved, like glibc).
    a.movImm(X2, 0x0008000000000000ULL);
    a.orr(X0, X1, X2);
    a.bind(l_epilogue);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();
}

// ---------------------------------------------------------------------------
// h_rt_pow (optional helper for generic pow)
// ---------------------------------------------------------------------------
void emitPow(Asm& a) {
    const std::vector<int> saved = {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28};
    const std::string l_one = a.newLabel("rtm_pow_one");
    const std::string l_nan = a.newLabel("rtm_pow_nan");
    const std::string l_nan_x = a.newLabel("rtm_pow_nanx");
    const std::string l_nan_y = a.newLabel("rtm_pow_nany");
    const std::string l_chk_ysnan = a.newLabel("rtm_pow_chkysnan");
    const std::string l_not_snan = a.newLabel("rtm_pow_notsnan");
    const std::string l_p0 = a.newLabel("rtm_pow_p0");
    const std::string l_n0 = a.newLabel("rtm_pow_n0");
    const std::string l_pinf = a.newLabel("rtm_pow_pinf");
    const std::string l_ninf = a.newLabel("rtm_pow_ninf");
    const std::string l_no_m1 = a.newLabel("rtm_pow_nom1");
    const std::string l_y_huge = a.newLabel("rtm_pow_yhuge");
    const std::string l_y_nonint = a.newLabel("rtm_pow_ynonint");
    const std::string l_y_done = a.newLabel("rtm_pow_ydone");
    const std::string l_xzero = a.newLabel("rtm_pow_xzero");
    const std::string l_xzero_pos = a.newLabel("rtm_pow_xzero_pos");
    const std::string l_xinf = a.newLabel("rtm_pow_xinf");
    const std::string l_xinf_pos = a.newLabel("rtm_pow_xinf_pos");
    const std::string l_yinf = a.newLabel("rtm_pow_yinf");
    const std::string l_yinf_gt1 = a.newLabel("rtm_pow_yinf_gt1");
    const std::string l_xneg_base = a.newLabel("rtm_pow_xneg");
    const std::string l_base_ready = a.newLabel("rtm_pow_base_ready");
    const std::string l_general = a.newLabel("rtm_pow_general");
    const std::string l_n_abs_ok = a.newLabel("rtm_pow_nabsok");
    const std::string l_int_loop = a.newLabel("rtm_pow_intloop");
    const std::string l_int_nomul = a.newLabel("rtm_pow_intnomul");
    const std::string l_int_done = a.newLabel("rtm_pow_intdone");
    const std::string l_int_pos = a.newLabel("rtm_pow_intpos");
    const std::string l_int_recip = a.newLabel("rtm_pow_intrecip");
    const std::string l_int_loop2 = a.newLabel("rtm_pow_intloop2");
    const std::string l_int_nomul2 = a.newLabel("rtm_pow_intnomul2");
    const std::string l_int_done2 = a.newLabel("rtm_pow_intdone2");
    const std::string l_apply_sign = a.newLabel("rtm_pow_apply_sign");
    const std::string l_epilogue = a.newLabel("rtm_pow_epilogue");

    a.bind("h_rt_pow");
    saveRegs(a, saved);
    // Register map in this routine:
    //   X19 = x bits (later |x| bits)     X20 = y bits
    //   X21 = result sign flag (0/1)      X22 = integer exponent n / loop counter
    //   X23 = y_is_integer                X24 = y_is_odd_integer
    //   X25 = |y| < 2^53 (small integer)  X26 = y_negative
    //   X27 = saved signed n
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.fmovDX(D0, X19);
    a.fmovDX(D1, X20);

    // Signaling NaN inputs: quiet and return the first sNaN (x before y)
    // before any special-case shortcut, matching glibc/libm (so pow(sNaN, 0)
    // and pow(1, sNaN) return the quieted NaN rather than 1).
    a.movImm(X5, kAbsMask);
    a.and_(X6, X20, X5);  // |y| bits
    a.and_(X7, X19, X5);  // |x| bits
    a.movImm(X5, kExpMask);
    a.cmp(X7, X5);
    a.bcond(LE, l_chk_ysnan);
    a.movImm(X4, 0x0008000000000000ULL);
    a.and_(X9, X7, X4);
    a.cbnz(X9, l_chk_ysnan);  // x NaN with quiet bit set -> not signaling
    a.orr(X0, X19, X4);
    a.b(l_epilogue);
    a.bind(l_chk_ysnan);
    a.cmp(X6, X5);
    a.bcond(LE, l_not_snan);
    a.movImm(X4, 0x0008000000000000ULL);
    a.and_(X9, X6, X4);
    a.cbnz(X9, l_not_snan);
    a.orr(X0, X20, X4);
    a.b(l_epilogue);
    a.bind(l_not_snan);

    // pow(x, ±0) = 1 for every x (including qNaN and ±inf).
    a.cbz(X6, l_one);
    // pow(1, y) = 1 for every y (including qNaN and ±inf).
    a.movImm(X5, kOne);
    a.cmp(X19, X5);
    a.bcond(EQ, l_one);
    // Quiet NaN propagation (glibc): if x is NaN return x; else if y is NaN
    // return y.
    a.movImm(X5, kExpMask);
    a.cmp(X7, X5);
    a.bcond(GT, l_nan_x);
    a.cmp(X6, X5);
    a.bcond(GT, l_nan_y);
    // pow(-1, ±inf) = 1.
    a.movImm(X5, 0xBFF0000000000000ULL);
    a.cmp(X19, X5);
    a.bcond(NE, l_no_m1);
    a.movImm(X5, kExpMask);
    a.cmp(X6, X5);
    a.bcond(EQ, l_one);
    a.bind(l_no_m1);

    // Classify y: integer? odd? |y| < 2^53?
    a.movImm(X5, 0x4340000000000000ULL);  // 2^53
    a.cmp(X6, X5);
    a.bcond(GE, l_y_huge);  // all doubles >= 2^53 are even integers
    a.fcvtzs(X22, D1);
    a.scvtf(D2, X22);
    a.fcmp(D2, D1);
    a.bcond(NE, l_y_nonint);
    a.movz(X23, 1);
    a.movImm(X5, 1);
    a.and_(X24, X22, X5);
    a.movz(X25, 1);
    a.b(l_y_done);
    a.bind(l_y_huge);
    a.movz(X23, 1);
    a.movz(X24, 0);
    a.movz(X25, 0);
    a.b(l_y_done);
    a.bind(l_y_nonint);
    a.movz(X23, 0);
    a.movz(X24, 0);
    a.movz(X25, 0);
    a.bind(l_y_done);
    // y negative? (sign bit; y == ±0 already handled; ±inf -> true here)
    a.movImm(X5, 63);
    a.lsrv(X26, X20, X5);

    // pow(±0, y)
    a.movImm(X5, kAbsMask);
    a.and_(X7, X19, X5);  // |x| bits
    a.cbz(X7, l_xzero);
    // pow(±inf, y)
    a.movImm(X5, kExpMask);
    a.cmp(X7, X5);
    a.bcond(EQ, l_xinf);
    // pow(x, ±inf) for finite x != ±1, 0
    a.movImm(X5, kAbsMask);
    a.and_(X8, X20, X5);
    a.movImm(X5, kExpMask);
    a.cmp(X8, X5);
    a.bcond(EQ, l_yinf);

    // Finite, non-zero x and finite y (not ±1 handled above).
    a.movImm(X5, kSignBit);
    a.and_(X6, X19, X5);
    a.cbnz(X6, l_xneg_base);
    a.movz(X21, 0);
    a.b(l_base_ready);
    a.bind(l_xneg_base);
    // Negative base: only integer exponents are valid (finite y).
    a.cbz(X23, l_nan);
    a.mov(X21, X24);  // sign = y odd
    a.movImm(X5, kAbsMask);
    a.and_(X19, X19, X5);  // |x| bits
    a.bind(l_base_ready);
    // General path: exp(y * ln(|x|)); also used for tiny/huge exponents.
    a.cbz(X25, l_general);

    // ---------------- integer exponent: binary exponentiation ----------------
    // D2 = base = |x|, D3 = result = 1.0
    a.fmovDX(D2, X19);
    loadConst(a, D3, kOne);
    a.mov(X27, X22);  // signed n
    a.cmp(X22, a64::XZR);
    a.bcond(GE, l_n_abs_ok);
    a.neg(X22, X22);
    a.bind(l_n_abs_ok);
    a.mov(X28, X22);  // |n|, needed if a reciprocal fallback re-runs the loop
    a.movz(X5, 1);
    a.bind(l_int_loop);
    a.cbz(X22, l_int_done);
    a.and_(X6, X22, X5);
    a.cbz(X6, l_int_nomul);
    a.fmul(D3, D3, D2);
    a.bind(l_int_nomul);
    a.lsrv(X22, X22, X5);
    a.cbz(X22, l_int_done);
    a.fmul(D2, D2, D2);
    a.b(l_int_loop);
    a.bind(l_int_done);
    a.cmp(X27, a64::XZR);
    a.bcond(GE, l_int_pos);
    // Negative exponent: result = 1 / |x|^|n| when |x|^|n| is finite.
    // If |x|^|n| overflowed, the true result is subnormal or zero:
    //   * for |n| <= 4096 recompute (1/x)^|n| by binary exponentiation (this is
    //     exact for powers of two such as pow(2,-1024) and has <= |n|*2^-53
    //     relative error otherwise);
    //   * for larger |n| fall back to exp(n*ln x), whose relative error is
    //     bounded by ~2^-53 * |n*ln x| (~1e-13 for non-zero subnormal results).
    a.fmovXD(X6, D3);
    a.movImm(X7, kPosInf);
    a.cmp(X6, X7);
    a.bcond(NE, l_int_recip);
    a.movImm(X5, 4096);
    a.cmp(X28, X5);
    a.bcond(GT, l_general);
    // Second exponentiation loop with base = 1/|x|, result = 1.0.
    a.fmovDX(D2, X19);
    loadConst(a, D4, kOne);
    a.fdiv(D2, D4, D2);  // 1/|x|
    loadConst(a, D3, kOne);
    a.mov(X22, X28);
    a.movz(X5, 1);
    a.bind(l_int_loop2);
    a.cbz(X22, l_int_done2);
    a.and_(X6, X22, X5);
    a.cbz(X6, l_int_nomul2);
    a.fmul(D3, D3, D2);
    a.bind(l_int_nomul2);
    a.lsrv(X22, X22, X5);
    a.cbz(X22, l_int_done2);
    a.fmul(D2, D2, D2);
    a.b(l_int_loop2);
    a.bind(l_int_done2);
    a.fmovXD(X0, D3);
    a.b(l_apply_sign);
    a.bind(l_int_recip);
    loadConst(a, D4, kOne);
    a.fdiv(D3, D4, D3);
    a.fmovXD(X0, D3);
    a.b(l_apply_sign);
    a.bind(l_int_pos);
    a.fmovXD(X0, D3);
    a.b(l_apply_sign);

    // ---------------- general path: exp(y * ln(|x|)) ----------------
    a.bind(l_general);
    a.mov(X0, X19);
    a.bl("h_rt_log");
    a.fmovDX(D0, X0);
    a.fmovDX(D1, X20);
    a.fmul(D0, D0, D1);
    a.fmovXD(X0, D0);
    a.bl("h_rt_exp");
    a.b(l_apply_sign);

    a.bind(l_apply_sign);
    a.cbz(X21, l_epilogue);
    a.movImm(X5, kSignBit);
    a.eor(X0, X0, X5);
    a.b(l_epilogue);

    // ---------------- special-value results ----------------
    a.bind(l_xzero);
    // X7 = |x| bits = 0; X24 = y odd; X26 = y negative.
    a.movImm(X5, kSignBit);
    a.and_(X6, X19, X5);  // sign of x (nonzero only for -0 here)
    a.cbz(X6, l_xzero_pos);
    a.cbz(X24, l_xzero_pos);  // -0 with even/non-integer y -> positive result
    a.cbnz(X26, l_ninf);      // -0 with negative odd integer -> -inf
    a.b(l_n0);                // -0 with positive odd integer -> -0
    a.bind(l_xzero_pos);
    a.cbnz(X26, l_pinf);
    a.b(l_p0);

    a.bind(l_xinf);
    // X7 = |x| bits = inf; X24 = y odd; X26 = y negative.
    a.movImm(X5, kSignBit);
    a.and_(X6, X19, X5);
    a.cbz(X6, l_xinf_pos);
    a.cbz(X24, l_xinf_pos);
    a.cbnz(X26, l_n0);  // (-inf)^(negative odd) = -0
    a.b(l_ninf);        // (-inf)^(positive odd) = -inf
    a.bind(l_xinf_pos);
    a.cbnz(X26, l_p0);
    a.b(l_pinf);

    a.bind(l_yinf);
    // Finite x != ±1, 0; y = ±inf.  |x| > 1 -> y_neg ? +0 : +inf; else 0/inf.
    a.movImm(X5, kAbsMask);
    a.and_(X6, X19, X5);
    a.movImm(X5, kOne);
    a.cmp(X6, X5);
    a.bcond(GT, l_yinf_gt1);
    a.cbnz(X26, l_pinf);
    a.b(l_p0);
    a.bind(l_yinf_gt1);
    a.cbnz(X26, l_p0);
    a.b(l_pinf);

    a.bind(l_one);
    a.movImm(X0, kOne);
    a.b(l_epilogue);
    a.bind(l_nan);
    a.movImm(X0, kQuietNaN);
    a.b(l_epilogue);
    a.bind(l_nan_y);
    a.movImm(X5, 0x0008000000000000ULL);
    a.orr(X0, X20, X5);  // quieted exponent NaN (sign + payload preserved)
    a.b(l_epilogue);
    a.bind(l_nan_x);
    a.movImm(X5, 0x0008000000000000ULL);
    a.orr(X0, X19, X5);  // quieted base NaN (sign + payload preserved)
    a.b(l_epilogue);
    a.bind(l_p0);
    a.movz(X0, 0);
    a.b(l_epilogue);
    a.bind(l_n0);
    a.movImm(X0, kSignBit);
    a.b(l_epilogue);
    a.bind(l_pinf);
    a.movImm(X0, kPosInf);
    a.b(l_epilogue);
    a.bind(l_ninf);
    a.movImm(X0, kNegInf);
    a.bind(l_epilogue);
    restoreRegs(a, saved);
    a.ret();
}

}  // namespace

void emitNativeMathRuntime(Asm& a) {
    // Read-only 2/pi table for the Payne-Hanek large-argument reduction.  It
    // is emitted first so its label can be referenced by the trig core.
    std::string tableBytes;
    tableBytes.resize(sizeof(kTwoOverPiWords));
    for (size_t i = 0; i < sizeof(kTwoOverPiWords) / sizeof(kTwoOverPiWords[0]); ++i) {
        uint64_t w = kTwoOverPiWords[i];
        for (int j = 0; j < 8; ++j)
            tableBytes[i * 8 + static_cast<size_t>(j)] = static_cast<char>((w >> (8 * j)) & 0xFF);
    }
    std::string twoOverPiLabel = a.addBytes(tableBytes);

    emitSincosCore(a, twoOverPiLabel);
    emitTrigWrappers(a);
    emitLog(a);
    emitExp(a);
    emitPow(a);
}
