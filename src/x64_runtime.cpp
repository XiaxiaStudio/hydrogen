#include "x64_runtime.hpp"

#include <cstdint>
#include <string>

namespace {

using namespace x64;

// Load the character pointer of an H string stored at a static data label
// (label points at the 8-byte length header; characters start at label+8).
void loadStrChars(Asm& a, int reg, const std::string& headerLabel) {
    a.leaSymbol(reg, headerLabel);
    a.addImm(reg, 8);
}

// Byte copy loop: copies countReg bytes from srcReg to dstReg (both advanced,
// countReg decremented to zero). Uses a unique pair of labels; never calls.
void emitCopyBytes(Asm& a, int srcReg, int dstReg, int countReg, int scratchReg) {
    std::string loop = a.newLabel("copy");
    std::string done = a.newLabel("copydone");
    a.test(countReg, countReg);
    a.jcc(E, done);
    a.bind(loop);
    a.ldrb(scratchReg, Mem::at(srcReg, 0));
    a.strb(scratchReg, Mem::at(dstReg, 0));
    a.inc(srcReg);
    a.inc(dstReg);
    a.dec(countReg);
    a.jcc(NE, loop);
    a.bind(done);
}

constexpr uint64_t kAllocSizeLimit = 0x7FFFFFFFFFFFFF00ULL;  // keeps size+31 aligned
constexpr uint64_t kArrCapLimit = 0x1FFFFFFFFFFFFFFDULL;    // cap*8+16 fits u64
constexpr uint64_t kPushCapLimit = 0x0FFFFFFFFFFFFFFEULL;   // 2*cap*8+16 fits u64
constexpr uint64_t kMmapThreshold = 16ULL * 1024 * 1024;
constexpr uint64_t kMmapErrorLimit = 0xFFFFFFFFFFFFF000ULL;

// ---------------------------------------------------------------------------
// Software IEEE-754 binary64 fused multiply-add helper (x64_fma).
//
// x64_fma(RDI = a bits, RSI = b bits, RDX = c bits) -> RAX = fma(a, b, c),
// rounded once to nearest-even.  x64_fmsub(a, b, c) computes fma(a, -b, c)
// (i.e. c - a*b).  Both follow the H calling convention: RBX/RBP/R12-R15 and
// RSP are preserved; only caller-saved GPRs are clobbered (no XMM registers
// are touched).  The helper works on the exact 106-bit product and a 192-bit
// aligned accumulator with an extra sticky bit, so it is bit-exact with the
// hardware FMA used by the AArch64 runtime (including subnormals, overflow,
// signed zeros and NaN/infinity rules).
//
// The implementation is a direct translation of the integer reference
// algorithm:
//   a = ma*2^ea, b = mb*2^eb, c = mc*2^ec (significands normalized to bit 52);
//   product P = ma*mb (128-bit) with exponent ep = ea+eb;
//   align both operands to a 192-bit window whose top bit is bit 191, with
//   the top exponent top = max(ep+msb(P), ec+52); bits shifted below bit 0
//   are folded into a sticky tail flag.  Add/subtract the magnitudes (with
//   the tail handled as -1/+eps for subtraction), normalize, and round to
//   53 bits (or to the subnormal grid) with round-to-nearest-even.
// ---------------------------------------------------------------------------
void emitX64FmaHelper(Asm& a) {
    using namespace x64;
    int slotCount = 0;
    auto slot = [&]() { return -8 * (++slotCount); };
    const int S_A = slot(), S_B = slot(), S_C = slot();
    const int S_SA = slot(), S_SB = slot(), S_SC = slot();
    const int S_AABS = slot(), S_BABS = slot(), S_CABS = slot();
    const int S_AEXP = slot(), S_BEXP = slot(), S_CEXP = slot();
    const int S_AFRAC = slot(), S_BFRAC = slot(), S_CFRAC = slot();
    const int S_AZERO = slot(), S_BZERO = slot(), S_CZERO = slot();
    const int S_MA = slot(), S_MB = slot(), S_MC = slot();
    const int S_EA = slot(), S_EB = slot(), S_EC = slot();
    const int S_SP = slot();
    const int S_PLO = slot(), S_PHI = slot(), S_EP = slot(), S_HP = slot();
    const int S_TOPP = slot(), S_TOPC = slot(), S_TOP = slot();
    const int S_PW0 = slot(), S_PW1 = slot(), S_PW2 = slot(), S_PTAIL = slot();
    const int S_CW0 = slot(), S_CW1 = slot(), S_CW2 = slot(), S_CTAIL = slot();
    const int S_PCMP = slot();
    const int S_L0 = slot(), S_L1 = slot(), S_L2 = slot();
    const int S_S0 = slot(), S_S1 = slot(), S_S2 = slot();
    const int S_STAIL = slot(), S_SL = slot(), S_SS = slot();
    const int S_W0 = slot(), S_W1 = slot(), S_W2 = slot();
    const int S_TAIL = slot(), S_RSIGN = slot();
    const int S_H = slot(), S_ETOP = slot(), S_P = slot(), S_KEEP = slot();
    const int S_GUARD = slot(), S_STICKY = slot(), S_EF = slot();
    const int S_TMP0 = slot(), S_TMP1 = slot();
    const int frame = ((slotCount * 8 + 15) / 16) * 16;

    auto Ld = [&](int reg, int sl) { a.mov(reg, Mem::at(RBP, sl)); };
    auto St = [&](int sl, int reg) { a.mov(Mem::at(RBP, sl), reg); };
    auto J = [&](const char* p) { return a.newLabel(p); };

    // Raw baseline x86-64 instructions not exposed by x64::Asm.
    auto rawMul = [&](int reg) {  // RDX:RAX = RAX * reg (unsigned)
        a.code.push_back(static_cast<uint8_t>(0x48 | ((reg >= 8) ? 1 : 0)));
        a.code.push_back(0xF7);
        a.code.push_back(static_cast<uint8_t>(0xC0 | (4 << 3) | (reg & 7)));
    };
    auto rawAdcRR = [&](int dst, int src) {  // adc dst, src
        a.code.push_back(static_cast<uint8_t>(0x48 | ((src >= 8) ? 4 : 0) | ((dst >= 8) ? 1 : 0)));
        a.code.push_back(0x11);
        a.code.push_back(static_cast<uint8_t>(0xC0 | ((src & 7) << 3) | (dst & 7)));
    };
    auto rawSbbRR = [&](int dst, int src) {  // sbb dst, src
        a.code.push_back(static_cast<uint8_t>(0x48 | ((src >= 8) ? 4 : 0) | ((dst >= 8) ? 1 : 0)));
        a.code.push_back(0x19);
        a.code.push_back(static_cast<uint8_t>(0xC0 | ((src & 7) << 3) | (dst & 7)));
    };
    auto rawSbbImm8 = [&](int dst, uint8_t imm) {  // sbb dst, imm8
        a.code.push_back(static_cast<uint8_t>(0x48 | ((dst >= 8) ? 1 : 0)));
        a.code.push_back(0x83);
        a.code.push_back(static_cast<uint8_t>(0xC0 | (3 << 3) | (dst & 7)));
        a.code.push_back(imm);
    };
    auto rawBsr = [&](int dst, int src) {  // bsr dst, src (src != 0)
        a.code.push_back(static_cast<uint8_t>(0x48 | ((src >= 8) ? 1 : 0) | ((dst >= 8) ? 4 : 0)));
        a.code.push_back(0x0F);
        a.code.push_back(0xBD);
        a.code.push_back(static_cast<uint8_t>(0xC0 | ((dst & 7) << 3) | (src & 7)));
    };
    auto setBool = [&](Cond c, int reg) { a.setcc(c, reg); a.movzx8(reg, reg); };

    // Emit: register = low 64 bits of (W >> shift), shift in [0, 191].
    // Clobbers RAX, RCX, RDX, R9, R10 and dstReg.
    auto shiftWRight = [&](int shiftSlot, int dstReg) {
        std::string l0 = J("fma_sw0"), l1 = J("fma_sw1"), l2 = J("fma_sw2");
        std::string l0s = J("fma_sw0s"), l1s = J("fma_sw1s"), l2s = J("fma_sw2s");
        std::string ldone = J("fma_swdone");
        Ld(RAX, shiftSlot);
        a.mov(R9, RAX);
        a.shrImm(R9, 6);  // limb
        a.movImm(RCX, 63);
        a.and_(RAX, RCX);  // sh
        a.cmpImm(R9, 0);
        a.jcc(E, l0);
        a.cmpImm(R9, 1);
        a.jcc(E, l1);
        a.jmp(l2);
        a.bind(l0);
        Ld(RDX, S_W0);
        a.test(RAX, RAX);
        a.jcc(E, l0s);
        a.mov(RCX, RAX);
        a.shrCl(RDX);
        a.movImm(R10, 64);
        a.sub(R10, RCX);
        a.mov(RCX, R10);
        Ld(R9, S_W1);
        a.shlCl(R9);
        a.or_(RDX, R9);
        a.bind(l0s);
        a.mov(dstReg, RDX);
        a.jmp(ldone);
        a.bind(l1);
        Ld(RDX, S_W1);
        a.test(RAX, RAX);
        a.jcc(E, l1s);
        a.mov(RCX, RAX);
        a.shrCl(RDX);
        a.movImm(R10, 64);
        a.sub(R10, RCX);
        a.mov(RCX, R10);
        Ld(R9, S_W2);
        a.shlCl(R9);
        a.or_(RDX, R9);
        a.bind(l1s);
        a.mov(dstReg, RDX);
        a.jmp(ldone);
        a.bind(l2);
        Ld(RDX, S_W2);
        a.test(RAX, RAX);
        a.jcc(E, l2s);
        a.mov(RCX, RAX);
        a.shrCl(RDX);
        a.bind(l2s);
        a.mov(dstReg, RDX);
        a.bind(ldone);
    };

    // Emit: RAX = 1 if any bit of W at index < posSlot (posSlot >= 0) is set,
    // else 0.  Clobbers RAX, RCX, RDX, R9, R10, R11.
    auto anyWBelow = [&](int posSlot) {
        std::string lchk = J("fma_awchk"), lsel = J("fma_awsel");
        std::string lv0 = J("fma_awv0"), lv1 = J("fma_awv1"), lhave = J("fma_awhave");
        std::string ldone = J("fma_awdone");
        a.xor_(R11, R11);
        Ld(RAX, posSlot);
        a.test(RAX, RAX);
        a.jcc(LE, ldone);
        a.mov(R9, RAX);
        a.shrImm(R9, 6);  // limb
        a.movImm(RCX, 63);
        a.and_(RAX, RCX);  // sh
        a.cmpImm(R9, 0);
        a.jcc(E, lchk);
        Ld(RDX, S_W0);
        a.test(RDX, RDX);
        a.jcc(E, lchk);
        a.movImm(R11, 1);
        a.jmp(ldone);
        a.bind(lchk);
        a.test(RAX, RAX);
        a.jcc(E, ldone);
        a.cmpImm(R9, 2);
        a.jcc(B, lsel);
        Ld(RDX, S_W1);
        a.test(RDX, RDX);
        a.jcc(E, lsel);
        a.movImm(R11, 1);
        a.jmp(ldone);
        a.bind(lsel);
        a.cmpImm(R9, 0);
        a.jcc(E, lv0);
        a.cmpImm(R9, 1);
        a.jcc(E, lv1);
        Ld(RDX, S_W2);
        a.jmp(lhave);
        a.bind(lv0);
        Ld(RDX, S_W0);
        a.jmp(lhave);
        a.bind(lv1);
        Ld(RDX, S_W1);
        a.bind(lhave);
        a.mov(RCX, RAX);
        a.movImm(R9, 1);
        a.shlCl(R9);
        a.dec(R9);
        a.and_(RDX, R9);
        a.test(RDX, RDX);
        a.jcc(E, ldone);
        a.movImm(R11, 1);
        a.bind(ldone);
        a.mov(RAX, R11);
    };

    a.bind("x64_fma");
    a.push(RBP);
    a.mov(RBP, RSP);
    a.subImm(RSP, frame);
    St(S_A, RDI);
    St(S_B, RSI);
    St(S_C, RDX);

    // ---- classify a, b, c ------------------------------------------------
    auto classify = [&](int bits, int sign, int absS, int expfS, int fracS, int zeroS) {
        Ld(RAX, bits);
        a.mov(RCX, RAX);
        a.shrImm(RCX, 63);
        St(sign, RCX);
        a.movImm(RDX, 0x7FFFFFFFFFFFFFFFULL);
        a.mov(R8, RAX);
        a.and_(R8, RDX);
        St(absS, R8);
        a.mov(R8, RAX);
        a.shrImm(R8, 52);
        a.andImm(R8, 0x7FF);
        St(expfS, R8);
        Ld(R9, absS);
        a.movImm(RDX, 0x000FFFFFFFFFFFFFULL);
        a.and_(R9, RDX);
        St(fracS, R9);
        Ld(R9, absS);
        a.test(R9, R9);
        setBool(E, R10);
        St(zeroS, R10);
    };
    classify(S_A, S_SA, S_AABS, S_AEXP, S_AFRAC, S_AZERO);
    classify(S_B, S_SB, S_BABS, S_BEXP, S_BFRAC, S_BZERO);
    classify(S_C, S_SC, S_CABS, S_CEXP, S_CFRAC, S_CZERO);

    // NaN check (any operand NaN -> canonical quiet NaN).
    auto nanCheck = [&](int expfS, int fracS, const std::string& nanLabel) {
        std::string cont = J("fma_notnan");
        Ld(RAX, expfS);
        a.cmpImm(RAX, 0x7FF);
        a.jcc(NE, cont);
        Ld(RAX, fracS);
        a.test(RAX, RAX);
        a.jcc(NE, nanLabel);
        a.bind(cont);
    };
    std::string l_qnan = J("fma_qnan");
    std::string l_ret = J("fma_ret");
    std::string l_inf = J("fma_inf");
    std::string l_zero_prod = J("fma_zeroprod");
    std::string l_ret_c = J("fma_retc");
    std::string l_ret_inf = J("fma_retinf");
    nanCheck(S_AEXP, S_AFRAC, l_qnan);
    nanCheck(S_BEXP, S_BFRAC, l_qnan);
    nanCheck(S_CEXP, S_CFRAC, l_qnan);

    // sp = sa ^ sb
    Ld(RAX, S_SA);
    Ld(RCX, S_SB);
    a.xor_(RAX, RCX);
    a.andImm(RAX, 1);
    St(S_SP, RAX);

    // a_inf / b_inf (NaNs already excluded, so expf == 0x7FF means infinity)
    Ld(RAX, S_AEXP);
    a.cmpImm(RAX, 0x7FF);
    a.jcc(E, l_inf);
    Ld(RAX, S_BEXP);
    a.cmpImm(RAX, 0x7FF);
    a.jcc(E, l_inf);
    Ld(RAX, S_CEXP);
    a.cmpImm(RAX, 0x7FF);
    a.jcc(E, l_ret_c);
    Ld(RAX, S_AZERO);
    a.test(RAX, RAX);
    a.jcc(NE, l_zero_prod);
    Ld(RAX, S_BZERO);
    a.test(RAX, RAX);
    a.jcc(NE, l_zero_prod);

    // ---- extract finite non-zero a, b; c unless zero ---------------------
    auto extract = [&](int expfS, int fracS, int mSlot, int eSlot) {
        std::string lsub = J("fma_sub"), ldone = J("fma_extdone");
        Ld(RAX, expfS);
        a.test(RAX, RAX);
        a.jcc(E, lsub);
        Ld(RDX, fracS);
        a.movImm(RCX, 0x0010000000000000ULL);
        a.or_(RDX, RCX);
        St(mSlot, RDX);
        Ld(RDX, expfS);
        a.subImm(RDX, 1075);
        St(eSlot, RDX);
        a.jmp(ldone);
        a.bind(lsub);
        Ld(RAX, fracS);
        rawBsr(RCX, RAX);
        a.movImm(R10, 52);
        a.sub(R10, RCX);
        a.mov(RCX, R10);
        Ld(RAX, fracS);
        a.shlCl(RAX);
        St(mSlot, RAX);
        a.movImm(RAX, static_cast<uint64_t>(static_cast<int64_t>(-1074)));
        a.sub(RAX, R10);
        St(eSlot, RAX);
        a.bind(ldone);
    };
    // c zero handling: sc = sp, skip extraction.
    {
        std::string l_cset = J("fma_cset"), l_cdone = J("fma_cdone0");
        Ld(RAX, S_CZERO);
        a.test(RAX, RAX);
        a.jcc(E, l_cset);
        Ld(RAX, S_SP);
        St(S_SC, RAX);
        a.bind(l_cset);
        a.bind(l_cdone);
    }
    extract(S_AEXP, S_AFRAC, S_MA, S_EA);
    extract(S_BEXP, S_BFRAC, S_MB, S_EB);
    {
        std::string l_skip = J("fma_cskip");
        Ld(RAX, S_CZERO);
        a.test(RAX, RAX);
        a.jcc(NE, l_skip);
        extract(S_CEXP, S_CFRAC, S_MC, S_EC);
        a.bind(l_skip);
    }

    // ---- product P = ma * mb --------------------------------------------
    Ld(RAX, S_MA);
    Ld(RCX, S_MB);
    rawMul(RCX);
    St(S_PLO, RAX);
    St(S_PHI, RDX);
    Ld(RAX, S_EA);
    Ld(RCX, S_EB);
    a.add(RAX, RCX);
    St(S_EP, RAX);
    Ld(RDX, S_PHI);
    rawBsr(RCX, RDX);
    a.addImm(RCX, 64);
    St(S_HP, RCX);
    Ld(RAX, S_EP);
    a.add(RAX, RCX);
    St(S_TOPP, RAX);
    {
        std::string l_ctop = J("fma_ctop"), l_top = J("fma_topp");
        std::string l_cdone = J("fma_ctopdone"), l_topdone = J("fma_topdone");
        Ld(RAX, S_CZERO);
        a.test(RAX, RAX);
        a.jcc(NE, l_ctop);
        Ld(RAX, S_EC);
        a.addImm(RAX, 52);
        St(S_TOPC, RAX);
        a.jmp(l_cdone);
        a.bind(l_ctop);
        a.movImm(RAX, static_cast<uint64_t>(static_cast<int64_t>(-100000)));
        St(S_TOPC, RAX);
        a.bind(l_cdone);
        Ld(RAX, S_TOPP);
        Ld(RCX, S_TOPC);
        a.cmp(RAX, RCX);
        a.jcc(G, l_top);
        St(S_TOP, RCX);
        a.jmp(l_topdone);
        a.bind(l_top);
        St(S_TOP, RAX);
        a.bind(l_topdone);
    }

    // ---- place P into the 192-bit window (top-relative) ------------------
    {
        std::string l_nonneg = J("fma_pnonneg"), l_zero = J("fma_pzero");
        std::string l_ge64 = J("fma_pge64"), l_ge128 = J("fma_pge128");
        std::string l_k0 = J("fma_pk0"), l_neg = J("fma_pneg");
        std::string l_r64 = J("fma_pr64"), l_r64k0 = J("fma_pr64k0");
        std::string l_done = J("fma_pdone");
        a.xor_(RAX, RAX);
        St(S_PW0, RAX);
        St(S_PW1, RAX);
        St(S_PW2, RAX);
        St(S_PTAIL, RAX);
        Ld(RAX, S_EP);
        a.addImm(RAX, 191);
        Ld(RCX, S_TOP);
        a.sub(RAX, RCX);
        a.test(RAX, RAX);
        a.jcc(NS, l_nonneg);
        a.jmp(l_neg);
        a.bind(l_nonneg);
        a.cmpImm(RAX, 64);
        a.jcc(GE, l_ge64);
        a.test(RAX, RAX);
        a.jcc(E, l_zero);
        // 0 < s < 64
        a.mov(RCX, RAX);
        Ld(RDX, S_PLO);
        a.shlCl(RDX);
        St(S_PW0, RDX);
        Ld(RDX, S_PHI);
        a.shlCl(RDX);
        a.movImm(R8, 64);
        a.sub(R8, RCX);
        a.mov(RCX, R8);
        Ld(R9, S_PLO);
        a.shrCl(R9);
        a.or_(RDX, R9);
        St(S_PW1, RDX);
        Ld(RDX, S_PHI);
        a.shrCl(RDX);
        St(S_PW2, RDX);
        a.jmp(l_done);
        a.bind(l_zero);
        Ld(RDX, S_PLO);
        St(S_PW0, RDX);
        Ld(RDX, S_PHI);
        St(S_PW1, RDX);
        a.jmp(l_done);
        a.bind(l_ge64);
        a.cmpImm(RAX, 128);
        a.jcc(GE, l_ge128);
        a.subImm(RAX, 64);
        a.test(RAX, RAX);
        a.jcc(E, l_k0);
        a.mov(RCX, RAX);
        Ld(RDX, S_PLO);
        a.shlCl(RDX);
        St(S_PW1, RDX);
        Ld(RDX, S_PHI);
        a.shlCl(RDX);
        a.movImm(R8, 64);
        a.sub(R8, RCX);
        a.mov(RCX, R8);
        Ld(R9, S_PLO);
        a.shrCl(R9);
        a.or_(RDX, R9);
        St(S_PW2, RDX);
        a.jmp(l_done);
        a.bind(l_k0);
        Ld(RDX, S_PLO);
        St(S_PW1, RDX);
        Ld(RDX, S_PHI);
        St(S_PW2, RDX);
        a.jmp(l_done);
        a.bind(l_ge128);
        a.movImm(RAX, 1);
        St(S_PTAIL, RAX);
        a.jmp(l_done);
        a.bind(l_neg);
        a.neg(RAX);
        a.cmpImm(RAX, 128);
        a.jcc(GE, l_ge128);
        a.cmpImm(RAX, 64);
        a.jcc(GE, l_r64);
        // 1 <= r <= 63
        a.mov(RCX, RAX);
        Ld(RDX, S_PLO);
        a.shrCl(RDX);
        a.movImm(R8, 64);
        a.sub(R8, RCX);
        a.mov(RCX, R8);
        Ld(R9, S_PHI);
        a.shlCl(R9);
        a.or_(RDX, R9);
        St(S_PW0, RDX);
        a.mov(RCX, RAX);
        Ld(RDX, S_PHI);
        a.shrCl(RDX);
        St(S_PW1, RDX);
        a.mov(RCX, RAX);
        a.movImm(RDX, 1);
        a.shlCl(RDX);
        a.dec(RDX);
        Ld(R9, S_PLO);
        a.and_(R9, RDX);
        a.test(R9, R9);
        setBool(NE, R10);
        St(S_PTAIL, R10);
        a.jmp(l_done);
        a.bind(l_r64);
        a.subImm(RAX, 64);
        a.mov(RCX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, l_r64k0);
        Ld(RDX, S_PHI);
        a.shrCl(RDX);
        St(S_PW0, RDX);
        a.mov(RCX, RAX);
        a.movImm(RDX, 1);
        a.shlCl(RDX);
        a.dec(RDX);
        Ld(R9, S_PHI);
        a.and_(R9, RDX);
        Ld(RDX, S_PLO);
        a.or_(R9, RDX);
        a.test(R9, R9);
        setBool(NE, R10);
        St(S_PTAIL, R10);
        a.jmp(l_done);
        a.bind(l_r64k0);
        Ld(RDX, S_PHI);
        St(S_PW0, RDX);
        Ld(R9, S_PLO);
        a.test(R9, R9);
        setBool(NE, R10);
        St(S_PTAIL, R10);
        a.bind(l_done);
    }

    // ---- place C into the 192-bit window ---------------------------------
    {
        std::string l_done = J("fma_cdone"), l_skip = J("fma_cskip2");
        std::string l_nonneg = J("fma_cnonneg"), l_zero = J("fma_czero");
        std::string l_ge64 = J("fma_cge64"), l_ge128 = J("fma_cge128");
        std::string l_k0 = J("fma_ck0"), l_neg = J("fma_cneg");
        std::string l_rge64 = J("fma_crge64");
        a.xor_(RAX, RAX);
        St(S_CW0, RAX);
        St(S_CW1, RAX);
        St(S_CW2, RAX);
        St(S_CTAIL, RAX);
        Ld(RAX, S_CZERO);
        a.test(RAX, RAX);
        a.jcc(NE, l_skip);
        Ld(RAX, S_EC);
        a.addImm(RAX, 191);
        Ld(RCX, S_TOP);
        a.sub(RAX, RCX);
        a.test(RAX, RAX);
        a.jcc(NS, l_nonneg);
        a.jmp(l_neg);
        a.bind(l_nonneg);
        a.cmpImm(RAX, 64);
        a.jcc(GE, l_ge64);
        a.test(RAX, RAX);
        a.jcc(E, l_zero);
        a.mov(RCX, RAX);
        Ld(RDX, S_MC);
        a.shlCl(RDX);
        St(S_CW0, RDX);
        a.movImm(R8, 64);
        a.sub(R8, RCX);
        a.mov(RCX, R8);
        Ld(RDX, S_MC);
        a.shrCl(RDX);
        St(S_CW1, RDX);
        a.jmp(l_skip);
        a.bind(l_zero);
        Ld(RDX, S_MC);
        St(S_CW0, RDX);
        a.jmp(l_skip);
        a.bind(l_ge64);
        a.cmpImm(RAX, 128);
        a.jcc(GE, l_ge128);
        a.subImm(RAX, 64);
        a.test(RAX, RAX);
        a.jcc(E, l_k0);
        a.mov(RCX, RAX);
        Ld(RDX, S_MC);
        a.shlCl(RDX);
        St(S_CW1, RDX);
        a.movImm(R8, 64);
        a.sub(R8, RCX);
        a.mov(RCX, R8);
        Ld(RDX, S_MC);
        a.shrCl(RDX);
        St(S_CW2, RDX);
        a.jmp(l_skip);
        a.bind(l_k0);
        Ld(RDX, S_MC);
        St(S_CW1, RDX);
        a.jmp(l_skip);
        a.bind(l_ge128);
        a.subImm(RAX, 128);
        a.mov(RCX, RAX);
        Ld(RDX, S_MC);
        a.shlCl(RDX);
        St(S_CW2, RDX);
        a.jmp(l_skip);
        a.bind(l_neg);
        a.neg(RAX);
        a.cmpImm(RAX, 64);
        a.jcc(GE, l_rge64);
        a.mov(RCX, RAX);
        Ld(RDX, S_MC);
        a.shrCl(RDX);
        St(S_CW0, RDX);
        a.mov(RCX, RAX);
        a.movImm(RDX, 1);
        a.shlCl(RDX);
        a.dec(RDX);
        Ld(R9, S_MC);
        a.and_(R9, RDX);
        a.test(R9, R9);
        setBool(NE, R10);
        St(S_CTAIL, R10);
        a.jmp(l_skip);
        a.bind(l_rge64);
        a.movImm(RAX, 1);
        St(S_CTAIL, RAX);
        a.jmp(l_skip);
        a.bind(l_skip);
        a.bind(l_done);
    }

    // ---- compare |P| vs |C| ---------------------------------------------
    {
        std::string l_gt = J("fma_cmpgt"), l_lt = J("fma_cmplt"), l_done = J("fma_cmpdone");
        auto cmpSlot = [&](int p, int c) {
            Ld(RAX, p);
            Ld(RCX, c);
            a.cmp(RAX, RCX);
        };
        cmpSlot(S_PW2, S_CW2);
        a.jcc(A, l_gt);
        a.jcc(B, l_lt);
        cmpSlot(S_PW1, S_CW1);
        a.jcc(A, l_gt);
        a.jcc(B, l_lt);
        cmpSlot(S_PW0, S_CW0);
        a.jcc(A, l_gt);
        a.jcc(B, l_lt);
        a.xor_(RAX, RAX);
        St(S_PCMP, RAX);
        a.jmp(l_done);
        a.bind(l_gt);
        a.movImm(RAX, 1);
        St(S_PCMP, RAX);
        a.jmp(l_done);
        a.bind(l_lt);
        a.movImm(RAX, static_cast<uint64_t>(static_cast<int64_t>(-1)));
        St(S_PCMP, RAX);
        a.bind(l_done);
    }

    // ---- select larger (L) and smaller (S) ------------------------------
    {
        std::string l_c = J("fma_selc"), l_done = J("fma_sdone");
        Ld(RAX, S_PCMP);
        a.test(RAX, RAX);
        a.jcc(S, l_c);
        // P >= C: L = P, S = C
        auto copy = [&](int src, int dst) {
            Ld(RAX, src);
            St(dst, RAX);
        };
        copy(S_PW0, S_L0);
        copy(S_PW1, S_L1);
        copy(S_PW2, S_L2);
        copy(S_CW0, S_S0);
        copy(S_CW1, S_S1);
        copy(S_CW2, S_S2);
        copy(S_CTAIL, S_STAIL);
        copy(S_SP, S_SL);
        copy(S_SC, S_SS);
        a.jmp(l_done);
        a.bind(l_c);
        auto copy2 = [&](int src, int dst) {
            Ld(RAX, src);
            St(dst, RAX);
        };
        copy2(S_CW0, S_L0);
        copy2(S_CW1, S_L1);
        copy2(S_CW2, S_L2);
        copy2(S_PW0, S_S0);
        copy2(S_PW1, S_S1);
        copy2(S_PW2, S_S2);
        copy2(S_PTAIL, S_STAIL);
        copy2(S_SC, S_SL);
        copy2(S_SP, S_SS);
        a.bind(l_done);
    }

    // ---- add / subtract ----------------------------------------------------
    {
        std::string l_add = J("fma_add"), l_poszero = J("fma_poszero");
        std::string l_arithdone = J("fma_arithdone"), l_notail = J("fma_notail");
        Ld(RAX, S_SL);
        Ld(RCX, S_SS);
        a.cmp(RAX, RCX);
        a.jcc(E, l_add);
        // opposite signs: if pcmp == 0 -> +0
        Ld(RAX, S_PCMP);
        a.test(RAX, RAX);
        a.jcc(E, l_poszero);
        // W = L - S
        Ld(RAX, S_L0);
        Ld(RCX, S_S0);
        a.sub(RAX, RCX);
        St(S_W0, RAX);
        Ld(RAX, S_L1);
        Ld(RCX, S_S1);
        rawSbbRR(RAX, RCX);
        St(S_W1, RAX);
        Ld(RAX, S_L2);
        Ld(RCX, S_S2);
        rawSbbRR(RAX, RCX);
        St(S_W2, RAX);
        Ld(RDX, S_STAIL);
        a.test(RDX, RDX);
        a.jcc(E, l_notail);
        Ld(RAX, S_W0);
        a.sub(RAX, RDX);
        St(S_W0, RAX);
        Ld(RAX, S_W1);
        rawSbbImm8(RAX, 0);
        St(S_W1, RAX);
        Ld(RAX, S_W2);
        rawSbbImm8(RAX, 0);
        St(S_W2, RAX);
        a.bind(l_notail);
        Ld(RAX, S_STAIL);
        St(S_TAIL, RAX);
        Ld(RAX, S_SL);
        St(S_RSIGN, RAX);
        a.jmp(l_arithdone);
        a.bind(l_poszero);
        a.xor_(RAX, RAX);
        a.jmp(l_ret);
        a.bind(l_add);
        Ld(RAX, S_L0);
        Ld(RCX, S_S0);
        a.add(RAX, RCX);
        St(S_W0, RAX);
        Ld(RAX, S_L1);
        Ld(RCX, S_S1);
        rawAdcRR(RAX, RCX);
        St(S_W1, RAX);
        Ld(RAX, S_L2);
        Ld(RCX, S_S2);
        rawAdcRR(RAX, RCX);
        St(S_W2, RAX);
        setBool(CS, R8);
        St(S_TMP1, R8);
        Ld(RAX, S_STAIL);
        St(S_TAIL, RAX);
        Ld(RAX, S_SL);
        St(S_RSIGN, RAX);
        Ld(RAX, S_TMP1);
        a.test(RAX, RAX);
        a.jcc(E, l_arithdone);
        // carry out of bit 191: fold W0's low bit into tail, shift right 1,
        // set bit 191 from carry, top += 1.
        Ld(RAX, S_W0);
        a.mov(RCX, RAX);
        a.andImm(RCX, 1);
        Ld(RDX, S_TAIL);
        a.or_(RDX, RCX);
        St(S_TAIL, RDX);
        Ld(R8, S_W0);
        Ld(R9, S_W1);
        Ld(R10, S_W2);
        a.mov(RAX, R8);
        a.shrImm(RAX, 1);
        a.mov(RCX, R9);
        a.shlImm(RCX, 63);
        a.or_(RAX, RCX);
        St(S_W0, RAX);
        a.mov(RAX, R9);
        a.shrImm(RAX, 1);
        a.mov(RCX, R10);
        a.shlImm(RCX, 63);
        a.or_(RAX, RCX);
        St(S_W1, RAX);
        a.mov(RAX, R10);
        a.shrImm(RAX, 1);
        Ld(RCX, S_TMP1);
        a.shlImm(RCX, 63);
        a.or_(RAX, RCX);
        St(S_W2, RAX);
        Ld(RAX, S_TOP);
        a.inc(RAX);
        St(S_TOP, RAX);
        a.bind(l_arithdone);
    }

    // ---- normalize: find msb of W ---------------------------------------
    {
        std::string l_w1 = J("fma_hw1"), l_w0 = J("fma_hw0"), l_wzero = J("fma_hwzero");
        std::string l_hdone = J("fma_hdone");
        const char* l_normal = "fma_normal";
        const char* l_sub = "fma_subnormal";
        Ld(RAX, S_W2);
        a.test(RAX, RAX);
        a.jcc(E, l_w1);
        rawBsr(RCX, RAX);
        a.addImm(RCX, 128);
        St(S_H, RCX);
        a.jmp(l_hdone);
        a.bind(l_w1);
        Ld(RAX, S_W1);
        a.test(RAX, RAX);
        a.jcc(E, l_w0);
        rawBsr(RCX, RAX);
        a.addImm(RCX, 64);
        St(S_H, RCX);
        a.jmp(l_hdone);
        a.bind(l_w0);
        Ld(RAX, S_W0);
        a.test(RAX, RAX);
        a.jcc(E, l_wzero);
        rawBsr(RCX, RAX);
        St(S_H, RCX);
        a.jmp(l_hdone);
        a.bind(l_wzero);
        a.xor_(RAX, RAX);
        a.jmp(l_ret);
        a.bind(l_hdone);
        // e_top = top - 191 + h
        Ld(RAX, S_TOP);
        a.subImm(RAX, 191);
        Ld(RCX, S_H);
        a.add(RAX, RCX);
        St(S_ETOP, RAX);
        a.cmpImm(RAX, 1023);
        a.jcc(G, l_ret_inf);
        a.cmpImm(RAX, -1022);
        a.jcc(GE, l_normal);
        a.jmp(l_sub);
    }

    // ---- normal rounding -------------------------------------------------
    {
        std::string l_pneg = J("fma_npneg");
        std::string l_guard0 = J("fma_guard0"), l_guarddone = J("fma_guarddone");
        std::string l_stickydone = J("fma_stickydone");
        std::string l_noround = J("fma_noround"), l_nocarry = J("fma_nocarry");
        std::string l_p0 = J("fma_sticky_p0");
        a.bind("fma_normal");
        Ld(RAX, S_H);
        a.subImm(RAX, 52);
        St(S_P, RAX);
        a.test(RAX, RAX);
        a.jcc(S, l_pneg);
        shiftWRight(S_P, R11);
        a.movImm(RCX, (1ULL << 53) - 1);
        a.and_(R11, RCX);
        St(S_KEEP, R11);
        // guard bit (P-1), or 0 when P == 0
        Ld(RAX, S_P);
        a.test(RAX, RAX);
        a.jcc(E, l_guard0);
        a.dec(RAX);
        St(S_TMP0, RAX);
        shiftWRight(S_TMP0, R11);
        a.movImm(RCX, 1);
        a.and_(R11, RCX);
        St(S_GUARD, R11);
        a.jmp(l_guarddone);
        a.bind(l_guard0);
        a.xor_(RAX, RAX);
        St(S_GUARD, RAX);
        a.bind(l_guarddone);
        // sticky = tail | any W bits below P-1
        Ld(RAX, S_TAIL);
        St(S_STICKY, RAX);
        Ld(RAX, S_P);
        a.test(RAX, RAX);
        a.jcc(E, l_stickydone);
        a.dec(RAX);
        a.test(RAX, RAX);
        a.jcc(LE, l_stickydone);
        St(S_TMP0, RAX);
        anyWBelow(S_TMP0);
        Ld(RCX, S_STICKY);
        a.or_(RCX, RAX);
        St(S_STICKY, RCX);
        a.bind(l_stickydone);
        // round up?
        Ld(RAX, S_GUARD);
        a.test(RAX, RAX);
        a.jcc(E, l_noround);
        Ld(RAX, S_STICKY);
        Ld(RCX, S_KEEP);
        a.andImm(RCX, 1);
        a.or_(RAX, RCX);
        a.test(RAX, RAX);
        a.jcc(E, l_noround);
        Ld(RAX, S_KEEP);
        a.inc(RAX);
        St(S_KEEP, RAX);
        a.bind(l_noround);
        Ld(RAX, S_ETOP);
        a.addImm(RAX, 1023);
        St(S_EF, RAX);
        Ld(RAX, S_KEEP);
        a.movImm(RCX, 1ULL << 53);
        a.cmp(RAX, RCX);
        a.jcc(NE, l_nocarry);
        a.shrImm(RAX, 1);
        St(S_KEEP, RAX);
        Ld(RAX, S_EF);
        a.inc(RAX);
        St(S_EF, RAX);
        a.bind(l_nocarry);
        Ld(RAX, S_EF);
        a.cmpImm(RAX, 2047);
        a.jcc(GE, l_ret_inf);
        Ld(RAX, S_RSIGN);
        a.shlImm(RAX, 63);
        Ld(RCX, S_EF);
        a.shlImm(RCX, 52);
        a.or_(RAX, RCX);
        Ld(RCX, S_KEEP);
        a.movImm(RDX, 0x000FFFFFFFFFFFFFULL);
        a.and_(RCX, RDX);
        a.or_(RAX, RCX);
        a.jmp(l_ret);
        // P < 0 (not expected for values produced by this algorithm; keep a
        // correct fallback: shift the low word up, no rounding bits).
        a.bind(l_pneg);
        Ld(RAX, S_P);
        a.neg(RAX);
        a.mov(RCX, RAX);
        Ld(RAX, S_W0);
        a.shlCl(RAX);
        a.movImm(RDX, 0x000FFFFFFFFFFFFFULL);
        a.and_(RAX, RDX);
        a.mov(R8, RAX);
        Ld(RAX, S_ETOP);
        a.addImm(RAX, 1023);
        a.shlImm(RAX, 52);
        a.or_(RAX, R8);
        Ld(RCX, S_RSIGN);
        a.shlImm(RCX, 63);
        a.or_(RAX, RCX);
        a.jmp(l_ret);
    }

    // ---- subnormal rounding ---------------------------------------------
    {
        std::string l_p192 = J("fma_subp192"), l_pneg = J("fma_subpneg");
        std::string l_guard0 = J("fma_sguard0"), l_guarddone = J("fma_sguarddone");
        std::string l_stickydone = J("fma_sstickydone");
        std::string l_noround = J("fma_snoround");
        std::string l_szero = J("fma_szero");
        std::string l_p192z = J("fma_subp192z");
        a.bind("fma_subnormal");
        // P = -883 - top
        Ld(RAX, S_TOP);
        a.movImm(RCX, static_cast<uint64_t>(static_cast<int64_t>(-883)));
        a.sub(RCX, RAX);
        St(S_P, RCX);
        a.cmpImm(RCX, 192);
        a.jcc(G, l_szero);
        a.jcc(E, l_p192);
        a.test(RCX, RCX);
        a.jcc(S, l_pneg);
        // 0 <= P <= 191
        shiftWRight(S_P, R11);
        a.movImm(RCX, (1ULL << 52) - 1);
        a.and_(R11, RCX);
        St(S_KEEP, R11);
        Ld(RAX, S_P);
        a.test(RAX, RAX);
        a.jcc(E, l_guard0);
        a.dec(RAX);
        St(S_TMP0, RAX);
        shiftWRight(S_TMP0, R11);
        a.movImm(RCX, 1);
        a.and_(R11, RCX);
        St(S_GUARD, R11);
        a.jmp(l_guarddone);
        a.bind(l_guard0);
        a.xor_(RAX, RAX);
        St(S_GUARD, RAX);
        a.bind(l_guarddone);
        Ld(RAX, S_TAIL);
        St(S_STICKY, RAX);
        Ld(RAX, S_P);
        a.test(RAX, RAX);
        a.jcc(E, l_stickydone);
        a.dec(RAX);
        a.test(RAX, RAX);
        a.jcc(LE, l_stickydone);
        St(S_TMP0, RAX);
        anyWBelow(S_TMP0);
        Ld(RCX, S_STICKY);
        a.or_(RCX, RAX);
        St(S_STICKY, RCX);
        a.bind(l_stickydone);
        Ld(RAX, S_GUARD);
        a.test(RAX, RAX);
        a.jcc(E, l_noround);
        Ld(RAX, S_STICKY);
        Ld(RCX, S_KEEP);
        a.andImm(RCX, 1);
        a.or_(RAX, RCX);
        a.test(RAX, RAX);
        a.jcc(E, l_noround);
        Ld(RAX, S_KEEP);
        a.inc(RAX);
        St(S_KEEP, RAX);
        a.bind(l_noround);
        // result = signbit | keep (keep == 2^52 encodes the smallest normal)
        Ld(RAX, S_RSIGN);
        a.shlImm(RAX, 63);
        Ld(RCX, S_KEEP);
        a.or_(RAX, RCX);
        a.jmp(l_ret);
        // P > 192: rounds to signed zero
        a.bind(l_szero);
        Ld(RAX, S_RSIGN);
        a.shlImm(RAX, 63);
        a.jmp(l_ret);
        a.bind(l_p192);
        Ld(RAX, S_W2);
        a.shrImm(RAX, 63);
        St(S_GUARD, RAX);
        Ld(RAX, S_TAIL);
        Ld(RCX, S_W2);
        a.movImm(RDX, 0x7FFFFFFFFFFFFFFFULL);
        a.and_(RCX, RDX);
        a.or_(RAX, RCX);
        Ld(RCX, S_W1);
        a.or_(RAX, RCX);
        Ld(RCX, S_W0);
        a.or_(RAX, RCX);
        a.test(RAX, RAX);
        setBool(NE, R11);
        St(S_STICKY, R11);
        Ld(RAX, S_GUARD);
        a.test(RAX, RAX);
        a.jcc(E, l_p192z);
        Ld(RAX, S_STICKY);
        a.test(RAX, RAX);
        a.jcc(E, l_p192z);
        Ld(RAX, S_RSIGN);
        a.shlImm(RAX, 63);
        a.orImm(RAX, 1);
        a.jmp(l_ret);
        a.bind(l_p192z);
        Ld(RAX, S_RSIGN);
        a.shlImm(RAX, 63);
        a.jmp(l_ret);
        a.bind(l_pneg);
        Ld(RAX, S_P);
        a.neg(RAX);
        a.mov(RCX, RAX);
        Ld(RAX, S_W0);
        a.shlCl(RAX);
        a.movImm(RDX, (1ULL << 52) - 1);
        a.and_(RAX, RDX);
        Ld(RCX, S_RSIGN);
        a.shlImm(RCX, 63);
        a.or_(RAX, RCX);
        a.jmp(l_ret);
    }

    // ---- special result labels ------------------------------------------
    a.bind(l_ret_c);
    Ld(RAX, S_C);
    a.jmp(l_ret);
    a.bind(l_qnan);
    a.movImm(RAX, 0x7FF8000000000000ULL);
    a.jmp(l_ret);
    a.bind(l_ret_inf);
    Ld(RAX, S_RSIGN);
    a.shlImm(RAX, 63);
    a.movImm(RCX, 0x7FF0000000000000ULL);
    a.or_(RAX, RCX);
    a.jmp(l_ret);
    a.bind(l_inf);
    {
        std::string l_ok = J("fma_infok"), l_z = J("fma_infz"), l_nan = J("fma_infnan");
        Ld(RAX, S_AZERO);
        a.test(RAX, RAX);
        a.jcc(NE, l_nan);
        Ld(RAX, S_BZERO);
        a.test(RAX, RAX);
        a.jcc(NE, l_nan);
        Ld(RAX, S_CEXP);
        a.cmpImm(RAX, 0x7FF);
        a.jcc(NE, l_ok);
        Ld(RAX, S_SC);
        Ld(RCX, S_SP);
        a.cmp(RAX, RCX);
        a.jcc(E, l_ok);
        a.bind(l_nan);
        a.movImm(RAX, 0x7FF8000000000000ULL);
        a.jmp(l_ret);
        a.bind(l_ok);
        Ld(RAX, S_SP);
        a.shlImm(RAX, 63);
        a.movImm(RCX, 0x7FF0000000000000ULL);
        a.or_(RAX, RCX);
        a.jmp(l_ret);
    }
    a.bind(l_zero_prod);
    {
        std::string l_pos = J("fma_zpos");
        Ld(RAX, S_CZERO);
        a.test(RAX, RAX);
        a.jcc(E, l_ret_c);
        Ld(RAX, S_SP);
        Ld(RCX, S_SC);
        a.cmp(RAX, RCX);
        a.jcc(NE, l_pos);
        a.shlImm(RAX, 63);
        a.jmp(l_ret);
        a.bind(l_pos);
        a.xor_(RAX, RAX);
        a.jmp(l_ret);
    }
    a.bind(l_ret);
    a.mov(RSP, RBP);
    a.pop(RBP);
    a.ret();

    // x64_fmsub(a, b, c) = fma(a, -b, c)
    a.bind("x64_fmsub");
    a.movImm(R10, 0x8000000000000000ULL);
    a.xor_(RSI, R10);
    a.jmp("x64_fma");
}

// ---------------------------------------------------------------------------
// Map<K, V> runtime (x86-64 machine code).
//
// Layout and semantics mirror src/native_rt_map.cpp: the map header is 32
// bytes ([0]=len, [8]=cap, [16]=entries, [24]=reserved) and each entry is a
// 16-byte (key, value) pair.  Growth doubles the capacity (0 -> 4 -> 8 ...)
// into a fresh h_rt_alloc buffer; the old buffer is leaked (bump allocator)
// and the header never moves.  Lookup is a linear scan using an equality
// callback:
//   eq_fn(RDI = stored key, RSI = query key) -> RAX = 0/1 (non-zero = equal)
//   clone_fn(RDI = slot) -> RAX = cloned slot   (0 callback = identity)
// Helpers preserve RBX/RBP/R12-R15, keep RSP 16-byte aligned before calls and
// return a second result in RDX (the H x64 ABI has a single integer result):
//   h_rt_map_get/remove: RAX = value, RDX = found(0/1)
//   h_rt_map_set:        RAX = old value, RDX = replaced(0/1)
// Public labels: h_rt_map_new, h_rt_map_len, h_rt_map_clear,
// h_rt_map_get, h_rt_map_contains, h_rt_map_set, h_rt_map_remove,
// h_rt_map_keys, h_rt_map_values, h_rt_map_clone.
// ---------------------------------------------------------------------------
void emitX64MapRuntime(Asm& a, X64RuntimeData& data) {
    using namespace x64;
    auto Ld = [&](int reg, int off) { a.mov(reg, Mem::at(RBP, off)); };
    auto St = [&](int off, int reg) { a.mov(Mem::at(RBP, off), reg); };
    auto epilogue = [&]() {
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    };

    // h_rt_map__eq(RDI = a, RSI = b, RDX = eq_fn_or_0) -> RAX = 0/1
    {
        std::string raw = a.newLabel("map_eq_raw");
        a.bind("h_rt_map__eq");
        a.test(RDX, RDX);
        a.jcc(E, raw);
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        a.callReg(RDX);
        a.test(RAX, RAX);
        a.setcc(NE, RAX);
        a.movzx8(RAX, RAX);
        epilogue();
        a.bind(raw);
        a.cmp(RDI, RSI);
        a.setcc(E, RAX);
        a.movzx8(RAX, RAX);
        a.ret();
    }

    // h_rt_map__find(RDI = map, RSI = key, RDX = eq_fn) -> RAX = index or -1
    {
        a.bind("h_rt_map__find");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 80);
        // -8 map, -16 key, -24 eq, -32 i, -40 len, -48 entries
        St(-8, RDI);
        St(-16, RSI);
        St(-24, RDX);
        a.mov(RAX, Mem::at(RDI, 0));
        St(-40, RAX);
        a.mov(RAX, Mem::at(RDI, 16));
        St(-48, RAX);
        a.movImm(RAX, 0);
        St(-32, RAX);
        std::string loop = a.newLabel("mapfind_loop");
        std::string found = a.newLabel("mapfind_found");
        std::string nf = a.newLabel("mapfind_nf");
        a.bind(loop);
        Ld(RAX, -32);
        Ld(RCX, -40);
        a.cmp(RAX, RCX);
        a.jcc(AE, nf);
        Ld(R8, -48);
        Ld(R9, -32);
        a.shlImm(R9, 4);
        a.add(R8, R9);
        a.mov(RDI, Mem::at(R8, 0));
        Ld(RSI, -16);
        Ld(RDX, -24);
        a.call("h_rt_map__eq");
        a.test(RAX, RAX);
        a.jcc(NE, found);
        Ld(RAX, -32);
        a.inc(RAX);
        St(-32, RAX);
        a.jmp(loop);
        a.bind(found);
        Ld(RAX, -32);
        epilogue();
        a.bind(nf);
        a.movImm(RAX, 0xFFFFFFFFFFFFFFFFULL);
        epilogue();
    }

    // h_rt_map__reserve(RDI = map, RSI = needed_cap): grow entries so that
    // cap >= needed (0 -> 4, then doubling) through h_rt_realloc (which also
    // releases the old custom-allocated buffer through the dealloc hook).
    {
        a.bind("h_rt_map__reserve");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        // -8 map, -16 needed, -24 cap, -32 newcap
        St(-8, RDI);
        St(-16, RSI);
        a.mov(RAX, Mem::at(RDI, 8));
        St(-24, RAX);
        a.cmp(RAX, RSI);
        std::string done = a.newLabel("mapres_done");
        std::string have = a.newLabel("mapres_have");
        std::string loop = a.newLabel("mapres_loop");
        std::string grow = a.newLabel("mapres_grow");
        std::string oom = a.newLabel("mapres_oom");
        a.jcc(AE, done);
        a.test(RAX, RAX);
        a.jcc(NE, have);
        a.movImm(RAX, 4);
        a.bind(have);
        a.bind(loop);
        Ld(RCX, -16);
        a.cmp(RAX, RCX);
        a.jcc(AE, grow);
        // Guard the doubling so cap * 16 can never wrap; allocation of an
        // absurd capacity panics "out of memory" like ARM64.
        a.movImm(RDX, 0x0800000000000000ULL);
        a.cmp(RAX, RDX);
        a.jcc(AE, oom);
        a.add(RAX, RAX);
        a.jmp(loop);
        a.bind(grow);
        St(-32, RAX);
        a.mov(RSI, RAX);
        a.shlImm(RSI, 4);  // new bytes = newCap * 16
        Ld(R9, -8);
        a.mov(RDI, Mem::at(R9, 16));  // old entries ptr (may be 0)
        a.call("h_rt_realloc");
        Ld(R9, -8);
        a.mov(Mem::at(R9, 16), RAX);
        Ld(RAX, -32);
        a.mov(Mem::at(R9, 8), RAX);
        a.bind(done);
        epilogue();
        a.bind(oom);
        // Leave the frame before tail-calling the panic helper so its entry
        // stack alignment matches a normal `call`.
        a.mov(RSP, RBP);
        a.pop(RBP);
        loadStrChars(a, RDI, data.msgOom);
        a.jmp("h_rt_panic");
    }

    // h_rt_map__push_entry(RDI = map, RSI = key, RDX = value)
    {
        a.bind("h_rt_map__push_entry");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        // -8 map, -16 key, -24 value
        St(-8, RDI);
        St(-16, RSI);
        St(-24, RDX);
        a.mov(RAX, Mem::at(RDI, 0));
        a.addImm(RAX, 1);
        a.mov(RSI, RAX);
        Ld(RDI, -8);
        a.call("h_rt_map__reserve");
        Ld(R8, -8);
        a.mov(R9, Mem::at(R8, 0));
        a.mov(R10, Mem::at(R8, 16));
        a.mov(R11, R9);
        a.shlImm(R11, 4);
        a.add(R10, R11);
        Ld(RAX, -16);
        a.mov(Mem::at(R10, 0), RAX);
        Ld(RAX, -24);
        a.mov(Mem::at(R10, 8), RAX);
        a.addImm(R9, 1);
        a.mov(Mem::at(R8, 0), R9);
        epilogue();
    }

    // h_rt_map_new(RDI = cap_hint) -> RAX = map
    {
        a.bind("h_rt_map_new");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        // -8 hint, -16 header
        a.mov(RAX, RDI);
        a.test(RAX, RAX);
        std::string nonneg = a.newLabel("mapnew_nonneg");
        std::string hintOk = a.newLabel("mapnew_hintok");
        std::string done = a.newLabel("mapnew_done");
        a.jcc(NS, nonneg);
        a.movImm(RAX, 0);
        a.bind(nonneg);
        a.movImm(RCX, 0x1000000000ULL);  // clamp to 2^36 entries
        a.cmp(RAX, RCX);
        a.jcc(LE, hintOk);
        a.mov(RAX, RCX);
        a.bind(hintOk);
        St(-8, RAX);
        a.movImm(RDI, 32);
        a.call("h_rt_alloc");
        St(-16, RAX);
        a.movImm(RCX, 0);
        a.mov(Mem::at(RAX, 0), RCX);
        a.mov(Mem::at(RAX, 16), RCX);
        a.mov(Mem::at(RAX, 24), RCX);
        Ld(R8, -8);
        a.mov(Mem::at(RAX, 8), R8);
        a.test(R8, R8);
        a.jcc(E, done);
        a.mov(RDI, R8);
        a.shlImm(RDI, 4);
        a.call("h_rt_alloc");
        Ld(R9, -16);
        a.mov(Mem::at(R9, 16), RAX);
        a.bind(done);
        Ld(RAX, -16);
        epilogue();
    }

    // h_rt_map_len(RDI = map) -> RAX = len
    {
        a.bind("h_rt_map_len");
        a.mov(RAX, Mem::at(RDI, 0));
        a.ret();
    }

    // h_rt_map_clear(RDI = map): len = 0, keeps cap and the entry buffer.
    {
        a.bind("h_rt_map_clear");
        a.movImm(RAX, 0);
        a.mov(Mem::at(RDI, 0), RAX);
        a.ret();
    }

    // h_rt_map_get(RDI = map, RSI = key, RDX = eq_fn)
    //   -> RAX = value (0 when missing), RDX = found(0/1)
    {
        a.bind("h_rt_map_get");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        // -8 map
        St(-8, RDI);
        a.call("h_rt_map__find");
        std::string nf = a.newLabel("mapget_nf");
        std::string done = a.newLabel("mapget_done");
        a.test(RAX, RAX);
        a.jcc(S, nf);
        a.shlImm(RAX, 4);
        Ld(R8, -8);
        a.mov(R9, Mem::at(R8, 16));
        a.add(R9, RAX);
        a.mov(RAX, Mem::at(R9, 8));
        a.movImm(RDX, 1);
        a.jmp(done);
        a.bind(nf);
        a.movImm(RAX, 0);
        a.movImm(RDX, 0);
        a.bind(done);
        epilogue();
    }

    // h_rt_map_contains(RDI = map, RSI = key, RDX = eq_fn) -> RAX = 0/1
    {
        a.bind("h_rt_map_contains");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        a.call("h_rt_map__find");
        a.test(RAX, RAX);
        a.setcc(NS, RAX);
        a.movzx8(RAX, RAX);
        epilogue();
    }

    // h_rt_map_set(RDI = map, RSI = key, RDX = value, RCX = eq_fn)
    //   -> RAX = old value, RDX = replaced(0/1)
    {
        a.bind("h_rt_map_set");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        // -8 map, -16 key, -24 value, -32 eq
        St(-8, RDI);
        St(-16, RSI);
        St(-24, RDX);
        St(-32, RCX);
        a.mov(RDX, RCX);
        a.call("h_rt_map__find");
        std::string nf = a.newLabel("mapset_nf");
        std::string done = a.newLabel("mapset_done");
        a.test(RAX, RAX);
        a.jcc(S, nf);
        a.shlImm(RAX, 4);
        Ld(R8, -8);
        a.mov(R9, Mem::at(R8, 16));
        a.add(R9, RAX);
        a.mov(RAX, Mem::at(R9, 8));
        Ld(R10, -24);
        a.mov(Mem::at(R9, 8), R10);
        a.movImm(RDX, 1);
        a.jmp(done);
        a.bind(nf);
        Ld(RDI, -8);
        Ld(RSI, -16);
        Ld(RDX, -24);
        a.call("h_rt_map__push_entry");
        a.movImm(RAX, 0);
        a.movImm(RDX, 0);
        a.bind(done);
        epilogue();
    }

    // h_rt_map_remove(RDI = map, RSI = key, RDX = eq_fn)
    //   -> RAX = old value, RDX = found(0/1).  Moves the last entry into the
    // hole (storage order of the remaining entries is not preserved).
    {
        a.bind("h_rt_map_remove");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 80);
        // -8 map, -16 key, -24 eq, -32 index, -40 newlen, -48 entries, -56 old
        St(-8, RDI);
        St(-16, RSI);
        St(-24, RDX);
        a.call("h_rt_map__find");
        std::string nf = a.newLabel("maprem_nf");
        std::string lastCase = a.newLabel("maprem_last");
        std::string done = a.newLabel("maprem_done");
        a.test(RAX, RAX);
        a.jcc(S, nf);
        St(-32, RAX);
        Ld(R8, -8);
        a.mov(R9, Mem::at(R8, 0));
        a.dec(R9);
        St(-40, R9);
        a.mov(R10, Mem::at(R8, 16));
        St(-48, R10);
        a.mov(R11, RAX);
        a.shlImm(R11, 4);
        a.add(R11, R10);
        a.mov(RAX, Mem::at(R11, 8));
        St(-56, RAX);
        Ld(RCX, -32);
        Ld(RDX, -40);
        a.cmp(RCX, RDX);
        a.jcc(E, lastCase);
        Ld(R8, -48);
        Ld(R9, -40);
        a.shlImm(R9, 4);
        a.add(R8, R9);
        a.mov(RAX, Mem::at(R8, 0));
        a.mov(Mem::at(R11, 0), RAX);
        a.mov(RAX, Mem::at(R8, 8));
        a.mov(Mem::at(R11, 8), RAX);
        a.bind(lastCase);
        Ld(R8, -8);
        Ld(R9, -40);
        a.mov(Mem::at(R8, 0), R9);
        Ld(RAX, -56);
        a.movImm(RDX, 1);
        a.jmp(done);
        a.bind(nf);
        a.movImm(RAX, 0);
        a.movImm(RDX, 0);
        a.bind(done);
        epilogue();
    }

    // h_rt_map_keys(RDI = map, RSI = clone_key_fn_or_0) -> RAX = Array
    // h_rt_map_values(RDI = map, RSI = clone_val_fn_or_0) -> RAX = Array
    // New arrays hold the slots in current storage order.
    for (int which = 0; which < 2; ++which) {
        const bool isKeys = (which == 0);
        const std::string fnName = isKeys ? "h_rt_map_keys" : "h_rt_map_values";
        const std::string pfx = isKeys ? "mapkeys" : "mapvals";
        const int fieldOff = isKeys ? 0 : 8;
        a.bind(fnName);
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 80);
        // -8 map, -16 clone_fn, -24 len, -32 arr, -40 i
        St(-8, RDI);
        St(-16, RSI);
        a.mov(R8, Mem::at(RDI, 0));
        St(-24, R8);
        a.mov(RDI, R8);
        a.call("h_rt_arr_new");
        St(-32, RAX);
        a.movImm(RAX, 0);
        St(-40, RAX);
        std::string loop = a.newLabel(pfx + "_loop");
        std::string raw = a.newLabel(pfx + "_raw");
        std::string have = a.newLabel(pfx + "_have");
        std::string done = a.newLabel(pfx + "_done");
        a.bind(loop);
        Ld(R8, -40);
        Ld(R9, -24);
        a.cmp(R8, R9);
        a.jcc(AE, done);
        Ld(R10, -8);
        a.mov(R11, Mem::at(R10, 16));
        a.mov(RAX, R8);
        a.shlImm(RAX, 4);
        a.add(R11, RAX);
        a.mov(RDI, Mem::at(R11, fieldOff));
        Ld(RDX, -16);
        a.test(RDX, RDX);
        a.jcc(E, raw);
        a.callReg(RDX);
        a.jmp(have);
        a.bind(raw);
        a.mov(RAX, RDI);
        a.bind(have);
        Ld(R8, -32);
        Ld(R9, -40);
        a.mov(Mem::indexed(R8, R9, 8, 16), RAX);
        Ld(R8, -40);
        a.inc(R8);
        St(-40, R8);
        a.jmp(loop);
        a.bind(done);
        Ld(R8, -32);
        Ld(R9, -24);
        a.mov(Mem::at(R8, 0), R9);
        a.mov(RAX, R8);
        epilogue();
    }

    // h_rt_map_clone(RDI = map, RSI = eq_fn, RDX = clone_key_fn,
    //                RCX = clone_val_fn) -> RAX = new map
    // Deep copy: a new map with capacity len; each key/value is passed through
    // the corresponding clone callback when non-zero (eq_fn is unused, as in
    // ARM64, because entries are appended directly).  Order is preserved.
    {
        a.bind("h_rt_map_clone");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 96);
        // -8 src, -16 clone_key, -24 clone_val, -32 len, -40 dst, -48 i, -56 newkey
        St(-8, RDI);
        St(-16, RDX);
        St(-24, RCX);
        a.mov(R8, Mem::at(RDI, 0));
        St(-32, R8);
        a.mov(RDI, R8);
        a.call("h_rt_map_new");
        St(-40, RAX);
        a.movImm(RAX, 0);
        St(-48, RAX);
        std::string loop = a.newLabel("mapclone_loop");
        std::string keyRaw = a.newLabel("mapclone_keyraw");
        std::string keyDone = a.newLabel("mapclone_keydone");
        std::string valRaw = a.newLabel("mapclone_valraw");
        std::string valDone = a.newLabel("mapclone_valdone");
        std::string done = a.newLabel("mapclone_done");
        a.bind(loop);
        Ld(R8, -48);
        Ld(R9, -32);
        a.cmp(R8, R9);
        a.jcc(AE, done);
        // clone key
        Ld(R10, -8);
        a.mov(R11, Mem::at(R10, 16));
        a.mov(RAX, R8);
        a.shlImm(RAX, 4);
        a.add(R11, RAX);
        a.mov(RDI, Mem::at(R11, 0));
        Ld(RDX, -16);
        a.test(RDX, RDX);
        a.jcc(E, keyRaw);
        a.callReg(RDX);
        a.jmp(keyDone);
        a.bind(keyRaw);
        a.mov(RAX, RDI);
        a.bind(keyDone);
        St(-56, RAX);
        // clone value (reload the source entries pointer: a clone callback
        // may itself allocate and grow other maps, but never this one)
        Ld(R8, -48);
        Ld(R10, -8);
        a.mov(R11, Mem::at(R10, 16));
        a.mov(RAX, R8);
        a.shlImm(RAX, 4);
        a.add(R11, RAX);
        a.mov(RDI, Mem::at(R11, 8));
        Ld(RDX, -24);
        a.test(RDX, RDX);
        a.jcc(E, valRaw);
        a.callReg(RDX);
        a.jmp(valDone);
        a.bind(valRaw);
        a.mov(RAX, RDI);
        a.bind(valDone);
        a.mov(RDX, RAX);
        Ld(RSI, -56);
        Ld(RDI, -40);
        a.call("h_rt_map__push_entry");
        Ld(R8, -48);
        a.inc(R8);
        St(-48, R8);
        a.jmp(loop);
        a.bind(done);
        Ld(RAX, -40);
        epilogue();
    }
}

// ---------------------------------------------------------------------------
// Set<T> runtime (x86-64 machine code).
//
// Layout and semantics mirror src/native_rt_map.cpp's emitNativeSetRuntime:
// a 32-byte header [0]=len, [8]=cap, [16]=entries, [24]=reserved, 8-byte
// element slots, linear scan with an equality callback and an order-
// preserving remove (later entries shift left by one slot).  Entries grow
// through h_rt_realloc (0 -> 4, then doubling); the header never moves.
//   eq_fn(RDI = stored value, RSI = query value) -> RAX = 0/1
//   clone_fn(RDI = slot) -> RAX = cloned slot   (0 callback = identity)
// Public labels: h_rt_set_new, h_rt_set_len, h_rt_set_clear,
// h_rt_set_contains, h_rt_set_insert, h_rt_set_remove, h_rt_set_values,
// h_rt_set_clone.
// ---------------------------------------------------------------------------
void emitX64SetRuntime(Asm& a, X64RuntimeData& data) {
    using namespace x64;
    auto Ld = [&](int reg, int off) { a.mov(reg, Mem::at(RBP, off)); };
    auto St = [&](int off, int reg) { a.mov(Mem::at(RBP, off), reg); };
    auto epilogue = [&]() {
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    };

    // h_rt_set__find(RDI = set, RSI = value, RDX = eq_fn) -> RAX = index or -1
    {
        a.bind("h_rt_set__find");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 80);
        // -8 set, -16 value, -24 eq, -32 len, -40 entries, -48 i
        St(-8, RDI);
        St(-16, RSI);
        St(-24, RDX);
        a.mov(RAX, Mem::at(RDI, 0));
        St(-32, RAX);
        a.mov(RAX, Mem::at(RDI, 16));
        St(-40, RAX);
        a.movImm(RAX, 0);
        St(-48, RAX);
        std::string loop = a.newLabel("setfind_loop");
        std::string found = a.newLabel("setfind_found");
        std::string nf = a.newLabel("setfind_nf");
        a.bind(loop);
        Ld(RAX, -48);
        Ld(RCX, -32);
        a.cmp(RAX, RCX);
        a.jcc(AE, nf);
        Ld(R8, -40);
        Ld(R9, -48);
        a.mov(R10, Mem::indexed(R8, R9, 8, 0));
        a.mov(RDI, R10);
        Ld(RSI, -16);
        Ld(RDX, -24);
        a.call("h_rt_map__eq");
        a.test(RAX, RAX);
        a.jcc(NE, found);
        Ld(RAX, -48);
        a.inc(RAX);
        St(-48, RAX);
        a.jmp(loop);
        a.bind(found);
        Ld(RAX, -48);
        epilogue();
        a.bind(nf);
        a.movImm(RAX, 0xFFFFFFFFFFFFFFFFULL);
        epilogue();
    }

    // h_rt_set__reserve(RDI = set, RSI = needed_cap): grow entries so that
    // cap >= needed (0 -> 4, then doubling) using h_rt_realloc.
    {
        a.bind("h_rt_set__reserve");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        // -8 set, -16 needed, -24 cap, -32 newcap
        St(-8, RDI);
        St(-16, RSI);
        a.mov(RAX, Mem::at(RDI, 8));
        St(-24, RAX);
        a.cmp(RAX, RSI);
        std::string done = a.newLabel("setres_done");
        std::string have = a.newLabel("setres_have");
        std::string loop = a.newLabel("setres_loop");
        std::string grow = a.newLabel("setres_grow");
        std::string oom = a.newLabel("setres_oom");
        a.jcc(AE, done);
        a.test(RAX, RAX);
        a.jcc(NE, have);
        a.movImm(RAX, 4);
        a.bind(have);
        a.bind(loop);
        Ld(RCX, -16);
        a.cmp(RAX, RCX);
        a.jcc(AE, grow);
        a.movImm(RDX, 0x0800000000000000ULL);
        a.cmp(RAX, RDX);
        a.jcc(AE, oom);
        a.add(RAX, RAX);
        a.jmp(loop);
        a.bind(grow);
        St(-32, RAX);
        a.mov(RSI, RAX);
        a.shlImm(RSI, 3);  // new bytes = newCap * 8
        Ld(R9, -8);
        a.mov(RDI, Mem::at(R9, 16));  // old entries ptr (may be 0)
        a.call("h_rt_realloc");
        Ld(R9, -8);
        a.mov(Mem::at(R9, 16), RAX);
        Ld(RAX, -32);
        a.mov(Mem::at(R9, 8), RAX);
        a.bind(done);
        epilogue();
        a.bind(oom);
        a.mov(RSP, RBP);
        a.pop(RBP);
        loadStrChars(a, RDI, data.msgOom);
        a.jmp("h_rt_panic");
    }

    // h_rt_set__push_entry(RDI = set, RSI = value): append at entries[len]
    // without equality checks (caller guarantees uniqueness).
    {
        a.bind("h_rt_set__push_entry");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        // -8 set, -16 value
        St(-8, RDI);
        St(-16, RSI);
        a.mov(RAX, Mem::at(RDI, 0));
        a.addImm(RAX, 1);
        a.mov(RSI, RAX);
        Ld(RDI, -8);
        a.call("h_rt_set__reserve");
        Ld(R8, -8);
        a.mov(R9, Mem::at(R8, 0));
        a.mov(R10, Mem::at(R8, 16));
        Ld(RAX, -16);
        a.mov(Mem::indexed(R10, R9, 8, 0), RAX);
        a.addImm(R9, 1);
        a.mov(Mem::at(R8, 0), R9);
        epilogue();
    }

    // h_rt_set_new(RDI = cap_hint) -> RAX = set
    // Header: [0]=len, [8]=cap, [16]=entries, [24]=reserved.
    {
        a.bind("h_rt_set_new");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        // -8 hint, -16 header
        a.mov(RAX, RDI);
        a.test(RAX, RAX);
        std::string nonneg = a.newLabel("setnew_nonneg");
        std::string hintOk = a.newLabel("setnew_hintok");
        std::string done = a.newLabel("setnew_done");
        a.jcc(NS, nonneg);
        a.movImm(RAX, 0);
        a.bind(nonneg);
        a.movImm(RCX, 0x1000000000ULL);  // clamp to 2^36 entries
        a.cmp(RAX, RCX);
        a.jcc(LE, hintOk);
        a.mov(RAX, RCX);
        a.bind(hintOk);
        St(-8, RAX);
        a.movImm(RDI, 32);
        a.call("h_rt_alloc");
        St(-16, RAX);
        a.movImm(RCX, 0);
        a.mov(Mem::at(RAX, 0), RCX);
        a.mov(Mem::at(RAX, 16), RCX);
        a.mov(Mem::at(RAX, 24), RCX);
        Ld(R8, -8);
        a.mov(Mem::at(RAX, 8), R8);
        a.test(R8, R8);
        a.jcc(E, done);
        a.mov(RDI, R8);
        a.shlImm(RDI, 3);
        a.call("h_rt_alloc");
        Ld(R9, -16);
        a.mov(Mem::at(R9, 16), RAX);
        a.bind(done);
        Ld(RAX, -16);
        epilogue();
    }

    // h_rt_set_len(RDI = set) -> RAX = len
    {
        a.bind("h_rt_set_len");
        a.mov(RAX, Mem::at(RDI, 0));
        a.ret();
    }

    // h_rt_set_clear(RDI = set): len = 0, keeps cap and entries.
    {
        a.bind("h_rt_set_clear");
        a.movImm(RAX, 0);
        a.mov(Mem::at(RDI, 0), RAX);
        a.ret();
    }

    // h_rt_set_contains(RDI = set, RSI = value, RDX = eq_fn) -> RAX = 0/1
    {
        a.bind("h_rt_set_contains");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        a.call("h_rt_set__find");
        a.test(RAX, RAX);
        a.setcc(NS, RAX);
        a.movzx8(RAX, RAX);
        epilogue();
    }

    // h_rt_set_insert(RDI = set, RSI = value, RDX = eq_fn)
    //   -> RAX = inserted(0/1)
    {
        a.bind("h_rt_set_insert");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        // -8 set, -16 value, -24 eq
        St(-8, RDI);
        St(-16, RSI);
        St(-24, RDX);
        a.call("h_rt_set__find");
        std::string exists = a.newLabel("setins_exists");
        a.test(RAX, RAX);
        a.jcc(NS, exists);
        Ld(RDI, -8);
        Ld(RSI, -16);
        a.call("h_rt_set__push_entry");
        a.movImm(RAX, 1);
        epilogue();
        a.bind(exists);
        a.movImm(RAX, 0);
        epilogue();
    }

    // h_rt_set_remove(RDI = set, RSI = value, RDX = eq_fn) -> RAX = removed
    // Removes the matching entry and shifts every later entry one slot left,
    // preserving insertion order.
    {
        a.bind("h_rt_set_remove");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 96);
        // -8 set, -16 value, -24 eq, -32 idx, -40 old len, -48 entries,
        // -56 new len, -64 i
        St(-8, RDI);
        St(-16, RSI);
        St(-24, RDX);
        a.call("h_rt_set__find");
        std::string nf = a.newLabel("setrem_nf");
        std::string loop = a.newLabel("setrem_loop");
        std::string done = a.newLabel("setrem_done");
        a.test(RAX, RAX);
        a.jcc(S, nf);
        St(-32, RAX);
        Ld(R8, -8);
        a.mov(R9, Mem::at(R8, 0));
        St(-40, R9);
        a.mov(R10, Mem::at(R8, 16));
        St(-48, R10);
        a.dec(R9);
        St(-56, R9);
        Ld(RCX, -32);
        St(-64, RCX);
        a.bind(loop);
        Ld(RCX, -64);
        Ld(RDX, -56);
        a.cmp(RCX, RDX);
        a.jcc(AE, done);
        Ld(R10, -48);
        a.mov(RAX, Mem::indexed(R10, RCX, 8, 8));   // entries[i + 1]
        a.mov(Mem::indexed(R10, RCX, 8, 0), RAX);   // entries[i] = it
        a.inc(RCX);
        St(-64, RCX);
        a.jmp(loop);
        a.bind(done);
        Ld(R8, -8);
        Ld(R9, -56);
        a.mov(Mem::at(R8, 0), R9);
        a.movImm(RAX, 1);
        epilogue();
        a.bind(nf);
        a.movImm(RAX, 0);
        epilogue();
    }

    // h_rt_set_values(RDI = set, RSI = clone_fn_or_0) -> RAX = ordinary Array
    // New Array with capacity == len holding the elements in insertion order,
    // each passed through the clone callback when non-zero.
    {
        a.bind("h_rt_set_values");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 80);
        // -8 set, -16 clone_fn, -24 len, -32 arr, -40 i
        St(-8, RDI);
        St(-16, RSI);
        Ld(R8, -8);
        a.mov(R8, Mem::at(R8, 0));
        St(-24, R8);
        a.mov(RDI, R8);
        a.call("h_rt_arr_new");
        St(-32, RAX);
        a.movImm(RAX, 0);
        St(-40, RAX);
        std::string loop = a.newLabel("setvals_loop");
        std::string raw = a.newLabel("setvals_raw");
        std::string have = a.newLabel("setvals_have");
        std::string done = a.newLabel("setvals_done");
        a.bind(loop);
        Ld(RAX, -40);
        Ld(R9, -24);
        a.cmp(RAX, R9);
        a.jcc(AE, done);
        Ld(R8, -8);
        a.mov(R10, Mem::at(R8, 16));
        Ld(R11, -40);
        a.mov(RDI, Mem::indexed(R10, R11, 8, 0));
        Ld(RDX, -16);
        a.test(RDX, RDX);
        a.jcc(E, raw);
        a.callReg(RDX);
        a.jmp(have);
        a.bind(raw);
        a.mov(RAX, RDI);
        a.bind(have);
        Ld(R8, -32);
        Ld(R9, -40);
        a.mov(Mem::indexed(R8, R9, 8, 16), RAX);
        Ld(RAX, -40);
        a.inc(RAX);
        St(-40, RAX);
        a.jmp(loop);
        a.bind(done);
        Ld(R8, -32);
        Ld(R9, -24);
        a.mov(Mem::at(R8, 0), R9);
        a.mov(RAX, R8);
        epilogue();
    }

    // h_rt_set_clone(RDI = set, RSI = clone_fn_or_0) -> RAX = new set
    // Deep copy: a new set with capacity len; elements are appended directly
    // (the source set is unique by construction) in insertion order.
    {
        a.bind("h_rt_set_clone");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 80);
        // -8 src, -16 clone_fn, -24 len, -32 dst, -40 i
        St(-8, RDI);
        St(-16, RSI);
        Ld(R8, -8);
        a.mov(R8, Mem::at(R8, 0));
        St(-24, R8);
        a.mov(RDI, R8);
        a.call("h_rt_set_new");
        St(-32, RAX);
        a.movImm(RAX, 0);
        St(-40, RAX);
        std::string loop = a.newLabel("setclone_loop");
        std::string raw = a.newLabel("setclone_raw");
        std::string have = a.newLabel("setclone_have");
        std::string done = a.newLabel("setclone_done");
        a.bind(loop);
        Ld(RAX, -40);
        Ld(R9, -24);
        a.cmp(RAX, R9);
        a.jcc(AE, done);
        Ld(R8, -8);
        a.mov(R10, Mem::at(R8, 16));
        Ld(R11, -40);
        a.mov(RDI, Mem::indexed(R10, R11, 8, 0));
        Ld(RDX, -16);
        a.test(RDX, RDX);
        a.jcc(E, raw);
        a.callReg(RDX);
        a.jmp(have);
        a.bind(raw);
        a.mov(RAX, RDI);
        a.bind(have);
        a.mov(RSI, RAX);
        Ld(RDI, -32);
        a.call("h_rt_set__push_entry");
        Ld(RAX, -40);
        a.inc(RAX);
        St(-40, RAX);
        a.jmp(loop);
        a.bind(done);
        Ld(RAX, -32);
        epilogue();
    }
}

// ---------------------------------------------------------------------------
// Windows (Win64 ABI) OS boundary helpers.
//
// H-to-H calls keep the H convention (integer/pointer arguments in RDI, RSI,
// RDX, RCX, R8, R9; RSP%16==0 before a call; RBX/RBP/R12-R15 preserved).
// Only the calls into kernel32 follow the Win64 ABI: integer/pointer
// arguments in RCX, RDX, R8, R9, 32 bytes of shadow space at [rsp..rsp+0x1f],
// and RSP%16==0 at the call.  Runtime functions are entered with RSP%16==8
// (the H caller's `call` pushed the return address), so a non-leaf helper
// subtracts 0x28 (or pushes one callee-saved register and subtracts 0x20) to
// restore 16-byte alignment and reserve the shadow space.
// ---------------------------------------------------------------------------

// h_rt_write(fd=RDI, buf=RSI, len=RDX) -> RAX.  fd 1/2 map to
// GetStdHandle(STD_OUTPUT_HANDLE=-11 / STD_ERROR_HANDLE=-12); the buffer is
// written with WriteFile in a loop until every byte was written.  Returns 0
// on success (or for len <= 0) and -1 on any error (unsupported fd, invalid
// handle, failed WriteFile, or a write that made no progress).  Only
// caller-saved H registers plus RBX (saved/restored) are touched; RDI/RSI
// are caller-saved in the H ABI and callee-saved in Win64, so they hold the
// handle and buffer across API calls.
void emitX64WinWrite(Asm& a) {
    a.bind("h_rt_write");
    std::string fdOut = a.newLabel("wr_fdout");
    std::string fdErr = a.newLabel("wr_fderr");
    std::string getHandle = a.newLabel("wr_gethandle");
    std::string loop = a.newLabel("wr_loop");
    std::string epilogue = a.newLabel("wr_epi");
    std::string errRet = a.newLabel("wr_err");
    std::string zero = a.newLabel("wr_zero");
    a.test(RDX, RDX);
    a.jcc(LE, zero);
    // Entry RSP%16==8.  push rbx -> 0; sub 0x30 -> 0.  Stack layout:
    //   [rsp+0x00..0x1f] 32-byte shadow space for the callee
    //   [rsp+0x20]       5th argument slot (lpOverlapped = NULL)
    //   [rsp+0x28]       4th argument out slot (lpNumberOfBytesWritten, DWORD)
    a.push(RBX);
    a.subImm(RSP, 0x30);
    a.mov(RBX, RDX);  // remaining
    a.cmpImm(RDI, 1);
    a.jcc(E, fdOut);
    a.cmpImm(RDI, 2);
    a.jcc(E, fdErr);
    a.movImm(RAX, -1);  // unsupported fd: negative error, like EBADF
    a.jmp(epilogue);
    a.bind(fdOut);
    a.mov32Imm(RCX, 0xFFFFFFF5u);  // (DWORD)-11 = STD_OUTPUT_HANDLE
    a.jmp(getHandle);
    a.bind(fdErr);
    a.mov32Imm(RCX, 0xFFFFFFF4u);  // (DWORD)-12 = STD_ERROR_HANDLE
    a.bind(getHandle);
    a.call("__imp_GetStdHandle");
    a.cmpImm(RAX, -1);  // INVALID_HANDLE_VALUE
    a.jcc(E, errRet);
    a.test(RAX, RAX);
    a.jcc(E, errRet);
    a.mov(RDI, RAX);  // handle: Win64 callee-saved, survives the calls below
    a.movImm(RAX, 0);
    a.mov(Mem::at(RSP, 0x20), RAX);  // lpOverlapped = NULL
    a.mov(Mem::at(RSP, 0x28), RAX);  // zero the written DWORD (+ high half)
    a.bind(loop);
    a.mov(RCX, RDI);
    a.mov(RDX, RSI);
    a.mov(R8, RBX);
    a.lea(R9, Mem::at(RSP, 0x28));
    a.call("__imp_WriteFile");
    a.mov32(RAX, RAX);  // BOOL is returned in EAX; zero-extend
    a.test(RAX, RAX);
    a.jcc(E, errRet);
    a.mov(RAX, Mem::at(RSP, 0x28));  // lpNumberOfBytesWritten (low DWORD)
    a.test(RAX, RAX);
    a.jcc(LE, errRet);  // no progress
    a.add(RSI, RAX);
    a.sub(RBX, RAX);
    a.test(RBX, RBX);
    a.jcc(G, loop);
    a.movImm(RAX, 0);
    a.jmp(epilogue);
    a.bind(errRet);
    a.movImm(RAX, -1);
    a.bind(epilogue);
    a.addImm(RSP, 0x30);
    a.pop(RBX);
    a.ret();
    a.bind(zero);
    a.movImm(RAX, 0);
    a.ret();
}

// h_rt_exit(code=RDI): ExitProcess(code), does not return.
void emitX64WinExit(Asm& a) {
    a.bind("h_rt_exit");
    // Entry RSP%16==8; sub 0x28 -> RSP%16==0 with 32 bytes of shadow space.
    a.subImm(RSP, 0x28);
    a.mov32(RCX, RDI);  // ExitProcess(uExitCode = code)
    a.call("__imp_ExitProcess");
    a.ud2();  // ExitProcess does not return
}


// ---------------------------------------------------------------------------
// Windows W1 runtime: process arguments, environment, stdin, files, clocks
// and child-process capture (KERNEL32 + SHELL32, Win64 ABI).
//
// Every public helper keeps the H calling convention (arguments in RDI, RSI,
// RDX, RCX, R8, R9; result in RAX; RBX/RBP/R12-R15 preserved) and only the
// calls into kernel32/shell32 follow the Win64 ABI (RCX/RDX/R8/R9, 32 bytes
// of shadow space, outgoing arguments at [rsp+0x20...], RSP%16==0 at every
// call).  Frames use RBP and subtract a multiple of 16 so both H calls and
// Win64 API calls stay aligned.  The portable helpers h_rt_alloc,
// h_rt_realloc, h_rt_str_from_buf, h_rt_str_concat, h_rt_i64_to_str,
// h_rt_cstr_to_str and h_rt_io_make_block/_make_err1/_make_err2/_err_num are
// shared with the Linux runtime and emitted by emitX64IoRuntime before it
// branches to this emitter.
//
// Labels emitted:
//   h_rt_env, h_rt_read_line, h_rt_read_file, h_rt_write_file,
//   h_rt_now_ms, h_rt_monotonic_ms, h_rt_clock, h_rt_sleep_ms, h_rt_exec,
//   h_rt_win_init_args (lazy argv capture for the shared h_rt_build_args)
// Internal helpers: h_rt_win_hstr_to_wide, h_rt_win_wide_to_hstr,
//   h_rt_win_needs_quote, h_rt_win_quote_len, h_rt_win_quote_copy,
//   h_rt_win_build_cmdline, h_rt_win_dup_inherit.
// ---------------------------------------------------------------------------
// Error-text labels shared by the W1 file and exec helpers.
struct X64WinIoData {
    std::string sReadOpen;
    std::string sReadFail;
    std::string sWriteOpen;
    std::string sWriteFail;
    std::string sExitPrefix;
    std::string sPipeFailed;
};

// UTF-16 <-> UTF-8 conversion helpers.
void emitX64WinUtf16Helpers(Asm& a) {
    using namespace x64;
    auto epilogue = [&]() {
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    };

    // ------------------------------------------------------------------
    // h_rt_win_hstr_to_wide(RDI=H String) -> RAX = NUL-terminated UTF-16
    // buffer (bump heap) or 0 when the string cannot be converted.
    // ------------------------------------------------------------------
    {
        const int S_SRC = -8, S_LEN = -16, S_WCNT = -24, S_DST = -32;
        std::string lEmpty = a.newLabel("w2w_empty");
        std::string lFail = a.newLabel("w2w_fail");
        a.bind("h_rt_win_hstr_to_wide");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x60);
        a.mov(Mem::at(RBP, S_SRC), RDI);
        a.mov(R8, Mem::at(RDI, -8));
        a.mov(Mem::at(RBP, S_LEN), R8);
        a.test(R8, R8);
        a.jcc(E, lEmpty);
        a.movImm(RAX, 0x7FFFFFFF);
        a.cmp(R8, RAX);
        a.jcc(A, lFail);
        // MultiByteToWideChar(CP_UTF8=65001, 0, src, len, NULL, 0)
        a.mov32Imm(RCX, 65001);
        a.xor_(RDX, RDX);
        a.mov(R8, Mem::at(RBP, S_SRC));
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.xor_(RAX, RAX);
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.mov(Mem::at(RSP, 0x28), RAX);
        a.call("__imp_MultiByteToWideChar");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lFail);
        a.mov(Mem::at(RBP, S_WCNT), RAX);
        a.mov(RDI, RAX);
        a.inc(RDI);
        a.shlImm(RDI, 1);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_DST), RAX);
        // MultiByteToWideChar(CP_UTF8, 0, src, len, dst, wcnt)
        a.mov32Imm(RCX, 65001);
        a.xor_(RDX, RDX);
        a.mov(R8, Mem::at(RBP, S_SRC));
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.mov(RAX, Mem::at(RBP, S_DST));
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.mov(RAX, Mem::at(RBP, S_WCNT));
        a.mov(Mem::at(RSP, 0x28), RAX);
        a.call("__imp_MultiByteToWideChar");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lFail);
        a.mov(R8, Mem::at(RBP, S_DST));
        a.mov(R9, Mem::at(RBP, S_WCNT));
        a.xor_(RAX, RAX);
        a.strh(RAX, Mem::indexed(R8, R9, 2, 0));
        a.mov(RAX, R8);
        epilogue();
        a.bind(lEmpty);
        a.movImm(RDI, 2);
        a.call("h_rt_alloc");
        a.xor_(R8, R8);
        a.strh(R8, Mem::at(RAX, 0));
        epilogue();
        a.bind(lFail);
        a.xor_(RAX, RAX);
        epilogue();
    }

    // ------------------------------------------------------------------
    // h_rt_win_wide_to_hstr(RDI=wide ptr, RSI=wlen code units) -> H String.
    // ------------------------------------------------------------------
    {
        const int S_W = -8, S_WLEN = -16, S_BYTES = -24, S_BASE = -32;
        std::string lEmpty = a.newLabel("w2u_empty");
        a.bind("h_rt_win_wide_to_hstr");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x80);
        a.mov(Mem::at(RBP, S_W), RDI);
        a.mov(Mem::at(RBP, S_WLEN), RSI);
        a.test(RSI, RSI);
        a.jcc(E, lEmpty);
        a.movImm(RAX, 0x7FFFFFFF);
        a.cmp(RSI, RAX);
        a.jcc(A, lEmpty);
        // WideCharToMultiByte(CP_UTF8, 0, w, wlen, NULL, 0, NULL, NULL)
        a.mov32Imm(RCX, 65001);
        a.xor_(RDX, RDX);
        a.mov(R8, Mem::at(RBP, S_W));
        a.mov(R9, Mem::at(RBP, S_WLEN));
        a.xor_(RAX, RAX);
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.mov(Mem::at(RSP, 0x28), RAX);
        a.mov(Mem::at(RSP, 0x30), RAX);
        a.mov(Mem::at(RSP, 0x38), RAX);
        a.call("__imp_WideCharToMultiByte");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lEmpty);
        a.mov(Mem::at(RBP, S_BYTES), RAX);
        a.mov(RDI, RAX);
        a.addImm(RDI, 8);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_BASE), RAX);
        a.mov(RCX, Mem::at(RBP, S_BYTES));
        a.mov(Mem::at(RAX, 0), RCX);
        // WideCharToMultiByte(..., dst=base+8, bytes, NULL, NULL)
        a.mov32Imm(RCX, 65001);
        a.xor_(RDX, RDX);
        a.mov(R8, Mem::at(RBP, S_W));
        a.mov(R9, Mem::at(RBP, S_WLEN));
        a.mov(RAX, Mem::at(RBP, S_BASE));
        a.addImm(RAX, 8);
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.mov(RAX, Mem::at(RBP, S_BYTES));
        a.mov(Mem::at(RSP, 0x28), RAX);
        a.xor_(RAX, RAX);
        a.mov(Mem::at(RSP, 0x30), RAX);
        a.mov(Mem::at(RSP, 0x38), RAX);
        a.call("__imp_WideCharToMultiByte");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lEmpty);
        a.mov(RAX, Mem::at(RBP, S_BASE));
        a.addImm(RAX, 8);
        epilogue();
        a.bind(lEmpty);
        a.movImm(RDI, 8);
        a.call("h_rt_alloc");
        a.xor_(R8, R8);
        a.mov(Mem::at(RAX, 0), R8);
        a.addImm(RAX, 8);
        epilogue();
    }

}

// Command-line quoting + lazy argv capture (h_rt_win_init_args).
void emitX64WinArgsRuntime(Asm& a) {
    using namespace x64;
    auto epilogue = [&]() {
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    };

    // ------------------------------------------------------------------
    // Command-line quoting helpers (MS C runtime / CommandLineToArgvW rules):
    //   h_rt_win_needs_quote(RDI=wide) -> RAX=0/1 (empty or contains
    //       space/tab/LF/VT/quote)
    //   h_rt_win_quote_len(RDI=wide) -> RAX=quoted length in code units
    //   h_rt_win_quote_copy(RDI=src, RSI=dst) -> RAX=dst after the copied
    //       units (no NUL written)
    // ------------------------------------------------------------------
    {
        std::string lLoop = a.newLabel("nq_loop");
        std::string lYes = a.newLabel("nq_yes");
        std::string lNo = a.newLabel("nq_no");
        a.bind("h_rt_win_needs_quote");
        a.mov(R8, RDI);
        a.ldrh(RAX, Mem::at(R8, 0));
        a.test(RAX, RAX);
        a.jcc(E, lYes);
        a.bind(lLoop);
        a.ldrh(RAX, Mem::at(R8, 0));
        a.test(RAX, RAX);
        a.jcc(E, lNo);
        a.cmpImm(RAX, 32);
        a.jcc(E, lYes);
        a.cmpImm(RAX, 9);
        a.jcc(E, lYes);
        a.cmpImm(RAX, 10);
        a.jcc(E, lYes);
        a.cmpImm(RAX, 11);
        a.jcc(E, lYes);
        a.cmpImm(RAX, 34);
        a.jcc(E, lYes);
        a.addImm(R8, 2);
        a.jmp(lLoop);
        a.bind(lYes);
        a.movImm(RAX, 1);
        a.ret();
        a.bind(lNo);
        a.xor_(RAX, RAX);
        a.ret();
    }
    {
        std::string lLoop1 = a.newLabel("ql_loop1");
        std::string lEmpty = a.newLabel("ql_empty");
        std::string lDone1 = a.newLabel("ql_done1");
        std::string lNeed1 = a.newLabel("ql_need1");
        std::string lNext1 = a.newLabel("ql_next1");
        std::string lQuoted = a.newLabel("ql_quoted");
        std::string lLoop2 = a.newLabel("ql_loop2");
        std::string lEnd2 = a.newLabel("ql_end2");
        std::string lIsBs = a.newLabel("ql_isbs");
        std::string lIsQt = a.newLabel("ql_isqt");
        std::string lNext2 = a.newLabel("ql_next2");
        a.bind("h_rt_win_quote_len");
        a.mov(R10, RDI);
        a.xor_(R8, R8);  // plain length
        a.xor_(R9, R9);  // needs-quote flag
        a.ldrh(RAX, Mem::at(R10, 0));
        a.test(RAX, RAX);
        a.jcc(E, lEmpty);
        a.bind(lLoop1);
        a.ldrh(RAX, Mem::at(R10, 0));
        a.test(RAX, RAX);
        a.jcc(E, lDone1);
        a.inc(R8);
        a.cmpImm(RAX, 32);
        a.jcc(E, lNeed1);
        a.cmpImm(RAX, 9);
        a.jcc(E, lNeed1);
        a.cmpImm(RAX, 10);
        a.jcc(E, lNeed1);
        a.cmpImm(RAX, 11);
        a.jcc(E, lNeed1);
        a.cmpImm(RAX, 34);
        a.jcc(E, lNeed1);
        a.jmp(lNext1);
        a.bind(lNeed1);
        a.movImm(R9, 1);
        a.bind(lNext1);
        a.addImm(R10, 2);
        a.jmp(lLoop1);
        a.bind(lEmpty);
        a.movImm(R9, 1);
        a.bind(lDone1);
        a.test(R9, R9);
        a.jcc(NE, lQuoted);
        a.mov(RAX, R8);
        a.ret();
        a.bind(lQuoted);
        a.movImm(RAX, 2);
        a.xor_(R11, R11);  // backslash run
        a.mov(R10, RDI);
        a.bind(lLoop2);
        a.ldrh(R9, Mem::at(R10, 0));
        a.test(R9, R9);
        a.jcc(E, lEnd2);
        a.cmpImm(R9, 92);
        a.jcc(E, lIsBs);
        a.cmpImm(R9, 34);
        a.jcc(E, lIsQt);
        a.inc(RAX);
        a.xor_(R11, R11);
        a.jmp(lNext2);
        a.bind(lIsBs);
        a.inc(RAX);
        a.inc(R11);
        a.jmp(lNext2);
        a.bind(lIsQt);
        // The backslash run was already emitted eagerly (and counted one per
        // backslash), so before the quote only n+1 extra backslashes + the
        // quote itself are needed to reach 2n+1 backslashes + quote.
        a.add(RAX, R11);
        a.addImm(RAX, 2);
        a.xor_(R11, R11);
        a.bind(lNext2);
        a.addImm(R10, 2);
        a.jmp(lLoop2);
        a.bind(lEnd2);
        // Trailing backslashes double: n were counted eagerly, add n more
        // before the closing quote (already included in the initial 2).
        a.add(RAX, R11);
        a.ret();
    }
    {
        std::string lLoop1 = a.newLabel("qc_loop1");
        std::string lNeed = a.newLabel("qc_need");
        std::string lNeed1 = a.newLabel("qc_need1");
        std::string lNext1 = a.newLabel("qc_next1");
        std::string lDone1 = a.newLabel("qc_done1");
        std::string lQuoted = a.newLabel("qc_quoted");
        std::string lPlainLoop = a.newLabel("qc_plainloop");
        std::string lRet = a.newLabel("qc_ret");
        std::string lQLoop = a.newLabel("qc_qloop");
        std::string lQBs = a.newLabel("qc_qbs");
        std::string lQQt = a.newLabel("qc_qqt");
        std::string lQQtLoop = a.newLabel("qc_qqtloop");
        std::string lQQtDone = a.newLabel("qc_qqtdone");
        std::string lQEnd = a.newLabel("qc_qend");
        std::string lQEndLoop = a.newLabel("qc_qendloop");
        std::string lQEndDone = a.newLabel("qc_qenddone");
        a.bind("h_rt_win_quote_copy");
        a.mov(R8, RDI);
        a.xor_(R9, R9);
        a.ldrh(RAX, Mem::at(R8, 0));
        a.test(RAX, RAX);
        a.jcc(E, lNeed);
        a.bind(lLoop1);
        a.ldrh(RAX, Mem::at(R8, 0));
        a.test(RAX, RAX);
        a.jcc(E, lDone1);
        a.cmpImm(RAX, 32);
        a.jcc(E, lNeed1);
        a.cmpImm(RAX, 9);
        a.jcc(E, lNeed1);
        a.cmpImm(RAX, 10);
        a.jcc(E, lNeed1);
        a.cmpImm(RAX, 11);
        a.jcc(E, lNeed1);
        a.cmpImm(RAX, 34);
        a.jcc(E, lNeed1);
        a.jmp(lNext1);
        a.bind(lNeed1);
        a.movImm(R9, 1);
        a.bind(lNext1);
        a.addImm(R8, 2);
        a.jmp(lLoop1);
        a.bind(lNeed);
        a.movImm(R9, 1);
        a.bind(lDone1);
        a.mov(RAX, RSI);  // dst cursor
        a.test(R9, R9);
        a.jcc(NE, lQuoted);
        a.mov(R8, RDI);
        a.bind(lPlainLoop);
        a.ldrh(R9, Mem::at(R8, 0));
        a.test(R9, R9);
        a.jcc(E, lRet);
        a.strh(R9, Mem::at(RAX, 0));
        a.addImm(R8, 2);
        a.addImm(RAX, 2);
        a.jmp(lPlainLoop);
        a.bind(lQuoted);
        a.movImm(R9, 34);
        a.strh(R9, Mem::at(RAX, 0));
        a.addImm(RAX, 2);
        a.mov(R8, RDI);
        a.xor_(R10, R10);  // backslash run
        a.bind(lQLoop);
        a.ldrh(R9, Mem::at(R8, 0));
        a.test(R9, R9);
        a.jcc(E, lQEnd);
        a.cmpImm(R9, 92);
        a.jcc(E, lQBs);
        a.cmpImm(R9, 34);
        a.jcc(E, lQQt);
        a.strh(R9, Mem::at(RAX, 0));
        a.addImm(RAX, 2);
        a.xor_(R10, R10);
        a.addImm(R8, 2);
        a.jmp(lQLoop);
        a.bind(lQBs);
        a.movImm(R9, 92);
        a.strh(R9, Mem::at(RAX, 0));
        a.addImm(RAX, 2);
        a.inc(R10);
        a.addImm(R8, 2);
        a.jmp(lQLoop);
        a.bind(lQQt);
        a.mov(R11, R10);
        a.inc(R11);
        a.bind(lQQtLoop);
        a.test(R11, R11);
        a.jcc(E, lQQtDone);
        a.movImm(R9, 92);
        a.strh(R9, Mem::at(RAX, 0));
        a.addImm(RAX, 2);
        a.dec(R11);
        a.jmp(lQQtLoop);
        a.bind(lQQtDone);
        a.movImm(R9, 34);
        a.strh(R9, Mem::at(RAX, 0));
        a.addImm(RAX, 2);
        a.xor_(R10, R10);
        a.addImm(R8, 2);
        a.jmp(lQLoop);
        a.bind(lQEnd);
        a.mov(R11, R10);
        a.bind(lQEndLoop);
        a.test(R11, R11);
        a.jcc(E, lQEndDone);
        a.movImm(R9, 92);
        a.strh(R9, Mem::at(RAX, 0));
        a.addImm(RAX, 2);
        a.dec(R11);
        a.jmp(lQEndLoop);
        a.bind(lQEndDone);
        a.movImm(R9, 34);
        a.strh(R9, Mem::at(RAX, 0));
        a.addImm(RAX, 2);
        a.bind(lRet);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_win_build_cmdline(RDI=cmd String, RSI=args Array<String>)
    //   -> RAX = NUL-terminated UTF-16 command line or 0 on conversion error.
    // argv[0] is the quoted cmd; every args[i] is quoted per the MS rules.
    // ------------------------------------------------------------------
    {
        const int S_CMD = -8, S_ARGS = -16, S_N = -24, S_WPTRS = -32, S_TOTAL = -40,
                  S_BUF = -48, S_I = -56, S_DST = -64;
        std::string lFail = a.newLabel("bc_fail");
        std::string lArgLoop = a.newLabel("bc_argloop");
        std::string lArgDone = a.newLabel("bc_argdone");
        std::string lTLoop = a.newLabel("bc_tloop");
        std::string lTDone = a.newLabel("bc_tdone");
        std::string lCLoop = a.newLabel("bc_cloop");
        std::string lCDone = a.newLabel("bc_cdone");
        a.bind("h_rt_win_build_cmdline");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x80);
        a.mov(Mem::at(RBP, S_CMD), RDI);
        a.mov(Mem::at(RBP, S_ARGS), RSI);
        a.mov(R8, Mem::at(RSI, 0));
        a.mov(Mem::at(RBP, S_N), R8);
        a.mov(RDI, R8);
        a.inc(RDI);
        a.shlImm(RDI, 3);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_WPTRS), RAX);
        a.mov(RDI, Mem::at(RBP, S_CMD));
        a.call("h_rt_win_hstr_to_wide");
        a.test(RAX, RAX);
        a.jcc(E, lFail);
        a.mov(R8, Mem::at(RBP, S_WPTRS));
        a.mov(Mem::at(R8, 0), RAX);
        a.xor_(R8, R8);
        a.mov(Mem::at(RBP, S_I), R8);
        a.bind(lArgLoop);
        a.mov(R8, Mem::at(RBP, S_I));
        a.mov(R9, Mem::at(RBP, S_N));
        a.cmp(R8, R9);
        a.jcc(AE, lArgDone);
        a.mov(R10, Mem::at(RBP, S_ARGS));
        a.mov(RDI, Mem::indexed(R10, R8, 8, 16));
        a.call("h_rt_win_hstr_to_wide");
        a.test(RAX, RAX);
        a.jcc(E, lFail);
        a.mov(R8, Mem::at(RBP, S_I));
        a.inc(R8);
        a.mov(Mem::at(RBP, S_I), R8);
        a.mov(R10, Mem::at(RBP, S_WPTRS));
        a.mov(Mem::indexed(R10, R8, 8, 0), RAX);
        a.jmp(lArgLoop);
        a.bind(lArgDone);
        // total = quote_len(cmd) + sum(1 + quote_len(arg)) + 1 (NUL)
        a.mov(R8, Mem::at(RBP, S_WPTRS));
        a.mov(RDI, Mem::at(R8, 0));
        a.call("h_rt_win_quote_len");
        a.mov(Mem::at(RBP, S_TOTAL), RAX);
        a.xor_(R8, R8);
        a.mov(Mem::at(RBP, S_I), R8);
        a.bind(lTLoop);
        a.mov(R8, Mem::at(RBP, S_I));
        a.mov(R9, Mem::at(RBP, S_N));
        a.cmp(R8, R9);
        a.jcc(AE, lTDone);
        a.mov(R10, Mem::at(RBP, S_WPTRS));
        a.mov(RDI, Mem::indexed(R10, R8, 8, 8));
        a.call("h_rt_win_quote_len");
        a.mov(R9, Mem::at(RBP, S_TOTAL));
        a.add(R9, RAX);
        a.addImm(R9, 1);  // separator space
        a.mov(Mem::at(RBP, S_TOTAL), R9);
        a.mov(R8, Mem::at(RBP, S_I));
        a.inc(R8);
        a.mov(Mem::at(RBP, S_I), R8);
        a.jmp(lTLoop);
        a.bind(lTDone);
        a.mov(RDI, Mem::at(RBP, S_TOTAL));
        a.inc(RDI);  // trailing NUL
        a.shlImm(RDI, 1);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_BUF), RAX);
        a.mov(Mem::at(RBP, S_DST), RAX);
        // copy quoted cmd
        a.mov(R8, Mem::at(RBP, S_WPTRS));
        a.mov(RDI, Mem::at(R8, 0));
        a.mov(RSI, Mem::at(RBP, S_DST));
        a.call("h_rt_win_quote_copy");
        a.mov(Mem::at(RBP, S_DST), RAX);
        a.xor_(R8, R8);
        a.mov(Mem::at(RBP, S_I), R8);
        a.bind(lCLoop);
        a.mov(R8, Mem::at(RBP, S_I));
        a.mov(R9, Mem::at(RBP, S_N));
        a.cmp(R8, R9);
        a.jcc(AE, lCDone);
        a.mov(RAX, Mem::at(RBP, S_DST));
        a.movImm(R11, 32);
        a.strh(R11, Mem::at(RAX, 0));
        a.addImm(RAX, 2);
        a.mov(Mem::at(RBP, S_DST), RAX);
        a.mov(R10, Mem::at(RBP, S_WPTRS));
        a.mov(RDI, Mem::indexed(R10, R8, 8, 8));
        a.mov(RSI, Mem::at(RBP, S_DST));
        a.call("h_rt_win_quote_copy");
        a.mov(Mem::at(RBP, S_DST), RAX);
        a.mov(R8, Mem::at(RBP, S_I));
        a.inc(R8);
        a.mov(Mem::at(RBP, S_I), R8);
        a.jmp(lCLoop);
        a.bind(lCDone);
        a.mov(RAX, Mem::at(RBP, S_DST));
        a.xor_(R11, R11);
        a.strh(R11, Mem::at(RAX, 0));
        a.mov(RAX, Mem::at(RBP, S_BUF));
        epilogue();
        a.bind(lFail);
        a.xor_(RAX, RAX);
        epilogue();
    }

    // ------------------------------------------------------------------
    // h_rt_win_init_args(): lazy capture of GetCommandLineW() through
    // shell32 CommandLineToArgvW, converting every argument to a UTF-8 C
    // string and publishing h_argc/h_argv for the shared h_rt_build_args.
    // ------------------------------------------------------------------
    {
        const int S_CMDLINE = -8, S_NARGS = -16, S_WARGV = -24, S_ARR = -32,
                  S_I = -40, S_WLEN = -48, S_BYTES = -56, S_STR = -64, S_WPTR = -72,
                  S_N = -80;
        std::string lDone = a.newLabel("ia_done");
        std::string lHaveArgv = a.newLabel("ia_haveargv");
        std::string lConvLoop = a.newLabel("ia_convloop");
        std::string lConvDone = a.newLabel("ia_convdone");
        std::string lScan = a.newLabel("ia_scan");
        std::string lScanDone = a.newLabel("ia_scandon");
        std::string lNonEmpty = a.newLabel("ia_nonempty");
        std::string lConvOk = a.newLabel("ia_convok");
        std::string lConvFail = a.newLabel("ia_convfail");
        std::string lStorePtr = a.newLabel("ia_storeptr");
        std::string lZeroArgs = a.newLabel("ia_zeroargs");
        a.bind("h_rt_win_init_args");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0xC0);
        a.movSymbol(RAX, "h_win_args_ready");
        a.test(RAX, RAX);
        a.jcc(NE, lDone);
        // GetCommandLineW() -> LPWSTR
        a.call("__imp_GetCommandLineW");
        a.mov(Mem::at(RBP, S_CMDLINE), RAX);
        // CommandLineToArgvW(cmdline, &nargs) -> LPWSTR* (LocalAlloc)
        a.mov(RCX, RAX);
        a.lea(RDX, Mem::at(RBP, S_NARGS));
        a.call("__imp_CommandLineToArgvW");
        a.mov(Mem::at(RBP, S_WARGV), RAX);
        a.test(RAX, RAX);
        a.jcc(NE, lHaveArgv);
        a.xor_(R8, R8);
        a.movSymbolStore("h_argc", R8);
        a.movSymbolStore("h_argv", R8);
        a.movImm(R8, 1);
        a.movSymbolStore("h_win_args_ready", R8);
        a.jmp(lDone);
        a.bind(lHaveArgv);
        a.mov32(R8, Mem::at(RBP, S_NARGS));
        a.mov(Mem::at(RBP, S_N), R8);
        a.mov(RDI, R8);
        a.inc(RDI);
        a.shlImm(RDI, 3);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_ARR), RAX);
        a.mov(R9, Mem::at(RBP, S_ARR));
        a.mov(R8, Mem::at(RBP, S_N));
        a.xor_(R10, R10);
        a.mov(Mem::indexed(R9, R8, 8, 0), R10);
        a.xor_(R8, R8);
        a.mov(Mem::at(RBP, S_I), R8);
        a.bind(lConvLoop);
        a.mov(R8, Mem::at(RBP, S_I));
        a.mov(R9, Mem::at(RBP, S_N));
        a.cmp(R8, R9);
        a.jcc(AE, lConvDone);
        a.mov(R10, Mem::at(RBP, S_WARGV));
        a.mov(R11, Mem::indexed(R10, R8, 8, 0));
        a.mov(Mem::at(RBP, S_WPTR), R11);
        // wlen = lstrlenW-like scan
        a.xor_(RAX, RAX);
        a.bind(lScan);
        a.ldrh(R9, Mem::indexed(R11, RAX, 2, 0));
        a.test(R9, R9);
        a.jcc(E, lScanDone);
        a.inc(RAX);
        a.jmp(lScan);
        a.bind(lScanDone);
        a.mov(Mem::at(RBP, S_WLEN), RAX);
        a.test(RAX, RAX);
        a.jcc(NE, lNonEmpty);
        // empty argument -> one-byte buffer holding NUL
        a.movImm(RDI, 1);
        a.call("h_rt_alloc");
        a.xor_(R9, R9);
        a.strb(R9, Mem::at(RAX, 0));
        a.jmp(lStorePtr);
        a.bind(lNonEmpty);
        // WideCharToMultiByte(CP_UTF8, 0, wptr, wlen, NULL, 0, NULL, NULL)
        a.mov32Imm(RCX, 65001);
        a.xor_(RDX, RDX);
        a.mov(R8, Mem::at(RBP, S_WPTR));
        a.mov(R9, Mem::at(RBP, S_WLEN));
        a.xor_(RAX, RAX);
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.mov(Mem::at(RSP, 0x28), RAX);
        a.mov(Mem::at(RSP, 0x30), RAX);
        a.mov(Mem::at(RSP, 0x38), RAX);
        a.call("__imp_WideCharToMultiByte");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(NE, lConvOk);
        a.movImm(RDI, 1);
        a.call("h_rt_alloc");
        a.xor_(R9, R9);
        a.strb(R9, Mem::at(RAX, 0));
        a.jmp(lStorePtr);
        a.bind(lConvOk);
        a.mov(Mem::at(RBP, S_BYTES), RAX);
        a.mov(RDI, RAX);
        a.inc(RDI);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_STR), RAX);
        a.mov32Imm(RCX, 65001);
        a.xor_(RDX, RDX);
        a.mov(R8, Mem::at(RBP, S_WPTR));
        a.mov(R9, Mem::at(RBP, S_WLEN));
        a.mov(RAX, Mem::at(RBP, S_STR));
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.mov(RAX, Mem::at(RBP, S_BYTES));
        a.mov(Mem::at(RSP, 0x28), RAX);
        a.xor_(RAX, RAX);
        a.mov(Mem::at(RSP, 0x30), RAX);
        a.mov(Mem::at(RSP, 0x38), RAX);
        a.call("__imp_WideCharToMultiByte");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lConvFail);
        a.mov(RAX, Mem::at(RBP, S_STR));
        a.mov(R9, Mem::at(RBP, S_BYTES));
        a.xor_(R10, R10);
        a.strb(R10, Mem::indexed(RAX, R9, 1, 0));
        a.jmp(lStorePtr);
        a.bind(lConvFail);
        a.movImm(RDI, 1);
        a.call("h_rt_alloc");
        a.xor_(R9, R9);
        a.strb(R9, Mem::at(RAX, 0));
        a.bind(lStorePtr);
        a.mov(R8, Mem::at(RBP, S_I));
        a.mov(R9, Mem::at(RBP, S_ARR));
        a.mov(Mem::indexed(R9, R8, 8, 0), RAX);
        a.mov(R8, Mem::at(RBP, S_I));
        a.inc(R8);
        a.mov(Mem::at(RBP, S_I), R8);
        a.jmp(lConvLoop);
        a.bind(lConvDone);
        a.mov(RCX, Mem::at(RBP, S_WARGV));
        a.call("__imp_LocalFree");
        a.mov(R8, Mem::at(RBP, S_N));
        a.movSymbolStore("h_argc", R8);
        a.mov(R8, Mem::at(RBP, S_ARR));
        a.movSymbolStore("h_argv", R8);
        a.movImm(R8, 1);
        a.movSymbolStore("h_win_args_ready", R8);
        a.bind(lDone);
        epilogue();
    }

    // Defensive fallback for a NULL h_argv: the shared h_rt_build_args loop
    // is skipped when argc == 0.

}

// env / read_line / read_file / write_file.
void emitX64WinFileEnvRuntime(Asm& a, const X64WinIoData& d) {
    using namespace x64;
    auto epilogue = [&]() {
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    };
    auto hstr = [&](int reg, const std::string& header) {
        a.movAbs(reg, header);
        a.addImm(reg, 8);
    };

    // ------------------------------------------------------------------
    // h_rt_env(RDI=name String) -> RAX = Option<String> (Some / None when
    // the variable does not exist; empty values yield Some("")).
    // ------------------------------------------------------------------
    {
        const int S_NAME = -8, S_WNAME = -16, S_NEED = -24, S_WBUF = -32;
        std::string lNone = a.newLabel("env_none");
        std::string lGot = a.newLabel("env_got");
        a.bind("h_rt_env");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x60);
        a.mov(Mem::at(RBP, S_NAME), RDI);
        a.call("h_rt_win_hstr_to_wide");
        a.test(RAX, RAX);
        a.jcc(E, lNone);
        a.mov(Mem::at(RBP, S_WNAME), RAX);
        // GetEnvironmentVariableW(wideName, NULL, 0) -> required size (incl. NUL)
        a.mov(RCX, RAX);
        a.xor_(RDX, RDX);
        a.xor_(R8, R8);
        a.call("__imp_GetEnvironmentVariableW");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lNone);
        a.mov(Mem::at(RBP, S_NEED), RAX);
        a.mov(RDI, RAX);
        a.shlImm(RDI, 1);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_WBUF), RAX);
        a.mov(RCX, Mem::at(RBP, S_WNAME));
        a.mov(RDX, Mem::at(RBP, S_WBUF));
        a.mov(R8, Mem::at(RBP, S_NEED));
        a.call("__imp_GetEnvironmentVariableW");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(NE, lGot);
        a.mov(R8, Mem::at(RBP, S_NEED));
        a.cmpImm(R8, 1);
        a.jcc(NE, lNone);
        a.bind(lGot);
        a.mov(RDI, Mem::at(RBP, S_WBUF));
        a.mov(RSI, RAX);
        a.call("h_rt_win_wide_to_hstr");
        a.mov(RSI, RAX);
        a.xor_(RDI, RDI);
        a.call("h_rt_io_make_block");
        epilogue();
        a.bind(lNone);
        a.movImm(RDI, 1);
        a.xor_(RSI, RSI);
        a.call("h_rt_io_make_block");
        epilogue();
    }

    // ------------------------------------------------------------------
    // h_rt_read_line() -> RAX = Option<String>.  Reads one byte at a time
    // from GetStdHandle(STD_INPUT_HANDLE) with ReadFile: returns the line
    // without the trailing '\n' (CR, if present, is kept like on Linux),
    // Some(partial) at EOF with pending bytes and None at EOF without bytes.
    // ------------------------------------------------------------------
    {
        const int S_H = -8, S_BUF = -16, S_CAP = -24, S_LEN = -32, S_BYTE = -40,
                  S_NREAD = -48;
        std::string lNone = a.newLabel("rl_none");
        std::string lLoop = a.newLabel("rl_loop");
        std::string lEof = a.newLabel("rl_eof");
        std::string lSome = a.newLabel("rl_some");
        std::string lSpace = a.newLabel("rl_space");
        a.bind("h_rt_read_line");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x80);
        a.mov32Imm(RCX, 0xFFFFFFF6u);  // STD_INPUT_HANDLE = -10
        a.call("__imp_GetStdHandle");
        a.cmpImm(RAX, -1);
        a.jcc(E, lNone);
        a.test(RAX, RAX);
        a.jcc(E, lNone);
        a.mov(Mem::at(RBP, S_H), RAX);
        a.movImm(RDI, 64);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_BUF), RAX);
        a.movImm(R8, 64);
        a.mov(Mem::at(RBP, S_CAP), R8);
        a.xor_(R8, R8);
        a.mov(Mem::at(RBP, S_LEN), R8);
        a.bind(lLoop);
        a.mov(RCX, Mem::at(RBP, S_H));
        a.lea(RDX, Mem::at(RBP, S_BYTE));
        a.movImm(R8, 1);
        a.lea(R9, Mem::at(RBP, S_NREAD));
        a.xor_(RAX, RAX);
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.call("__imp_ReadFile");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lNone);
        a.mov32(RAX, Mem::at(RBP, S_NREAD));
        a.test(RAX, RAX);
        a.jcc(E, lEof);
        a.ldrb(R8, Mem::at(RBP, S_BYTE));
        a.cmpImm(R8, 10);
        a.jcc(E, lSome);
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.mov(R10, Mem::at(RBP, S_CAP));
        a.cmp(R9, R10);
        a.jcc(B, lSpace);
        a.mov(R10, Mem::at(RBP, S_CAP));
        a.shlImm(R10, 1);
        a.mov(Mem::at(RBP, S_CAP), R10);
        a.mov(RDI, Mem::at(RBP, S_BUF));
        a.mov(RSI, R10);
        a.call("h_rt_realloc");
        a.mov(Mem::at(RBP, S_BUF), RAX);
        a.ldrb(R8, Mem::at(RBP, S_BYTE));
        a.bind(lSpace);
        a.mov(R9, Mem::at(RBP, S_BUF));
        a.mov(R10, Mem::at(RBP, S_LEN));
        a.strb(R8, Mem::indexed(R9, R10, 1, 0));
        a.inc(R10);
        a.mov(Mem::at(RBP, S_LEN), R10);
        a.jmp(lLoop);
        a.bind(lEof);
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.test(R9, R9);
        a.jcc(E, lNone);
        a.bind(lSome);
        a.mov(RDI, Mem::at(RBP, S_BUF));
        a.mov(RSI, Mem::at(RBP, S_LEN));
        a.call("h_rt_str_from_buf");
        a.mov(RSI, RAX);
        a.xor_(RDI, RDI);
        a.call("h_rt_io_make_block");
        epilogue();
        a.bind(lNone);
        a.movImm(RDI, 1);
        a.xor_(RSI, RSI);
        a.call("h_rt_io_make_block");
        epilogue();
    }

    // ------------------------------------------------------------------
    // h_rt_read_file(RDI=path String) -> RAX = Result<String,String>.
    // CreateFileW (UTF-8 path converted to UTF-16) + ReadFile loop.  A
    // directory reads as Ok("") like the Linux runtime (read -> EISDIR),
    // detected with GetFileAttributesW.  Error texts match Linux:
    //   "cannot open file: <path>" / "failed to read file: <path>".
    // ------------------------------------------------------------------
    {
        const int S_PATH = -8, S_WPATH = -16, S_H = -24, S_BUF = -32, S_LEN = -40,
                  S_CAP = -48, S_READ = -56;
        std::string lOpenFail = a.newLabel("rf_openfail");
        std::string lDir = a.newLabel("rf_dir");
        std::string lNotDir = a.newLabel("rf_notdir");
        std::string lLoop = a.newLabel("rf_loop");
        std::string lSpace = a.newLabel("rf_space");
        std::string lOk = a.newLabel("rf_ok");
        std::string lFail = a.newLabel("rf_fail");
        a.bind("h_rt_read_file");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x80);
        a.mov(Mem::at(RBP, S_PATH), RDI);
        a.call("h_rt_win_hstr_to_wide");
        a.test(RAX, RAX);
        a.jcc(E, lOpenFail);
        a.mov(Mem::at(RBP, S_WPATH), RAX);
        a.mov(RCX, RAX);
        a.call("__imp_GetFileAttributesW");
        a.mov32(RAX, RAX);
        a.movImm(R8, 0xFFFFFFFFu);
        a.cmp(RAX, R8);
        a.jcc(E, lOpenFail);
        a.testImm(RAX, 0x10);  // FILE_ATTRIBUTE_DIRECTORY
        a.jcc(NE, lDir);
        // CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ|WRITE|DELETE,
        //             NULL, OPEN_EXISTING=3, FILE_ATTRIBUTE_NORMAL=0x80, NULL)
        a.mov(RCX, Mem::at(RBP, S_WPATH));
        a.movImm(RDX, 0x80000000u);
        a.movImm(R8, 7);
        a.xor_(R9, R9);
        a.movImm(RAX, 3);
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.movImm(RAX, 0x80);
        a.mov(Mem::at(RSP, 0x28), RAX);
        a.xor_(RAX, RAX);
        a.mov(Mem::at(RSP, 0x30), RAX);
        a.call("__imp_CreateFileW");
        a.cmpImm(RAX, -1);
        a.jcc(E, lOpenFail);
        a.test(RAX, RAX);
        a.jcc(E, lOpenFail);
        a.mov(Mem::at(RBP, S_H), RAX);
        a.movImm(RDI, 4096);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_BUF), RAX);
        a.xor_(R8, R8);
        a.mov(Mem::at(RBP, S_LEN), R8);
        a.movImm(R8, 4096);
        a.mov(Mem::at(RBP, S_CAP), R8);
        a.bind(lLoop);
        a.mov(R8, Mem::at(RBP, S_LEN));
        a.mov(R9, Mem::at(RBP, S_CAP));
        a.cmp(R8, R9);
        a.jcc(B, lSpace);
        a.mov(R9, Mem::at(RBP, S_CAP));
        a.shlImm(R9, 1);
        a.mov(Mem::at(RBP, S_CAP), R9);
        a.mov(RDI, Mem::at(RBP, S_BUF));
        a.mov(RSI, R9);
        a.call("h_rt_realloc");
        a.mov(Mem::at(RBP, S_BUF), RAX);
        a.bind(lSpace);
        a.mov(RCX, Mem::at(RBP, S_H));
        a.mov(RDX, Mem::at(RBP, S_BUF));
        a.mov(R8, Mem::at(RBP, S_LEN));
        a.add(RDX, R8);
        a.mov(R8, Mem::at(RBP, S_CAP));
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.sub(R8, R9);
        a.lea(R9, Mem::at(RBP, S_READ));
        a.xor_(RAX, RAX);
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.call("__imp_ReadFile");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lFail);
        a.mov32(RAX, Mem::at(RBP, S_READ));
        a.test(RAX, RAX);
        a.jcc(E, lOk);
        a.mov(R8, Mem::at(RBP, S_LEN));
        a.add(R8, RAX);
        a.mov(Mem::at(RBP, S_LEN), R8);
        a.jmp(lLoop);
        a.bind(lOk);
        a.mov(RCX, Mem::at(RBP, S_H));
        a.call("__imp_CloseHandle");
        a.mov(RDI, Mem::at(RBP, S_BUF));
        a.mov(RSI, Mem::at(RBP, S_LEN));
        a.call("h_rt_str_from_buf");
        a.mov(RSI, RAX);
        a.xor_(RDI, RDI);
        a.call("h_rt_io_make_block");
        epilogue();
        a.bind(lFail);
        a.mov(RCX, Mem::at(RBP, S_H));
        a.call("__imp_CloseHandle");
        hstr(RDI, d.sReadFail);
        a.mov(RSI, Mem::at(RBP, S_PATH));
        a.call("h_rt_io_make_err2");
        epilogue();
        a.bind(lDir);
        a.xor_(RDI, RDI);
        a.xor_(RSI, RSI);
        a.call("h_rt_str_from_buf");
        a.mov(RSI, RAX);
        a.xor_(RDI, RDI);
        a.call("h_rt_io_make_block");
        epilogue();
        a.bind(lOpenFail);
        hstr(RDI, d.sReadOpen);
        a.mov(RSI, Mem::at(RBP, S_PATH));
        a.call("h_rt_io_make_err2");
        epilogue();
    }

    // ------------------------------------------------------------------
    // h_rt_write_file(RDI=path String, RSI=content String) -> Result<Unit,String>.
    // CreateFileW(CREATE_ALWAYS) + WriteFile loop + CloseHandle.  Error texts
    // match Linux: "cannot open file for writing: <path>" / "failed to write
    // file: <path>".
    // ------------------------------------------------------------------
    {
        const int S_PATH = -8, S_CONTENT = -16, S_WPATH = -24, S_H = -32,
                  S_CLEN = -40, S_WRITTEN = -48, S_NOW = -56;
        std::string lOpenFail = a.newLabel("wf_openfail");
        std::string lLoop = a.newLabel("wf_loop");
        std::string lDone = a.newLabel("wf_done");
        std::string lFail = a.newLabel("wf_fail");
        std::string lFail2 = a.newLabel("wf_fail2");
        a.bind("h_rt_write_file");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x80);
        a.mov(Mem::at(RBP, S_PATH), RDI);
        a.mov(Mem::at(RBP, S_CONTENT), RSI);
        a.call("h_rt_win_hstr_to_wide");
        a.test(RAX, RAX);
        a.jcc(E, lOpenFail);
        a.mov(Mem::at(RBP, S_WPATH), RAX);
        // CreateFileW(wpath, GENERIC_WRITE, FILE_SHARE_READ|WRITE|DELETE,
        //             NULL, CREATE_ALWAYS=2, FILE_ATTRIBUTE_NORMAL=0x80, NULL)
        a.mov(RCX, Mem::at(RBP, S_WPATH));
        a.movImm(RDX, 0x40000000u);
        a.movImm(R8, 7);
        a.xor_(R9, R9);
        a.movImm(RAX, 2);
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.movImm(RAX, 0x80);
        a.mov(Mem::at(RSP, 0x28), RAX);
        a.xor_(RAX, RAX);
        a.mov(Mem::at(RSP, 0x30), RAX);
        a.call("__imp_CreateFileW");
        a.cmpImm(RAX, -1);
        a.jcc(E, lOpenFail);
        a.test(RAX, RAX);
        a.jcc(E, lOpenFail);
        a.mov(Mem::at(RBP, S_H), RAX);
        a.mov(R8, Mem::at(RBP, S_CONTENT));
        a.mov(R8, Mem::at(R8, -8));
        a.mov(Mem::at(RBP, S_CLEN), R8);
        a.xor_(R8, R8);
        a.mov(Mem::at(RBP, S_WRITTEN), R8);
        a.bind(lLoop);
        a.mov(R8, Mem::at(RBP, S_WRITTEN));
        a.mov(R9, Mem::at(RBP, S_CLEN));
        a.cmp(R8, R9);
        a.jcc(AE, lDone);
        a.mov(RCX, Mem::at(RBP, S_H));
        a.mov(RDX, Mem::at(RBP, S_CONTENT));
        a.add(RDX, R8);
        a.mov(R8, Mem::at(RBP, S_CLEN));
        a.mov(R9, Mem::at(RBP, S_WRITTEN));
        a.sub(R8, R9);
        a.lea(R9, Mem::at(RBP, S_NOW));
        a.xor_(RAX, RAX);
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.call("__imp_WriteFile");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lFail);
        a.mov32(RAX, Mem::at(RBP, S_NOW));
        a.test(RAX, RAX);
        a.jcc(LE, lFail);
        a.mov(R8, Mem::at(RBP, S_WRITTEN));
        a.add(R8, RAX);
        a.mov(Mem::at(RBP, S_WRITTEN), R8);
        a.jmp(lLoop);
        a.bind(lDone);
        a.mov(RCX, Mem::at(RBP, S_H));
        a.call("__imp_CloseHandle");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lFail2);
        a.xor_(RDI, RDI);
        a.xor_(RSI, RSI);
        a.call("h_rt_io_make_block");
        epilogue();
        a.bind(lFail);
        a.mov(RCX, Mem::at(RBP, S_H));
        a.call("__imp_CloseHandle");
        a.bind(lFail2);
        hstr(RDI, d.sWriteFail);
        a.mov(RSI, Mem::at(RBP, S_PATH));
        a.call("h_rt_io_make_err2");
        epilogue();
        a.bind(lOpenFail);
        hstr(RDI, d.sWriteOpen);
        a.mov(RSI, Mem::at(RBP, S_PATH));
        a.call("h_rt_io_make_err2");
        epilogue();
    }

}

// now_ms / monotonic_ms / clock / sleep_ms.
void emitX64WinTimeRuntime(Asm& a) {
    using namespace x64;
    auto epilogue = [&]() {
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    };

    // ------------------------------------------------------------------
    // Clocks.
    //   h_rt_now_ms() -> Unix epoch milliseconds via GetSystemTimeAsFileTime
    //       (100 ns ticks since 1601-01-01 UTC, minus the 1970 epoch offset,
    //       divided by 10000).
    //   h_rt_monotonic_ms() -> QueryPerformanceCounter/Frequency milliseconds
    //       since boot (frequency cached in h_win_qpf).
    //   h_rt_clock() -> Float bits: monotonic seconds since the first call
    //       (same lazy epoch and 1e9 divisor as the Linux runtime).
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_now_ms");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x30);
        a.lea(RCX, Mem::at(RBP, -8));
        a.call("__imp_GetSystemTimeAsFileTime");
        a.mov(RAX, Mem::at(RBP, -8));
        a.movImm(R8, 116444736000000000ULL);  // 1970-01-01 in FILETIME ticks
        a.sub(RAX, R8);
        a.xor_(RDX, RDX);
        a.movImm(R10, 10000);
        a.div(R10);
        epilogue();
    }
    {
        const int S_QPC = -8, S_FREQ = -16;
        std::string lHaveFreq = a.newLabel("mm_havefreq");
        std::string lGotFreq = a.newLabel("mm_gotfreq");
        std::string lZero = a.newLabel("mm_zero");
        a.bind("h_rt_monotonic_ms");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x40);
        a.movSymbol(RAX, "h_win_qpf");
        a.test(RAX, RAX);
        a.jcc(NE, lHaveFreq);
        a.lea(RCX, Mem::at(RBP, S_FREQ));
        a.call("__imp_QueryPerformanceFrequency");
        a.mov(RAX, Mem::at(RBP, S_FREQ));
        a.movSymbolStore("h_win_qpf", RAX);
        a.jmp(lGotFreq);
        a.bind(lHaveFreq);
        a.mov(Mem::at(RBP, S_FREQ), RAX);
        a.bind(lGotFreq);
        a.lea(RCX, Mem::at(RBP, S_QPC));
        a.call("__imp_QueryPerformanceCounter");
        a.mov(RAX, Mem::at(RBP, S_QPC));
        a.mov(R10, Mem::at(RBP, S_FREQ));
        a.test(R10, R10);
        a.jcc(E, lZero);
        a.xor_(RDX, RDX);
        a.div(R10);  // RAX = whole seconds, RDX = remainder ticks
        a.imulImm(RAX, 1000);
        a.mov(R11, RAX);
        a.mov(RAX, RDX);
        a.imulImm(RAX, 1000);
        a.xor_(RDX, RDX);
        a.div(R10);
        a.add(RAX, R11);
        epilogue();
        a.bind(lZero);
        a.xor_(RAX, RAX);
        epilogue();
    }
    {
        const int S_QPC = -8, S_FREQ = -16;
        std::string lHaveFreq = a.newLabel("clk_havefreq");
        std::string lGotFreq = a.newLabel("clk_gotfreq");
        std::string lZero = a.newLabel("clk_zero");
        std::string lHaveNs = a.newLabel("clk_havens");
        std::string lHaveStart = a.newLabel("clk_havestart");
        a.bind("h_rt_clock");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x60);
        a.movSymbol(RAX, "h_win_qpf");
        a.test(RAX, RAX);
        a.jcc(NE, lHaveFreq);
        a.lea(RCX, Mem::at(RBP, S_FREQ));
        a.call("__imp_QueryPerformanceFrequency");
        a.mov(RAX, Mem::at(RBP, S_FREQ));
        a.movSymbolStore("h_win_qpf", RAX);
        a.jmp(lGotFreq);
        a.bind(lHaveFreq);
        a.mov(Mem::at(RBP, S_FREQ), RAX);
        a.bind(lGotFreq);
        a.lea(RCX, Mem::at(RBP, S_QPC));
        a.call("__imp_QueryPerformanceCounter");
        a.mov(RAX, Mem::at(RBP, S_QPC));
        a.mov(R10, Mem::at(RBP, S_FREQ));
        a.test(R10, R10);
        a.jcc(E, lZero);
        a.xor_(RDX, RDX);
        a.div(R10);  // RAX = whole seconds, RDX = remainder ticks
        a.mov(R8, RAX);
        a.mov(R9, RDX);
        a.movImm(R11, 1000000000u);
        a.imul(R8, R11);  // seconds * 1e9
        a.mov(RAX, R9);
        a.imul(RAX, R11);  // remainder * 1e9 (fits: QPF is ~1e7)
        a.xor_(RDX, RDX);
        a.div(R10);
        a.add(RAX, R8);
        a.jmp(lHaveNs);
        a.bind(lZero);
        a.xor_(RAX, RAX);
        a.bind(lHaveNs);
        a.mov(R9, RAX);
        a.movSymbol(R8, "h_win_clock_start_ns");
        a.test(R8, R8);
        a.jcc(NE, lHaveStart);
        a.movSymbolStore("h_win_clock_start_ns", R9);
        a.mov(R8, R9);
        a.bind(lHaveStart);
        a.sub(R9, R8);
        a.cvtsi2sd(XMM0, R9);
        a.movImm(R11, 0x41CDCD6500000000ULL);  // 1e9 as a double
        a.movqToXmm(XMM1, R11);
        a.divsd(XMM0, XMM1);
        a.movqFromXmm(RAX, XMM0);
        epilogue();
    }

    // ------------------------------------------------------------------
    // h_rt_sleep_ms(RDI=ms) -> RAX=0.  ms <= 0 returns immediately; the
    // low 32 bits are passed to Sleep (DWORD).
    // ------------------------------------------------------------------
    {
        std::string lZero = a.newLabel("sl_zero");
        a.bind("h_rt_sleep_ms");
        a.test(RDI, RDI);
        a.jcc(LE, lZero);
        a.subImm(RSP, 0x28);
        a.mov32(RCX, RDI);
        a.call("__imp_Sleep");
        a.addImm(RSP, 0x28);
        a.bind(lZero);
        a.xor_(RAX, RAX);
        a.ret();
    }

}

// exec(): inheritable-std-handle duplication + CreateProcessW capture.
void emitX64WinExecRuntime(Asm& a, const X64WinIoData& d) {
    using namespace x64;
    auto epilogue = [&]() {
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    };
    auto hstr = [&](int reg, const std::string& header) {
        a.movAbs(reg, header);
        a.addImm(reg, 8);
    };

    // ------------------------------------------------------------------
    // h_rt_win_dup_inherit(RDI=handle) -> RAX = inheritable duplicate or 0.
    // Used by exec() so child stdin/stderr survive even when the parent's
    // standard handles are not inheritable.
    // ------------------------------------------------------------------
    {
        const int S_DUP = -8;
        std::string lRet0 = a.newLabel("di_ret0");
        a.bind("h_rt_win_dup_inherit");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x40);
        a.cmpImm(RDI, -1);
        a.jcc(E, lRet0);
        a.test(RDI, RDI);
        a.jcc(E, lRet0);
        a.call("__imp_GetCurrentProcess");
        a.mov(RCX, RAX);
        a.mov(RDX, RDI);
        a.mov(R8, RAX);
        a.lea(R9, Mem::at(RBP, S_DUP));
        a.xor_(R10, R10);
        a.mov(Mem::at(RSP, 0x20), R10);  // dwDesiredAccess = 0
        a.movImm(R10, 1);
        a.mov(Mem::at(RSP, 0x28), R10);  // bInheritHandle = TRUE
        a.movImm(R10, 2);
        a.mov(Mem::at(RSP, 0x30), R10);  // DUPLICATE_SAME_ACCESS
        a.call("__imp_DuplicateHandle");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lRet0);
        a.mov(RAX, Mem::at(RBP, S_DUP));
        epilogue();
        a.bind(lRet0);
        a.xor_(RAX, RAX);
        epilogue();
    }

    // ------------------------------------------------------------------
    // h_rt_exec(RDI=cmd String, RSI=args Array<String>) -> Result<String,String>.
    // CreatePipe + CreateProcessW (inherited stdin/stderr, stdout to the pipe)
    // + ReadFile until EOF + WaitForSingleObject + GetExitCodeProcess.
    // Exit code 0 -> Ok(stdout); non-zero -> Err("command failed with exit
    // code <N>") (N is the 32-bit unsigned Windows exit code); a command that
    // cannot be started reports 127 like the Linux candidate search; pipe
    // creation failure -> Err("pipe: failed").
    // ------------------------------------------------------------------
    {
        const int S_CMD = -8, S_ARGS = -16, S_CMDLINE = -24, S_HREAD = -32,
                  S_HWRITE = -40, S_HIN = -48, S_HERR = -56, S_OUTBUF = -64,
                  S_OUTLEN = -72, S_OUTCAP = -80, S_READ = -88, S_EXIT = -96,
                  S_STARTUP = -0x100, S_PI = -0x120, S_SA = -0x140;
        std::string lFail127 = a.newLabel("ex_fail127");
        std::string lPipeFail = a.newLabel("ex_pipefail");
        std::string lCreateFail = a.newLabel("ex_createfail");
        std::string lNoIn = a.newLabel("ex_noin");
        std::string lNoErr = a.newLabel("ex_noerr");
        std::string lCFNoIn = a.newLabel("ex_cfnoin");
        std::string lCFNoErr = a.newLabel("ex_cfnoerr");
        std::string lReadLoop = a.newLabel("ex_readloop");
        std::string lReadSpace = a.newLabel("ex_readspace");
        std::string lReadDone = a.newLabel("ex_readdone");
        std::string lExitNz = a.newLabel("ex_exitnz");
        a.bind("h_rt_exec");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x1C0);
        a.mov(Mem::at(RBP, S_CMD), RDI);
        a.mov(Mem::at(RBP, S_ARGS), RSI);
        // command line (wide, quoted)
        a.call("h_rt_win_build_cmdline");
        a.test(RAX, RAX);
        a.jcc(E, lFail127);
        a.mov(Mem::at(RBP, S_CMDLINE), RAX);
        // stdout pipe with inherit flag
        a.xor_(R10, R10);
        a.mov(Mem::at(RBP, S_SA), R10);
        a.mov(Mem::at(RBP, S_SA + 8), R10);
        a.mov(Mem::at(RBP, S_SA + 16), R10);
        a.movImm(RAX, 24);
        a.mov32(Mem::at(RBP, S_SA), RAX);  // nLength = sizeof(SECURITY_ATTRIBUTES)
        a.movImm(RAX, 1);
        a.mov32(Mem::at(RBP, S_SA + 16), RAX);  // bInheritHandle = TRUE
        a.lea(RCX, Mem::at(RBP, S_HREAD));
        a.lea(RDX, Mem::at(RBP, S_HWRITE));
        a.lea(R8, Mem::at(RBP, S_SA));
        a.xor_(R9, R9);
        a.call("__imp_CreatePipe");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lPipeFail);
        // do not let the child inherit the read end
        a.mov(RCX, Mem::at(RBP, S_HREAD));
        a.movImm(RDX, 1);
        a.xor_(R8, R8);
        a.call("__imp_SetHandleInformation");
        // inheritable copies of parent stdin/stderr
        a.mov32Imm(RCX, 0xFFFFFFF6u);
        a.call("__imp_GetStdHandle");
        a.mov(RDI, RAX);
        a.call("h_rt_win_dup_inherit");
        a.mov(Mem::at(RBP, S_HIN), RAX);
        a.mov32Imm(RCX, 0xFFFFFFF4u);
        a.call("__imp_GetStdHandle");
        a.mov(RDI, RAX);
        a.call("h_rt_win_dup_inherit");
        a.mov(Mem::at(RBP, S_HERR), RAX);
        // zero STARTUPINFOW (104 bytes) and PROCESS_INFORMATION (24 bytes)
        a.movImm(R10, S_STARTUP);
        a.xor_(R9, R9);
        std::string lClear1 = a.newLabel("ex_clear1");
        std::string lClear2 = a.newLabel("ex_clear2");
        a.bind(lClear1);
        a.mov(Mem::indexed(RBP, R10, 1, 0), R9);
        a.addImm(R10, 8);
        a.cmpImm(R10, S_STARTUP + 104);
        a.jcc(L, lClear1);
        a.mov(Mem::at(RBP, S_PI), R9);
        a.mov(Mem::at(RBP, S_PI + 8), R9);
        a.mov(Mem::at(RBP, S_PI + 16), R9);
        a.movImm(RAX, 104);
        a.mov32(Mem::at(RBP, S_STARTUP), RAX);  // cb
        a.movImm(RAX, 0x100);
        a.mov32(Mem::at(RBP, S_STARTUP + 60), RAX);  // STARTF_USESTDHANDLES
        a.mov(RAX, Mem::at(RBP, S_HIN));
        a.mov(Mem::at(RBP, S_STARTUP + 80), RAX);
        a.mov(RAX, Mem::at(RBP, S_HWRITE));
        a.mov(Mem::at(RBP, S_STARTUP + 88), RAX);
        a.mov(RAX, Mem::at(RBP, S_HERR));
        a.mov(Mem::at(RBP, S_STARTUP + 96), RAX);
        // CreateProcessW(NULL, cmdline, NULL, NULL, TRUE, 0, NULL, NULL,
        //                &si, &pi)
        a.xor_(RCX, RCX);
        a.mov(RDX, Mem::at(RBP, S_CMDLINE));
        a.xor_(R8, R8);
        a.xor_(R9, R9);
        a.movImm(RAX, 1);
        a.mov(Mem::at(RSP, 0x20), RAX);  // bInheritHandles
        a.xor_(RAX, RAX);
        a.mov(Mem::at(RSP, 0x28), RAX);  // dwCreationFlags
        a.mov(Mem::at(RSP, 0x30), RAX);  // lpEnvironment
        a.mov(Mem::at(RSP, 0x38), RAX);  // lpCurrentDirectory
        a.lea(RAX, Mem::at(RBP, S_STARTUP));
        a.mov(Mem::at(RSP, 0x40), RAX);
        a.lea(RAX, Mem::at(RBP, S_PI));
        a.mov(Mem::at(RSP, 0x48), RAX);
        a.call("__imp_CreateProcessW");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lCreateFail);
        // close child write end, duplicated std handles and the thread handle
        a.mov(RCX, Mem::at(RBP, S_HWRITE));
        a.call("__imp_CloseHandle");
        a.mov(RCX, Mem::at(RBP, S_HIN));
        a.test(RCX, RCX);
        a.jcc(E, lNoIn);
        a.call("__imp_CloseHandle");
        a.bind(lNoIn);
        a.mov(RCX, Mem::at(RBP, S_HERR));
        a.test(RCX, RCX);
        a.jcc(E, lNoErr);
        a.call("__imp_CloseHandle");
        a.bind(lNoErr);
        a.mov(RCX, Mem::at(RBP, S_PI + 8));
        a.call("__imp_CloseHandle");
        // read stdout until the child closes its write end
        a.movImm(RDI, 4096);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_OUTBUF), RAX);
        a.movImm(R8, 4096);
        a.mov(Mem::at(RBP, S_OUTCAP), R8);
        a.xor_(R8, R8);
        a.mov(Mem::at(RBP, S_OUTLEN), R8);
        a.bind(lReadLoop);
        a.mov(R8, Mem::at(RBP, S_OUTLEN));
        a.mov(R9, Mem::at(RBP, S_OUTCAP));
        a.cmp(R8, R9);
        a.jcc(B, lReadSpace);
        a.mov(R9, Mem::at(RBP, S_OUTCAP));
        a.shlImm(R9, 1);
        a.mov(Mem::at(RBP, S_OUTCAP), R9);
        a.mov(RDI, Mem::at(RBP, S_OUTBUF));
        a.mov(RSI, R9);
        a.call("h_rt_realloc");
        a.mov(Mem::at(RBP, S_OUTBUF), RAX);
        a.bind(lReadSpace);
        a.mov(RCX, Mem::at(RBP, S_HREAD));
        a.mov(RDX, Mem::at(RBP, S_OUTBUF));
        a.mov(R8, Mem::at(RBP, S_OUTLEN));
        a.add(RDX, R8);
        a.mov(R8, Mem::at(RBP, S_OUTCAP));
        a.mov(R9, Mem::at(RBP, S_OUTLEN));
        a.sub(R8, R9);
        a.lea(R9, Mem::at(RBP, S_READ));
        a.xor_(RAX, RAX);
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.call("__imp_ReadFile");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lReadDone);  // broken pipe / EOF
        a.mov32(RAX, Mem::at(RBP, S_READ));
        a.test(RAX, RAX);
        a.jcc(E, lReadDone);
        a.mov(R8, Mem::at(RBP, S_OUTLEN));
        a.add(R8, RAX);
        a.mov(Mem::at(RBP, S_OUTLEN), R8);
        a.jmp(lReadLoop);
        a.bind(lReadDone);
        a.mov(RCX, Mem::at(RBP, S_HREAD));
        a.call("__imp_CloseHandle");
        // wait for the process and collect its exit code
        a.mov(RCX, Mem::at(RBP, S_PI));
        a.mov32Imm(RDX, 0xFFFFFFFFu);  // INFINITE
        a.call("__imp_WaitForSingleObject");
        a.xor_(R8, R8);
        a.mov32(Mem::at(RBP, S_EXIT), R8);
        a.mov(RCX, Mem::at(RBP, S_PI));
        a.lea(RDX, Mem::at(RBP, S_EXIT));
        a.call("__imp_GetExitCodeProcess");
        a.mov(RCX, Mem::at(RBP, S_PI));
        a.call("__imp_CloseHandle");
        a.mov32(R8, Mem::at(RBP, S_EXIT));
        a.test(R8, R8);
        a.jcc(NE, lExitNz);
        a.mov(RDI, Mem::at(RBP, S_OUTBUF));
        a.mov(RSI, Mem::at(RBP, S_OUTLEN));
        a.call("h_rt_str_from_buf");
        a.mov(RSI, RAX);
        a.xor_(RDI, RDI);
        a.call("h_rt_io_make_block");
        epilogue();
        a.bind(lExitNz);
        hstr(RDI, d.sExitPrefix);
        a.mov(RSI, R8);
        a.call("h_rt_io_err_num");
        epilogue();
        a.bind(lCreateFail);
        a.mov(RCX, Mem::at(RBP, S_HREAD));
        a.call("__imp_CloseHandle");
        a.mov(RCX, Mem::at(RBP, S_HWRITE));
        a.call("__imp_CloseHandle");
        a.mov(RCX, Mem::at(RBP, S_HIN));
        a.test(RCX, RCX);
        a.jcc(E, lCFNoIn);
        a.call("__imp_CloseHandle");
        a.bind(lCFNoIn);
        a.mov(RCX, Mem::at(RBP, S_HERR));
        a.test(RCX, RCX);
        a.jcc(E, lCFNoErr);
        a.call("__imp_CloseHandle");
        a.bind(lCFNoErr);
        a.bind(lFail127);
        hstr(RDI, d.sExitPrefix);
        a.movImm(RSI, 127);
        a.call("h_rt_io_err_num");
        epilogue();
        a.bind(lPipeFail);
        hstr(RDI, d.sPipeFailed);
        a.call("h_rt_io_make_err1");
        epilogue();
    }}

// Emit the Windows W1 runtime: add the shared error-text data and globals,
// then the UTF-16, argument, file/env, time and exec helper emitters.
void emitX64WinIoRuntime(Asm& a) {
    using namespace x64;
    X64WinIoData d;
    d.sReadOpen = a.addString("cannot open file: ");
    d.sReadFail = a.addString("failed to read file: ");
    d.sWriteOpen = a.addString("cannot open file for writing: ");
    d.sWriteFail = a.addString("failed to write file: ");
    d.sExitPrefix = a.addString("command failed with exit code ");
    d.sPipeFailed = a.addString("pipe: failed");
    a.addGlobal("h_win_args_ready", 0);
    a.addGlobal("h_win_qpf", 0);
    a.addGlobal("h_win_clock_start_ns", 0);
    emitX64WinUtf16Helpers(a);
    emitX64WinArgsRuntime(a);
    emitX64WinFileEnvRuntime(a, d);
    emitX64WinTimeRuntime(a);
    emitX64WinExecRuntime(a, d);
}

// ---------------------------------------------------------------------------
// IO / time / process runtime (x86-64 machine code).
//
// Mirrors src/native_rt_io.cpp and src/native_rt_io.hpp (Linux syscalls only,
// no libc): environment lookup (envp derived lazily from h_argc/h_argv),
// read_line, read_file/write_file, now_ms/monotonic_ms/clock, sleep_ms and
// fork+execvp-style subprocess capture with a pipe.
//
// Calling convention (same as the rest of the x64 runtime): integer/pointer
// arguments in RDI, RSI, RDX, RCX, R8, R9 and the result in RAX (second result
// RDX).  RBX/RBP/R12-R15 and RSP are preserved; helper frames keep RSP
// 16-byte aligned before every call/syscall.
//
// Labels emitted:
//   h_rt_realloc(RDI=old ptr, RSI=newsize) -> RAX=new ptr
//   h_rt_env(RDI=name String) -> RAX=Option<String>
//   h_rt_init_env(RDI=argc, RSI=argv)
//   h_rt_read_line() -> RAX=Option<String>
//   h_rt_read_file(RDI=path String) -> RAX=Result<String,String>
//   h_rt_write_file(RDI=path String, RSI=content String) -> RAX=Result<Unit,String>
//   h_rt_now_ms() -> RAX=Int (CLOCK_REALTIME ms)
//   h_rt_monotonic_ms() -> RAX=Int (CLOCK_MONOTONIC ms)
//   h_rt_clock() -> RAX=Float bits (monotonic seconds since first call)
//   h_rt_sleep_ms(RDI=ms) -> RAX=0
//   h_rt_exec(RDI=cmd String, RSI=args Array<String>) -> RAX=Result<String,String>
// Internal helpers: h_rt_io_make_block/_make_err1/_make_err2/_err_num/
//   _to_cstr/_get_envp/_env_value_cstr/_build_candidates/_errno_str/
//   _clock_ms/_clock_ns.
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// x86-64 Linux runtime for the additive host OS builtins (direct syscalls).
// Mirrors src/native_rt_io.cpp's emitNativeHostRuntime semantics exactly:
//   h_rt_read_dir, h_rt_is_file, h_rt_is_dir, h_rt_create_dir_all,
//   h_rt_remove_dir_all, h_rt_cwd, h_rt_canonical_path, h_rt_self_exe_path,
//   h_rt_read_stdin, h_rt_run_inherit, h_rt_capture_process, h_rt_chmod,
//   h_rt_temp_dir, h_rt_process_id, h_rt_remove_file, h_rt_create_dir.
// x86-64 syscall ABI: RAX=number, RDI/RSI/RDX/R10/R8/R9=args; RCX/R11 are
// clobbered.  Only RBP is used as a frame pointer (callee-saved); all other
// state lives in caller-saved registers or stack slots.
// ---------------------------------------------------------------------------
static void emitX64HostRuntime(Asm& a) {
    auto epilogue = [&]() {
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    };
    auto hstr = [&](int reg, const std::string& header) {
        a.movAbs(reg, header);
        a.addImm(reg, 8);
    };
    auto St = [&](int off, int reg) { a.mov(Mem::at(RBP, off), reg); };
    auto newLbl = [&](const char* p) { return a.newLabel(p); };

    // Static data (H strings; bytes are NUL-terminated after the length).
    const std::string sColonSpace = a.addString(": ");
    const std::string sCannotOpenDir = a.addString("cannot open directory: ");
    const std::string sReadDirFail = a.addString("failed to read directory: ");
    const std::string sCreateDirFail = a.addString("failed to create directory: ");
    const std::string sRemoveFail = a.addString("failed to remove: ");
    const std::string sRemoveFileFail = a.addString("failed to remove file: ");
    const std::string sChmodFail = a.addString("failed to change mode: ");
    const std::string sResolveFail = a.addString("failed to resolve path: ");
    const std::string sCmdNotFound = a.addString("command not found: ");
    const std::string sExecFail = a.addString("failed to execute command: ");
    const std::string sChdirFail = a.addString("cannot change directory: ");
    const std::string sWaitPrefix = a.addString("wait: ");
    const std::string sPollPrefix = a.addString("poll: ");
    const std::string sPipePrefix = a.addString("pipe: ");
    const std::string sForkPrefix = a.addString("fork: ");
    const std::string sShell = a.addString("/bin/sh");
    const std::string sSlash = a.addString("/");
    const std::string sProcExe = a.addString("/proc/self/exe");
    const std::string sProcFd = a.addString("/proc/self/fd/");
    const std::string sTmpdirName = a.addString("TMPDIR");
    const std::string sSlashTmp = a.addString("/tmp");

    // =======================================================================
    // Internal helpers
    // =======================================================================

    // h_rt_io_make_errno1(RDI=prefix String, RSI=positive errno) ->
    //     Result Err(prefix + strerror(errno))
    {
        a.bind("h_rt_io_make_errno1");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        St(-8, RDI);
        St(-16, RSI);
        a.mov(RDI, Mem::at(RBP, -16));
        a.call("h_rt_io_errno_str");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, -8));
        a.call("h_rt_str_concat");
        a.mov(RSI, RAX);
        a.movImm(RDI, 1);
        a.call("h_rt_io_make_block");
        epilogue();
    }

    // h_rt_io_err_errno(RDI=prefix, RSI=arg, RDX=positive errno) ->
    //     Result Err(prefix + arg + ": " + strerror(errno))
    {
        a.bind("h_rt_io_err_errno");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        St(-8, RDI);
        St(-16, RSI);
        St(-24, RDX);
        a.call("h_rt_str_concat");
        St(-32, RAX);
        a.mov(RDI, RAX);
        hstr(RSI, sColonSpace);
        a.call("h_rt_str_concat");
        St(-32, RAX);
        a.mov(RDI, Mem::at(RBP, -24));
        a.call("h_rt_io_errno_str");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, -32));
        a.call("h_rt_str_concat");
        a.mov(RSI, RAX);
        a.movImm(RDI, 1);
        a.call("h_rt_io_make_block");
        epilogue();
    }

    // h_rt_io_strcmp(RDI=a, RSI=b) -> RAX = -1/0/1 (unsigned bytewise)
    {
        a.bind("h_rt_io_strcmp");
        a.mov(R10, Mem::at(RDI, -8));
        a.mov(R11, Mem::at(RSI, -8));
        a.cmp(R10, R11);
        a.cmov(A, R10, R11);  // min(la, lb)
        a.xor_(R8, R8);       // i
        std::string loop = newLbl("xsc_loop");
        std::string tail = newLbl("xsc_tail");
        std::string less = newLbl("xsc_less");
        std::string greater = newLbl("xsc_greater");
        a.bind(loop);
        a.cmp(R8, R10);
        a.jcc(AE, tail);
        a.mov(RAX, RDI);
        a.add(RAX, R8);
        a.ldrb(R9, Mem::at(RAX, 0));
        a.mov(RCX, RSI);
        a.add(RCX, R8);
        a.ldrb(RDX, Mem::at(RCX, 0));
        a.cmp(R9, RDX);
        a.jcc(B, less);
        a.jcc(A, greater);
        a.inc(R8);
        a.jmp(loop);
        a.bind(tail);
        a.mov(R10, Mem::at(RDI, -8));
        a.mov(R11, Mem::at(RSI, -8));
        a.cmp(R10, R11);
        a.jcc(B, less);
        a.jcc(A, greater);
        a.xor_(RAX, RAX);
        a.ret();
        a.bind(less);
        a.movImm(RAX, static_cast<uint64_t>(-1));
        a.ret();
        a.bind(greater);
        a.movImm(RAX, 1);
        a.ret();
    }

    // h_rt_io_sort_strings(RDI=Array<String>): in-place shell sort ascending
    {
        a.bind("h_rt_io_sort_strings");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        St(-8, RDI);  // arr
        a.mov(R8, Mem::at(RDI, 0));
        St(-16, R8);  // len
        a.mov(RAX, R8);
        a.xor_(RDX, RDX);
        a.movImm(RCX, 2);
        a.div(RCX);
        St(-24, RAX);  // gap = len/2
        std::string gapLoop = newLbl("xss_gap");
        std::string gapDone = newLbl("xss_gapdone");
        std::string outer = newLbl("xss_outer");
        std::string outerDone = newLbl("xss_outerdone");
        std::string inner = newLbl("xss_inner");
        std::string innerDone = newLbl("xss_innerdone");
        a.bind(gapLoop);
        a.mov(R8, Mem::at(RBP, -24));
        a.test(R8, R8);
        a.jcc(E, gapDone);
        St(-32, R8);  // i = gap
        a.bind(outer);
        a.mov(R8, Mem::at(RBP, -32));
        a.mov(R9, Mem::at(RBP, -16));
        a.cmp(R8, R9);
        a.jcc(AE, outerDone);
        a.mov(R10, Mem::at(RBP, -8));
        a.addImm(R10, 16);
        a.mov(RAX, Mem::indexed(R10, R8, 8, 0));
        St(-48, RAX);  // key
        St(-40, R8);   // j = i
        a.bind(inner);
        a.mov(R8, Mem::at(RBP, -40));  // j
        a.mov(R9, Mem::at(RBP, -24));  // gap
        a.cmp(R8, R9);
        a.jcc(B, innerDone);  // j < gap
        a.mov(RDX, R8);
        a.sub(RDX, R9);  // j - gap
        a.mov(R10, Mem::at(RBP, -8));
        a.addImm(R10, 16);
        a.mov(RDI, Mem::indexed(R10, RDX, 8, 0));
        a.mov(RSI, Mem::at(RBP, -48));
        a.call("h_rt_io_strcmp");
        a.test(RAX, RAX);
        a.jcc(LE, innerDone);
        a.mov(R8, Mem::at(RBP, -40));
        a.mov(R9, Mem::at(RBP, -24));
        a.mov(RDX, R8);
        a.sub(RDX, R9);
        a.mov(R10, Mem::at(RBP, -8));
        a.addImm(R10, 16);
        a.mov(RAX, Mem::indexed(R10, RDX, 8, 0));
        a.mov(R10, Mem::at(RBP, -8));
        a.addImm(R10, 16);
        a.mov(Mem::indexed(R10, R8, 8, 0), RAX);
        St(-40, RDX);
        a.jmp(inner);
        a.bind(innerDone);
        a.mov(R8, Mem::at(RBP, -40));
        a.mov(R10, Mem::at(RBP, -8));
        a.addImm(R10, 16);
        a.mov(RAX, Mem::at(RBP, -48));
        a.mov(Mem::indexed(R10, R8, 8, 0), RAX);
        a.mov(R8, Mem::at(RBP, -32));
        a.inc(R8);
        St(-32, R8);
        a.jmp(outer);
        a.bind(outerDone);
        a.mov(RAX, Mem::at(RBP, -24));
        a.xor_(RDX, RDX);
        a.movImm(RCX, 2);
        a.div(RCX);
        St(-24, RAX);
        a.jmp(gapLoop);
        a.bind(gapDone);
        epilogue();
    }

    // h_rt_io_join_path(RDI=dir, RSI=name) -> String
    {
        a.bind("h_rt_io_join_path");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        St(-8, RDI);
        St(-16, RSI);
        a.mov(R8, Mem::at(RDI, -8));
        std::string direct = newLbl("xjp_direct");
        std::string done = newLbl("xjp_done");
        a.test(R8, R8);
        a.jcc(E, direct);
        a.mov(RAX, RDI);
        a.add(RAX, R8);
        a.ldrb(R9, Mem::at(RAX, -1));
        a.cmpImm(R9, 47);
        a.jcc(E, direct);
        hstr(RSI, sSlash);
        a.call("h_rt_str_concat");
        a.mov(RDI, RAX);
        a.mov(RSI, Mem::at(RBP, -16));
        a.call("h_rt_str_concat");
        a.jmp(done);
        a.bind(direct);
        a.mov(RSI, Mem::at(RBP, -16));
        a.call("h_rt_str_concat");
        a.bind(done);
        epilogue();
    }

    // h_rt_io_build_argv(RDI=cmd C string, RSI=args Array<String>) -> argv
    {
        a.bind("h_rt_io_build_argv");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        St(-8, RDI);
        St(-16, RSI);
        a.mov(R8, Mem::at(RSI, 0));
        St(-24, R8);  // n
        a.mov(RDI, R8);
        a.addImm(RDI, 2);
        a.shlImm(RDI, 3);
        a.call("h_rt_alloc");
        St(-32, RAX);
        a.mov(R8, Mem::at(RBP, -8));
        a.mov(Mem::at(RAX, 0), R8);
        a.movImm(R8, 0);
        St(-40, R8);  // i
        std::string loop = newLbl("xba_loop");
        std::string done = newLbl("xba_done");
        a.bind(loop);
        a.mov(R8, Mem::at(RBP, -40));
        a.mov(R9, Mem::at(RBP, -24));
        a.cmp(R8, R9);
        a.jcc(AE, done);
        a.mov(R10, Mem::at(RBP, -16));
        a.addImm(R10, 16);
        a.mov(RDI, Mem::indexed(R10, R8, 8, 0));
        a.call("h_rt_io_to_cstr");
        a.mov(R8, Mem::at(RBP, -40));
        a.mov(R10, Mem::at(RBP, -32));
        a.mov(Mem::indexed(R10, R8, 8, 8), RAX);
        a.inc(R8);
        St(-40, R8);
        a.jmp(loop);
        a.bind(done);
        a.mov(R8, Mem::at(RBP, -24));
        a.mov(R10, Mem::at(RBP, -32));
        a.movImm(R9, 0);
        a.mov(Mem::indexed(R10, R8, 8, 8), R9);
        a.mov(RAX, R10);
        epilogue();
    }

    // h_rt_io_build_shell_argv(RDI=argv, RSI=n) -> ["/bin/sh", _, args..., 0]
    {
        a.bind("h_rt_io_build_shell_argv");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        St(-8, RDI);
        St(-16, RSI);
        a.mov(RDI, RSI);
        a.addImm(RDI, 3);
        a.shlImm(RDI, 3);
        a.call("h_rt_alloc");
        St(-24, RAX);
        hstr(R9, sShell);
        a.mov(RAX, Mem::at(RBP, -24));
        a.mov(Mem::at(RAX, 0), R9);
        a.movImm(R9, 0);
        a.mov(Mem::at(RAX, 8), R9);
        a.movImm(R8, 0);
        St(-32, R8);
        std::string loop = newLbl("xbs_loop");
        std::string done = newLbl("xbs_done");
        a.bind(loop);
        a.mov(R8, Mem::at(RBP, -32));
        a.mov(R9, Mem::at(RBP, -16));
        a.cmp(R8, R9);
        a.jcc(AE, done);
        a.mov(R10, Mem::at(RBP, -8));
        a.mov(RAX, Mem::indexed(R10, R8, 8, 8));  // argv[i+1]
        a.mov(R10, Mem::at(RBP, -24));
        a.mov(Mem::indexed(R10, R8, 8, 16), RAX);  // fallback[i+2]
        a.inc(R8);
        St(-32, R8);
        a.jmp(loop);
        a.bind(done);
        a.mov(R8, Mem::at(RBP, -16));
        a.mov(R10, Mem::at(RBP, -24));
        a.movImm(R9, 0);
        a.mov(Mem::indexed(R10, R8, 8, 16), R9);
        a.mov(RAX, R10);
        epilogue();
    }

    // h_rt_io_is_type(RDI=path String, RSI=wanted S_IFMT bits) -> Bool
    // newfstatat(AT_FDCWD, path, &st, 0): follows symlinks; x86-64 struct
    // stat st_mode is at offset 24.
    {
        a.bind("h_rt_io_is_type");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 224);
        St(-8, RDI);
        St(-16, RSI);
        a.call("h_rt_io_to_cstr");
        St(-24, RAX);
        a.movImm(RDI, -100);
        a.mov(RSI, RAX);
        a.lea(RDX, Mem::at(RBP, -224));
        a.movImm(R10, 0);
        a.movImm(RAX, 262);  // newfstatat
        a.syscall();
        std::string fail = newLbl("xit_fail");
        a.test(RAX, RAX);
        a.jcc(S, fail);
        a.mov32(R8, Mem::at(RBP, -200));  // st_mode at -224 + 24
        a.andImm(R8, 0xF000);
        a.mov(R9, Mem::at(RBP, -16));
        a.cmp(R8, R9);
        a.setcc(E, RAX);
        a.movzx8(RAX, RAX);
        epilogue();
        a.bind(fail);
        a.xor_(RAX, RAX);
        epilogue();
    }

    // =======================================================================
    // Public: directory listing and predicates
    // =======================================================================

    {
        a.bind("h_rt_is_file");
        a.movImm(RSI, 0x8000);
        a.jmp("h_rt_io_is_type");
    }
    {
        a.bind("h_rt_is_dir");
        a.movImm(RSI, 0x4000);
        a.jmp("h_rt_io_is_type");
    }

    // h_rt_read_dir(RDI=path String) -> Result<Array<String>,String>
    {
        a.bind("h_rt_read_dir");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 128);
        St(-8, RDI);
        a.call("h_rt_io_to_cstr");
        St(-16, RAX);
        a.movImm(RDI, -100);
        a.mov(RSI, RAX);
        a.movImm(RDX, 0x90000);  // O_RDONLY|O_DIRECTORY|O_CLOEXEC
        a.movImm(R10, 0);
        a.movImm(RAX, 257);  // openat
        a.syscall();
        std::string openFail = newLbl("xrd_openfail");
        std::string mainLoop = newLbl("xrd_loop");
        std::string getFail = newLbl("xrd_getfail");
        std::string parseLoop = newLbl("xrd_parse");
        std::string skipEntry = newLbl("xrd_skip");
        std::string nextEntry = newLbl("xrd_next");
        std::string done = newLbl("xrd_done");
        std::string ret = newLbl("xrd_ret");
        a.test(RAX, RAX);
        a.jcc(S, openFail);
        St(-24, RAX);
        a.movImm(RDI, 16);
        a.call("h_rt_arr_new");
        St(-32, RAX);
        a.movImm(RDI, 16384);
        a.call("h_rt_alloc");
        St(-40, RAX);
        a.bind(mainLoop);
        a.mov(RDI, Mem::at(RBP, -24));
        a.mov(RSI, Mem::at(RBP, -40));
        a.movImm(RDX, 16384);
        a.movImm(RAX, 217);  // getdents64
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, getFail);
        a.test(RAX, RAX);
        a.jcc(E, done);
        St(-48, RAX);  // n
        a.movImm(R8, 0);
        St(-56, R8);  // pos
        a.bind(parseLoop);
        a.mov(R8, Mem::at(RBP, -56));
        a.mov(R9, Mem::at(RBP, -48));
        a.cmp(R8, R9);
        a.jcc(AE, mainLoop);
        a.mov(R10, Mem::at(RBP, -40));
        a.add(R10, R8);
        St(-64, R10);  // entry ptr
        a.ldrh(RDX, Mem::at(R10, 16));
        St(-72, RDX);  // reclen
        a.lea(RAX, Mem::at(R10, 19));  // d_name
        St(-80, RAX);
        a.ldrb(RCX, Mem::at(RAX, 0));
        a.cmpImm(RCX, 46);
        a.jcc(NE, nextEntry);
        a.ldrb(RCX, Mem::at(RAX, 1));
        a.test(RCX, RCX);
        a.jcc(E, skipEntry);
        a.cmpImm(RCX, 46);
        a.jcc(NE, nextEntry);
        a.ldrb(RCX, Mem::at(RAX, 2));
        a.test(RCX, RCX);
        a.jcc(E, skipEntry);
        a.jmp(nextEntry);
        a.bind(skipEntry);
        a.mov(R8, Mem::at(RBP, -56));
        a.mov(R9, Mem::at(RBP, -72));
        a.add(R8, R9);
        St(-56, R8);
        a.jmp(parseLoop);
        a.bind(nextEntry);
        a.mov(RDI, Mem::at(RBP, -80));
        a.call("h_rt_cstr_to_str");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, -32));
        a.call("h_rt_arr_push");
        St(-32, RAX);
        a.mov(R8, Mem::at(RBP, -56));
        a.mov(R9, Mem::at(RBP, -72));
        a.add(R8, R9);
        St(-56, R8);
        a.jmp(parseLoop);
        a.bind(getFail);
        a.neg(RAX);
        St(-88, RAX);
        a.cmpImm(RAX, 4);  // EINTR retry
        a.jcc(E, mainLoop);
        a.mov(RDI, Mem::at(RBP, -24));
        a.movImm(RAX, 3);
        a.syscall();
        hstr(RDI, sReadDirFail);
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RDX, Mem::at(RBP, -88));
        a.call("h_rt_io_err_errno");
        a.jmp(ret);
        a.bind(done);
        a.mov(RDI, Mem::at(RBP, -24));
        a.movImm(RAX, 3);
        a.syscall();
        a.mov(RDI, Mem::at(RBP, -32));
        a.call("h_rt_io_sort_strings");
        a.mov(RSI, Mem::at(RBP, -32));
        a.movImm(RDI, 0);
        a.call("h_rt_io_make_block");
        a.jmp(ret);
        a.bind(openFail);
        a.neg(RAX);
        St(-88, RAX);
        hstr(RDI, sCannotOpenDir);
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RDX, Mem::at(RBP, -88));
        a.call("h_rt_io_err_errno");
        a.bind(ret);
        epilogue();
    }

    // =======================================================================
    // Public: directory mutation
    // =======================================================================

    // h_rt_create_dir_all(RDI=path String) -> Result<Unit,String>
    {
        a.bind("h_rt_create_dir_all");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 256);
        St(-8, RDI);
        a.mov(R8, Mem::at(RDI, -8));
        std::string emptyFail = newLbl("xcda_empty");
        std::string loop = newLbl("xcda_loop");
        std::string isSlash = newLbl("xcda_slash");
        std::string next = newLbl("xcda_next");
        std::string process = newLbl("xcda_proc");
        std::string done = newLbl("xcda_done");
        std::string fail = newLbl("xcda_fail");
        std::string mkOk = newLbl("xcda_mkok");
        std::string mkFailRestore = newLbl("xcda_mkfailrestore");
        std::string statFail = newLbl("xcda_statfail");
        std::string ep = newLbl("xcda_ret");
        a.test(R8, R8);
        a.jcc(E, emptyFail);
        a.call("h_rt_io_to_cstr");
        St(-16, RAX);
        a.mov(R8, Mem::at(RBP, -8));
        a.mov(R8, Mem::at(R8, -8));
        St(-24, R8);  // len
        a.movImm(R8, 0);
        St(-32, R8);  // i
        a.bind(loop);
        a.mov(R8, Mem::at(RBP, -32));
        a.mov(R9, Mem::at(RBP, -24));
        a.cmp(R8, R9);
        a.jcc(AE, done);
        a.mov(R10, Mem::at(RBP, -8));
        a.add(R10, R8);
        a.ldrb(RCX, Mem::at(R10, 0));
        a.cmpImm(RCX, 47);
        a.jcc(E, isSlash);
        a.mov(R11, R8);
        a.inc(R11);
        a.cmp(R11, R9);
        a.jcc(NE, next);
        a.mov(R11, R9);
        St(-40, R11);
        a.jmp(process);
        a.bind(isSlash);
        St(-40, R8);
        a.bind(process);
        a.mov(R11, Mem::at(RBP, -40));
        a.test(R11, R11);
        a.jcc(E, next);
        a.mov(R10, Mem::at(RBP, -16));
        a.add(R10, R11);
        a.ldrb(R8, Mem::at(R10, 0));
        St(-48, R8);
        a.xor_(R9, R9);
        a.strb(R9, R10, 0);
        a.movImm(RDI, -100);
        a.mov(RSI, Mem::at(RBP, -16));
        a.movImm(RDX, 511);
        a.movImm(RAX, 258);  // mkdirat
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(NS, mkOk);
        a.neg(RAX);
        St(-56, RAX);
        a.cmpImm(RAX, 17);
        a.jcc(NE, mkFailRestore);
        a.movImm(RDI, -100);
        a.mov(RSI, Mem::at(RBP, -16));
        a.lea(RDX, Mem::at(RBP, -256));
        a.movImm(R10, 0);
        a.movImm(RAX, 262);
        a.syscall();
        a.mov(R10, Mem::at(RBP, -16));
        a.mov(R11, Mem::at(RBP, -40));
        a.add(R10, R11);
        a.mov(R8, Mem::at(RBP, -48));
        a.strb(R8, R10, 0);
        a.test(RAX, RAX);
        a.jcc(S, statFail);
        a.mov32(R8, Mem::at(RBP, -232));  // st_mode
        a.andImm(R8, 0xF000);
        a.cmpImm(R8, 0x4000);
        a.jcc(E, next);
        a.movImm(R8, 17);
        St(-56, R8);
        a.jmp(fail);
        a.bind(mkOk);
        a.mov(R10, Mem::at(RBP, -16));
        a.mov(R11, Mem::at(RBP, -40));
        a.add(R10, R11);
        a.mov(R8, Mem::at(RBP, -48));
        a.strb(R8, R10, 0);
        a.jmp(next);
        a.bind(mkFailRestore);
        a.mov(R10, Mem::at(RBP, -16));
        a.mov(R11, Mem::at(RBP, -40));
        a.add(R10, R11);
        a.mov(R8, Mem::at(RBP, -48));
        a.strb(R8, R10, 0);
        a.jmp(fail);
        a.bind(statFail);
        a.neg(RAX);
        St(-56, RAX);
        a.jmp(fail);
        a.bind(next);
        a.mov(R8, Mem::at(RBP, -32));
        a.inc(R8);
        St(-32, R8);
        a.jmp(loop);
        a.bind(done);
        a.movImm(RDI, 0);
        a.movImm(RSI, 0);
        a.call("h_rt_io_make_block");
        a.jmp(ep);
        a.bind(emptyFail);
        a.movImm(R8, 2);
        St(-56, R8);
        a.bind(fail);
        hstr(RDI, sCreateDirFail);
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RDX, Mem::at(RBP, -56));
        a.call("h_rt_io_err_errno");
        a.bind(ep);
        epilogue();
    }

    // h_rt_remove_dir_all(RDI=path String) -> Result<Unit,String>
    {
        a.bind("h_rt_remove_dir_all");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 96);
        {
            // Strip trailing '/' characters (except for the root itself) so
            // a symlink path like "link/" is not resolved through the trailing
            // slash and the symlink itself is unlinked (never followed).
            std::string trimLoop = newLbl("xrda_trim");
            std::string trimDone = newLbl("xrda_trimdone");
            std::string trimUse = newLbl("xrda_trimuse");
            a.mov(R8, Mem::at(RDI, -8));
            a.cmpImm(R8, 1);
            a.jcc(LE, trimUse);
            a.mov(R9, R8);
            a.bind(trimLoop);
            a.cmpImm(R9, 1);
            a.jcc(LE, trimDone);
            a.mov(RAX, RDI);
            a.add(RAX, R9);
            a.ldrb(R10, Mem::at(RAX, -1));
            a.cmpImm(R10, 47);
            a.jcc(NE, trimDone);
            a.dec(R9);
            a.jmp(trimLoop);
            a.bind(trimDone);
            a.cmp(R9, R8);
            a.jcc(E, trimUse);
            a.mov(RSI, R9);
            a.call("h_rt_str_from_buf");
            a.mov(RDI, RAX);
            a.bind(trimUse);
        }
        St(-8, RDI);
        a.mov(R8, Mem::at(RDI, -8));
        std::string okLabel = newLbl("xrda_ok");
        std::string openFail = newLbl("xrda_openfail");
        std::string unlinkFile = newLbl("xrda_unlinkfile");
        std::string fail = newLbl("xrda_fail");
        std::string retResult = newLbl("xrda_retres");
        std::string loop = newLbl("xrda_loop");
        std::string afterLoop = newLbl("xrda_after");
        std::string ep = newLbl("xrda_ret");
        a.test(R8, R8);
        a.jcc(E, okLabel);
        a.call("h_rt_io_to_cstr");
        St(-16, RAX);
        a.movImm(RDI, -100);
        a.mov(RSI, RAX);
        a.movImm(RDX, 0xB0000);  // O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW
        a.movImm(R10, 0);
        a.movImm(RAX, 257);
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, openFail);
        a.mov(RDI, RAX);
        a.movImm(RAX, 3);
        a.syscall();
        a.mov(RDI, Mem::at(RBP, -8));
        a.call("h_rt_read_dir");
        a.mov(R8, Mem::at(RAX, 0));
        a.test(R8, R8);
        a.jcc(NE, retResult);
        a.mov(R8, Mem::at(RAX, 8));
        St(-24, R8);  // array
        a.mov(R8, Mem::at(R8, 0));
        St(-32, R8);  // len
        a.movImm(R8, 0);
        St(-40, R8);  // i
        a.bind(loop);
        a.mov(R8, Mem::at(RBP, -40));
        a.mov(R9, Mem::at(RBP, -32));
        a.cmp(R8, R9);
        a.jcc(AE, afterLoop);
        a.mov(R10, Mem::at(RBP, -24));
        a.addImm(R10, 16);
        a.mov(RSI, Mem::indexed(R10, R8, 8, 0));
        a.mov(RDI, Mem::at(RBP, -8));
        a.call("h_rt_io_join_path");
        a.mov(RDI, RAX);
        a.call("h_rt_remove_dir_all");
        a.mov(R8, Mem::at(RAX, 0));
        a.test(R8, R8);
        a.jcc(NE, retResult);
        a.mov(R8, Mem::at(RBP, -40));
        a.inc(R8);
        St(-40, R8);
        a.jmp(loop);
        a.bind(afterLoop);
        a.movImm(RDI, -100);
        a.mov(RSI, Mem::at(RBP, -16));
        a.movImm(RDX, 0x200);
        a.movImm(RAX, 263);  // unlinkat
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(NS, okLabel);
        a.neg(RAX);
        St(-64, RAX);
        a.cmpImm(RAX, 2);
        a.jcc(E, okLabel);
        a.jmp(fail);
        a.bind(openFail);
        a.neg(RAX);
        St(-64, RAX);
        a.cmpImm(RAX, 2);
        a.jcc(E, okLabel);
        a.cmpImm(RAX, 20);
        a.jcc(E, unlinkFile);
        a.cmpImm(RAX, 40);
        a.jcc(E, unlinkFile);
        a.jmp(fail);
        a.bind(unlinkFile);
        a.movImm(RDI, -100);
        a.mov(RSI, Mem::at(RBP, -16));
        a.xor_(RDX, RDX);
        a.movImm(RAX, 263);
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(NS, okLabel);
        a.neg(RAX);
        St(-64, RAX);
        a.cmpImm(RAX, 2);
        a.jcc(E, okLabel);
        a.bind(fail);
        hstr(RDI, sRemoveFail);
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RDX, Mem::at(RBP, -64));
        a.call("h_rt_io_err_errno");
        a.jmp(ep);
        a.bind(okLabel);
        a.movImm(RDI, 0);
        a.movImm(RSI, 0);
        a.call("h_rt_io_make_block");
        a.jmp(ep);
        a.bind(retResult);
        a.bind(ep);
        epilogue();
    }

    // h_rt_remove_file(RDI=path String) -> Result<Unit,String>
    {
        a.bind("h_rt_remove_file");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        St(-8, RDI);
        a.call("h_rt_io_to_cstr");
        St(-16, RAX);
        a.movImm(RDI, -100);
        a.mov(RSI, RAX);
        a.xor_(RDX, RDX);
        a.movImm(RAX, 263);  // unlinkat
        a.syscall();
        std::string ok = newLbl("xrmf_ok");
        std::string done = newLbl("xrmf_done");
        a.test(RAX, RAX);
        a.jcc(NS, ok);
        a.neg(RAX);
        St(-24, RAX);
        hstr(RDI, sRemoveFileFail);
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RDX, Mem::at(RBP, -24));
        a.call("h_rt_io_err_errno");
        a.jmp(done);
        a.bind(ok);
        a.movImm(RDI, 0);
        a.movImm(RSI, 0);
        a.call("h_rt_io_make_block");
        a.bind(done);
        epilogue();
    }

    // h_rt_create_dir(RDI=path String) -> Result<Unit,String>
    {
        a.bind("h_rt_create_dir");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        St(-8, RDI);
        a.call("h_rt_io_to_cstr");
        St(-16, RAX);
        a.movImm(RDI, -100);
        a.mov(RSI, RAX);
        a.movImm(RDX, 511);
        a.movImm(RAX, 258);
        a.syscall();
        std::string ok = newLbl("xmkd_ok");
        std::string done = newLbl("xmkd_done");
        a.test(RAX, RAX);
        a.jcc(NS, ok);
        a.neg(RAX);
        St(-24, RAX);
        hstr(RDI, sCreateDirFail);
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RDX, Mem::at(RBP, -24));
        a.call("h_rt_io_err_errno");
        a.jmp(done);
        a.bind(ok);
        a.movImm(RDI, 0);
        a.movImm(RSI, 0);
        a.call("h_rt_io_make_block");
        a.bind(done);
        epilogue();
    }

    // h_rt_chmod(RDI=path, RSI=mode) -> Result<Unit,String>
    {
        a.bind("h_rt_chmod");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        St(-8, RDI);
        St(-16, RSI);
        a.call("h_rt_io_to_cstr");
        St(-24, RAX);
        a.movImm(RDI, -100);
        a.mov(RSI, RAX);
        a.mov(RDX, Mem::at(RBP, -16));
        a.movImm(R10, 0);
        a.movImm(RAX, 268);  // fchmodat
        a.syscall();
        std::string ok = newLbl("xchm_ok");
        std::string done = newLbl("xchm_done");
        a.test(RAX, RAX);
        a.jcc(NS, ok);
        a.neg(RAX);
        St(-32, RAX);
        hstr(RDI, sChmodFail);
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RDX, Mem::at(RBP, -32));
        a.call("h_rt_io_err_errno");
        a.jmp(done);
        a.bind(ok);
        a.movImm(RDI, 0);
        a.movImm(RSI, 0);
        a.call("h_rt_io_make_block");
        a.bind(done);
        epilogue();
    }

    // =======================================================================
    // Public: working directory, canonical paths, executable, misc
    // =======================================================================

    // h_rt_cwd() -> String (empty on failure)
    {
        a.bind("h_rt_cwd");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        a.movImm(RDI, 4096);
        a.call("h_rt_alloc");
        St(-8, RAX);
        a.movImm(R8, 4096);
        St(-16, R8);
        std::string loop = newLbl("xcwd_loop");
        std::string ok = newLbl("xcwd_ok");
        std::string fail = newLbl("xcwd_fail");
        std::string scan = newLbl("xcwd_scan");
        std::string found = newLbl("xcwd_found");
        a.bind(loop);
        a.mov(RDI, Mem::at(RBP, -8));
        a.mov(RSI, Mem::at(RBP, -16));
        a.movImm(RAX, 79);  // getcwd
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(NS, ok);
        a.neg(RAX);
        St(-24, RAX);
        a.cmpImm(RAX, 34);  // ERANGE
        a.jcc(NE, fail);
        a.mov(R8, Mem::at(RBP, -16));
        a.movImm(R9, 0x100000);
        a.cmp(R8, R9);
        a.jcc(AE, fail);
        a.shlImm(R8, 1);
        St(-16, R8);
        a.mov(RDI, Mem::at(RBP, -8));
        a.mov(RSI, R8);
        a.call("h_rt_realloc");
        St(-8, RAX);
        a.jmp(loop);
        a.bind(ok);
        a.xor_(R8, R8);
        a.bind(scan);
        a.mov(R9, Mem::at(RBP, -8));
        a.add(R9, R8);
        a.ldrb(R10, Mem::at(R9, 0));
        a.test(R10, R10);
        a.jcc(E, found);
        a.inc(R8);
        a.jmp(scan);
        a.bind(found);
        a.mov(RDI, Mem::at(RBP, -8));
        a.mov(RSI, R8);
        a.call("h_rt_str_from_buf");
        epilogue();
        a.bind(fail);
        a.xor_(RDI, RDI);
        a.xor_(RSI, RSI);
        a.call("h_rt_str_from_buf");
        epilogue();
    }

    // h_rt_canonical_path(RDI=path String) -> Result<String,String>
    {
        a.bind("h_rt_canonical_path");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 96);
        St(-8, RDI);
        a.call("h_rt_io_to_cstr");
        St(-16, RAX);
        a.movImm(RDI, -100);
        a.mov(RSI, RAX);
        a.movImm(RDX, 0x280000);  // O_PATH|O_CLOEXEC
        a.movImm(R10, 0);
        a.movImm(RAX, 257);
        a.syscall();
        std::string openFail = newLbl("xcan_openfail");
        std::string readFail = newLbl("xcan_readfail");
        std::string tooLong = newLbl("xcan_toolong");
        std::string loop = newLbl("xcan_loop");
        std::string gotLen = newLbl("xcan_gotlen");
        std::string fail = newLbl("xcan_fail");
        std::string ep = newLbl("xcan_ret");
        a.test(RAX, RAX);
        a.jcc(S, openFail);
        St(-24, RAX);  // fd
        a.mov(RDI, RAX);
        a.call("h_rt_i64_to_str");
        a.mov(RSI, RAX);
        hstr(RDI, sProcFd);
        a.call("h_rt_str_concat");
        St(-32, RAX);  // link H string
        a.mov(RDI, RAX);
        a.call("h_rt_io_to_cstr");
        St(-40, RAX);  // link C string
        a.movImm(R8, 4096);
        St(-56, R8);
        a.mov(RDI, R8);
        a.call("h_rt_alloc");
        St(-48, RAX);
        a.bind(loop);
        a.movImm(RDI, -100);
        a.mov(RSI, Mem::at(RBP, -40));
        a.mov(RDX, Mem::at(RBP, -48));
        a.mov(R10, Mem::at(RBP, -56));
        a.movImm(RAX, 267);  // readlinkat
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, readFail);
        a.mov(R8, Mem::at(RBP, -56));
        a.cmp(RAX, R8);
        a.jcc(B, gotLen);
        a.movImm(R9, 0x100000);
        a.cmp(R8, R9);
        a.jcc(AE, tooLong);
        a.shlImm(R8, 1);
        St(-56, R8);
        a.mov(RDI, Mem::at(RBP, -48));
        a.mov(RSI, R8);
        a.call("h_rt_realloc");
        St(-48, RAX);
        a.jmp(loop);
        a.bind(gotLen);
        St(-64, RAX);
        a.mov(RDI, Mem::at(RBP, -24));
        a.movImm(RAX, 3);
        a.syscall();
        a.mov(RDI, Mem::at(RBP, -48));
        a.mov(RSI, Mem::at(RBP, -64));
        a.call("h_rt_str_from_buf");
        a.mov(RSI, RAX);
        a.movImm(RDI, 0);
        a.call("h_rt_io_make_block");
        a.jmp(ep);
        a.bind(readFail);
        a.neg(RAX);
        St(-72, RAX);
        a.mov(RDI, Mem::at(RBP, -24));
        a.movImm(RAX, 3);
        a.syscall();
        a.jmp(fail);
        a.bind(tooLong);
        a.mov(RDI, Mem::at(RBP, -24));
        a.movImm(RAX, 3);
        a.syscall();
        a.movImm(R8, 36);
        St(-72, R8);
        a.jmp(fail);
        a.bind(openFail);
        a.neg(RAX);
        St(-72, RAX);
        a.bind(fail);
        hstr(RDI, sResolveFail);
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RDX, Mem::at(RBP, -72));
        a.call("h_rt_io_err_errno");
        a.bind(ep);
        epilogue();
    }

    // h_rt_self_exe_path() -> String (empty on failure)
    {
        a.bind("h_rt_self_exe_path");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        a.movImm(R8, 4096);
        St(-8, R8);
        a.mov(RDI, R8);
        a.call("h_rt_alloc");
        St(-16, RAX);
        std::string loop = newLbl("xsep_loop");
        std::string got = newLbl("xsep_got");
        std::string fail = newLbl("xsep_fail");
        a.bind(loop);
        a.movImm(RDI, -100);
        hstr(RSI, sProcExe);
        a.mov(RDX, Mem::at(RBP, -16));
        a.mov(R10, Mem::at(RBP, -8));
        a.movImm(RAX, 267);
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, fail);
        St(-24, RAX);
        a.mov(R8, Mem::at(RBP, -8));
        a.cmp(RAX, R8);
        a.jcc(B, got);
        a.movImm(R9, 0x100000);
        a.cmp(R8, R9);
        a.jcc(AE, fail);
        a.shlImm(R8, 1);
        St(-8, R8);
        a.mov(RDI, Mem::at(RBP, -16));
        a.mov(RSI, R8);
        a.call("h_rt_realloc");
        St(-16, RAX);
        a.jmp(loop);
        a.bind(got);
        a.mov(RDI, Mem::at(RBP, -16));
        a.mov(RSI, Mem::at(RBP, -24));
        a.call("h_rt_str_from_buf");
        epilogue();
        a.bind(fail);
        a.xor_(RDI, RDI);
        a.xor_(RSI, RSI);
        a.call("h_rt_str_from_buf");
        epilogue();
    }

    // h_rt_temp_dir() -> String (TMPDIR if set and non-empty, else "/tmp")
    {
        a.bind("h_rt_temp_dir");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        hstr(RDI, sTmpdirName);
        a.call("h_rt_io_env_value_cstr");
        std::string fallback = newLbl("xtd_fallback");
        a.test(RAX, RAX);
        a.jcc(E, fallback);
        a.ldrb(R8, Mem::at(RAX, 0));
        a.test(R8, R8);
        a.jcc(E, fallback);
        a.mov(RDI, RAX);
        a.call("h_rt_cstr_to_str");
        epilogue();
        a.bind(fallback);
        hstr(RAX, sSlashTmp);
        epilogue();
    }

    // h_rt_process_id() -> Int
    {
        a.bind("h_rt_process_id");
        a.movImm(RAX, 39);
        a.syscall();
        a.ret();
    }

    // h_rt_read_stdin(RDI=max Int) -> String
    {
        a.bind("h_rt_read_stdin");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        std::string empty = newLbl("xrs_empty");
        std::string loop = newLbl("xrs_loop");
        std::string space = newLbl("xrs_space");
        std::string got = newLbl("xrs_got");
        std::string done = newLbl("xrs_done");
        a.test(RDI, RDI);
        a.jcc(LE, empty);
        St(-8, RDI);  // max
        a.mov(R8, RDI);
        a.movImm(R9, 4096);
        a.cmp(R8, R9);
        a.cmov(B, R9, R8);  // if max < 4096 -> max else 4096
        St(-24, R9);        // cap
        a.mov(RDI, R9);
        a.call("h_rt_alloc");
        St(-16, RAX);  // buf
        a.movImm(R8, 0);
        St(-32, R8);  // total
        a.bind(loop);
        a.mov(R8, Mem::at(RBP, -32));
        a.mov(R9, Mem::at(RBP, -8));
        a.cmp(R8, R9);
        a.jcc(AE, done);
        a.mov(R9, Mem::at(RBP, -24));
        a.cmp(R8, R9);
        a.jcc(B, space);
        // grow cap = min(cap*2, max)
        a.mov(R10, R9);
        a.shlImm(R10, 1);
        a.mov(R11, Mem::at(RBP, -8));
        a.cmp(R10, R11);
        a.cmov(A, R10, R11);
        St(-24, R10);
        a.mov(RDI, Mem::at(RBP, -16));
        a.mov(RSI, R10);
        a.call("h_rt_realloc");
        St(-16, RAX);
        a.bind(space);
        a.xor_(RDI, RDI);
        a.mov(RSI, Mem::at(RBP, -16));
        a.mov(R8, Mem::at(RBP, -32));
        a.add(RSI, R8);
        a.mov(R9, Mem::at(RBP, -24));
        a.mov(RDX, R9);
        a.sub(RDX, R8);
        a.xor_(RAX, RAX);  // read
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(G, got);
        a.jcc(E, done);
        a.neg(RAX);
        a.cmpImm(RAX, 4);
        a.jcc(E, loop);
        a.jmp(done);
        a.bind(got);
        a.mov(R8, Mem::at(RBP, -32));
        a.add(R8, RAX);
        St(-32, R8);
        a.jmp(loop);
        a.bind(done);
        a.mov(RDI, Mem::at(RBP, -16));
        a.mov(RSI, Mem::at(RBP, -32));
        a.call("h_rt_str_from_buf");
        epilogue();
        a.bind(empty);
        a.xor_(RDI, RDI);
        a.xor_(RSI, RSI);
        a.call("h_rt_str_from_buf");
        epilogue();
    }

    // =======================================================================
    // Public: subprocess with inherited stdio (run_inherit)
    // =======================================================================
    {
        a.bind("h_rt_run_inherit");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 128);
        const int S_CMD = -8, S_ARGS = -16, S_CMDCSTR = -24, S_CMDLEN = -32,
                  S_ARGV = -40, S_FALLBACK = -48, S_CAND = -56, S_ENVP = -64,
                  S_FDS = -72, S_PID = -80, S_STATUS = -88, S_ERRBUF = -96,
                  S_NREAD = -104, S_ERRNO = -112;
        St(S_CMD, RDI);
        St(S_ARGS, RSI);
        a.mov(R8, Mem::at(RDI, -8));
        St(S_CMDLEN, R8);
        a.call("h_rt_io_get_envp");
        St(S_ENVP, RAX);
        a.mov(RDI, Mem::at(RBP, S_CMD));
        a.call("h_rt_io_to_cstr");
        St(S_CMDCSTR, RAX);
        a.mov(RDI, Mem::at(RBP, S_CMDCSTR));
        a.mov(RSI, Mem::at(RBP, S_ARGS));
        a.call("h_rt_io_build_argv");
        St(S_ARGV, RAX);
        a.mov(RDI, Mem::at(RBP, S_ARGV));
        a.mov(R8, Mem::at(RBP, S_ARGS));
        a.mov(RSI, Mem::at(R8, 0));
        a.call("h_rt_io_build_shell_argv");
        St(S_FALLBACK, RAX);
        a.mov(RDI, Mem::at(RBP, S_CMDCSTR));
        a.mov(RSI, Mem::at(RBP, S_CMDLEN));
        a.call("h_rt_io_build_candidates");
        St(S_CAND, RAX);
        std::string pipeFail = newLbl("xri_pipefail");
        std::string forkFail = newLbl("xri_forkfail");
        std::string child = newLbl("xri_child");
        std::string readLoop = newLbl("xri_read");
        std::string readPos = newLbl("xri_readpos");
        std::string readDone = newLbl("xri_readdone");
        std::string waitLoop = newLbl("xri_wait");
        std::string waitDone = newLbl("xri_waitdone");
        std::string execOk = newLbl("xri_execok");
        std::string execOther = newLbl("xri_execother");
        std::string signaled = newLbl("xri_sig");
        std::string makeOk = newLbl("xri_makeok");
        std::string ep = newLbl("xri_ret");
        a.lea(RDI, Mem::at(RBP, S_FDS));
        a.movImm(RSI, 0x80000);
        a.movImm(RAX, 293);  // pipe2
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, pipeFail);
        a.movImm(RDI, 17);  // SIGCHLD
        a.xor_(RSI, RSI);
        a.xor_(RDX, RDX);
        a.xor_(R10, R10);
        a.xor_(R8, R8);
        a.movImm(RAX, 56);  // clone
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, forkFail);
        a.jcc(E, child);
        // ---------------- parent ----------------
        St(S_PID, RAX);
        a.mov32(RDI, Mem::at(RBP, S_FDS + 4));
        a.movImm(RAX, 3);
        a.syscall();  // close write end
        a.movImm(R8, 0);
        St(S_NREAD, R8);
        a.bind(readLoop);
        a.mov32(RDI, Mem::at(RBP, S_FDS));
        a.lea(RSI, Mem::at(RBP, S_ERRBUF));
        a.mov(R8, Mem::at(RBP, S_NREAD));
        a.add(RSI, R8);
        a.movImm(RDX, 4);
        a.sub(RDX, R8);
        a.xor_(RAX, RAX);
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(G, readPos);
        a.jcc(E, readDone);
        a.neg(RAX);
        a.cmpImm(RAX, 4);
        a.jcc(E, readLoop);
        a.jmp(readDone);
        a.bind(readPos);
        a.mov(R8, Mem::at(RBP, S_NREAD));
        a.add(R8, RAX);
        St(S_NREAD, R8);
        a.cmpImm(R8, 4);
        a.jcc(B, readLoop);
        a.bind(readDone);
        a.mov32(RDI, Mem::at(RBP, S_FDS));
        a.movImm(RAX, 3);
        a.syscall();  // close read end
        a.bind(waitLoop);
        a.mov(RDI, Mem::at(RBP, S_PID));
        a.lea(RSI, Mem::at(RBP, S_STATUS));
        a.xor_(RDX, RDX);
        a.xor_(R10, R10);
        a.movImm(RAX, 61);  // wait4
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(NS, waitDone);
        a.neg(RAX);
        a.cmpImm(RAX, 4);
        a.jcc(E, waitLoop);
        St(S_ERRNO, RAX);
        hstr(RDI, sWaitPrefix);
        a.mov(RSI, Mem::at(RBP, S_ERRNO));
        a.call("h_rt_io_make_errno1");
        a.jmp(ep);
        a.bind(waitDone);
        a.mov(R8, Mem::at(RBP, S_NREAD));
        a.test(R8, R8);
        a.jcc(E, execOk);
        // exec failed: 4-byte errno was written by the child.
        a.mov32(R8, Mem::at(RBP, S_ERRBUF));
        St(S_ERRNO, R8);
        a.cmpImm(R8, 2);
        a.jcc(NE, execOther);
        hstr(RDI, sCmdNotFound);
        a.mov(RSI, Mem::at(RBP, S_CMD));
        a.call("h_rt_io_make_err2");
        a.jmp(ep);
        a.bind(execOther);
        hstr(RDI, sExecFail);
        a.mov(RSI, Mem::at(RBP, S_CMD));
        a.mov(RDX, Mem::at(RBP, S_ERRNO));
        a.call("h_rt_io_err_errno");
        a.jmp(ep);
        a.bind(execOk);
        a.mov(R9, Mem::at(RBP, S_STATUS));
        a.mov(R11, R9);
        a.andImm(R11, 0x7f);
        a.test(R11, R11);
        a.jcc(NE, signaled);
        a.mov(R8, R9);
        a.shrImm(R8, 8);
        a.andImm(R8, 0xff);
        a.jmp(makeOk);
        a.bind(signaled);
        a.mov(R8, R11);
        a.addImm(R8, 128);
        a.bind(makeOk);
        a.mov(RSI, R8);
        a.movImm(RDI, 0);
        a.call("h_rt_io_make_block");
        a.jmp(ep);
        a.bind(pipeFail);
        a.neg(RAX);
        St(S_ERRNO, RAX);
        hstr(RDI, sPipePrefix);
        a.mov(RSI, Mem::at(RBP, S_ERRNO));
        a.call("h_rt_io_make_errno1");
        a.jmp(ep);
        a.bind(forkFail);
        a.neg(RAX);
        St(S_ERRNO, RAX);
        a.mov32(RDI, Mem::at(RBP, S_FDS));
        a.movImm(RAX, 3);
        a.syscall();
        a.mov32(RDI, Mem::at(RBP, S_FDS + 4));
        a.movImm(RAX, 3);
        a.syscall();
        hstr(RDI, sForkPrefix);
        a.mov(RSI, Mem::at(RBP, S_ERRNO));
        a.call("h_rt_io_make_errno1");
        a.jmp(ep);
        // ---------------- child ----------------
        a.bind(child);
        a.mov32(RDI, Mem::at(RBP, S_FDS));
        a.movImm(RAX, 3);
        a.syscall();  // close read end
        {
            std::string execLoop = newLbl("xri_cexec");
            std::string execNext = newLbl("xri_cnext");
            std::string shellTry = newLbl("xri_cshell");
            std::string fbEnoent = newLbl("xri_cfbenoent");
            std::string recShell = newLbl("xri_crecshell");
            std::string execAllFail = newLbl("xri_cfail");
            std::string haveReport = newLbl("xri_chave");
            a.mov(R12, Mem::at(RBP, S_CAND));
            a.mov(R13, Mem::at(RBP, S_ARGV));
            a.mov(R14, Mem::at(RBP, S_ENVP));
            a.mov(R15, Mem::at(RBP, S_FALLBACK));
            a.xor_(R8, R8);  // recorded non-ENOENT errno
            a.bind(execLoop);
            a.mov(RDI, Mem::at(R12, 0));
            a.test(RDI, RDI);
            a.jcc(E, execAllFail);
            a.mov(RSI, R13);
            a.mov(RDX, R14);
            a.movImm(RAX, 59);
            a.syscall();
            a.mov(R9, RAX);
            a.neg(R9);
            a.cmpImm(R9, 8);  // ENOEXEC -> /bin/sh fallback
            a.jcc(E, shellTry);
            a.cmpImm(R9, 2);
            a.jcc(E, execNext);
            a.mov(R8, R9);
            a.jmp(execNext);
            a.bind(shellTry);
            a.mov(R10, Mem::at(R12, 0));
            a.mov(Mem::at(R15, 8), R10);
            a.mov(RDI, Mem::at(R15, 0));
            a.mov(RSI, R15);
            a.mov(RDX, R14);
            a.movImm(RAX, 59);
            a.syscall();
            a.mov(R9, RAX);
            a.neg(R9);
            a.cmpImm(R9, 2);
            a.jcc(E, fbEnoent);
            a.bind(recShell);
            a.mov(R8, R9);
            a.jmp(execNext);
            a.bind(fbEnoent);
            a.test(R8, R8);
            a.jcc(NE, execNext);
            a.movImm(R8, 8);
            a.bind(execNext);
            a.addImm(R12, 8);
            a.jmp(execLoop);
            a.bind(execAllFail);
            a.test(R8, R8);
            a.jcc(NE, haveReport);
            a.movImm(R8, 2);
            a.bind(haveReport);
            a.mov32(Mem::at(RBP, S_ERRBUF), R8);
            a.mov32(RDI, Mem::at(RBP, S_FDS + 4));
            a.lea(RSI, Mem::at(RBP, S_ERRBUF));
            a.movImm(RDX, 4);
            a.movImm(RAX, 1);
            a.syscall();
            a.mov32(RDI, Mem::at(RBP, S_FDS + 4));
            a.movImm(RAX, 3);
            a.syscall();
            a.movImm(RDI, 127);
            a.movImm(RAX, 231);
            a.syscall();
            a.ud2();
        }
        a.bind(ep);
        epilogue();
    }

    // =======================================================================
    // Public: subprocess with pipes, cwd, stdin and timeout (capture_process)
    // =======================================================================
    {
        a.bind("h_rt_capture_process");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 496);
        const int C_CMD = -8, C_ARGS = -16, C_CWD = -24, C_STDIN = -32, C_TIMEOUT = -40,
                  C_CMDCSTR = -48, C_CMDLEN = -56, C_ARGV = -64, C_FALLBACK = -72,
                  C_CAND = -80, C_ENVP = -88, C_CWDCSTR = -96, C_STDINPTR = -104,
                  C_STDINLEN = -112, C_STDINOFF = -120, C_PID = -128, C_STATUS = -136,
                  C_OUTBUF = -144, C_OUTLEN = -152, C_OUTCAP = -160, C_ERRBUF = -168,
                  C_ERRLEN = -176, C_ERRCAP = -184, C_DEADLINE = -192, C_TIMEDOUT = -200,
                  C_CHANBUF = -208, C_POLL = -240, C_TS = -256, C_ERRNO = -264,
                  C_OUTSTR = -328, C_ERRSTR = -336, F_INR = -320, F_INW = -316,
                  F_OUTR = -312, F_OUTW = -308, F_ERRR = -304, F_ERRW = -300,
                  F_CHANR = -296, F_CHANW = -292, C_SIGSET = -344, C_SIGOLD = -352,
                  C_SIGFLAG = -360, C_SAWEPIPE = -368, C_SIGINFO = -496;
        St(C_CMD, RDI);
        St(C_ARGS, RSI);
        St(C_CWD, RDX);
        St(C_STDIN, RCX);
        St(C_TIMEOUT, R8);
        a.movImm(R8, 0xFFFFFFFFULL);
        for (int off = F_INR; off <= F_CHANW; off += 4) {
            a.mov32(Mem::at(RBP, off), R8);
        }
        a.mov(RDI, Mem::at(RBP, C_CMD));
        a.call("h_rt_io_to_cstr");
        St(C_CMDCSTR, RAX);
        a.mov(R8, Mem::at(RBP, C_CMD));
        a.mov(R8, Mem::at(R8, -8));
        St(C_CMDLEN, R8);
        a.call("h_rt_io_get_envp");
        St(C_ENVP, RAX);
        a.mov(RDI, Mem::at(RBP, C_CMDCSTR));
        a.mov(RSI, Mem::at(RBP, C_ARGS));
        a.call("h_rt_io_build_argv");
        St(C_ARGV, RAX);
        a.mov(RDI, Mem::at(RBP, C_ARGV));
        a.mov(R8, Mem::at(RBP, C_ARGS));
        a.mov(RSI, Mem::at(R8, 0));
        a.call("h_rt_io_build_shell_argv");
        St(C_FALLBACK, RAX);
        a.mov(RDI, Mem::at(RBP, C_CMDCSTR));
        a.mov(RSI, Mem::at(RBP, C_CMDLEN));
        a.call("h_rt_io_build_candidates");
        St(C_CAND, RAX);
        // cwd: empty means inherit
        {
            std::string have = newLbl("xcp_cwdhave");
            std::string done = newLbl("xcp_cwddone");
            a.mov(R8, Mem::at(RBP, C_CWD));
            a.mov(R9, Mem::at(R8, -8));
            a.test(R9, R9);
            a.jcc(NE, have);
            a.movImm(R8, 0);
            St(C_CWDCSTR, R8);
            a.jmp(done);
            a.bind(have);
            a.mov(RDI, R8);
            a.call("h_rt_io_to_cstr");
            St(C_CWDCSTR, RAX);
            a.bind(done);
        }
        a.mov(R8, Mem::at(RBP, C_STDIN));
        St(C_STDINPTR, R8);
        a.mov(R9, Mem::at(R8, -8));
        St(C_STDINLEN, R9);
        a.movImm(R8, 0);
        St(C_STDINOFF, R8);
        // deadline
        {
            std::string none = newLbl("xcp_notimeout");
            std::string done = newLbl("xcp_dldone");
            a.mov(R8, Mem::at(RBP, C_TIMEOUT));
            a.test(R8, R8);
            a.jcc(LE, none);
            a.movImm(RDI, 1);
            a.call("h_rt_io_clock_ns");
            a.mov(R8, RAX);
            a.mov(R9, Mem::at(RBP, C_TIMEOUT));
            a.movImm(R10, 1000000);
            a.imul(R9, R10);
            a.add(R9, R8);
            St(C_DEADLINE, R9);
            a.jmp(done);
            a.bind(none);
            a.movImm(R8, 0);
            St(C_DEADLINE, R8);
            a.bind(done);
        }
        a.movImm(R8, 0);
        St(C_TIMEDOUT, R8);
        St(C_SIGFLAG, R8);
        St(C_SAWEPIPE, R8);

        std::string cleanupPipe = newLbl("xcp_cleanpipe");
        std::string cleanupFork = newLbl("xcp_cleanfork");
        std::string ep = newLbl("xcp_ret");
        auto loadFd = [&](int reg, int off) {
            a.mov32(reg, Mem::at(RBP, off));
            a.movsx32(reg, reg);
        };
        auto closeSlot = [&](int off) {
            std::string skip = newLbl("xcp_cskip");
            loadFd(R8, off);
            a.test(R8, R8);
            a.jcc(S, skip);
            a.mov(RDI, R8);
            a.movImm(RAX, 3);
            a.syscall();
            a.movImm(R8, 0xFFFFFFFFULL);
            a.mov32(Mem::at(RBP, off), R8);
            a.bind(skip);
        };
        auto closeAll = [&]() {
            for (int off = F_INR; off <= F_CHANW; off += 4) closeSlot(off);
        };
        auto killTree = [&]() {
            loadFd(RDI, C_PID);
            a.neg(RDI);
            a.movImm(RSI, 9);
            a.movImm(RAX, 62);  // kill
            a.syscall();
            std::string ok = newLbl("xcp_killok");
            a.test(RAX, RAX);
            a.jcc(NS, ok);
            loadFd(RDI, C_PID);
            a.movImm(RSI, 9);
            a.movImm(RAX, 62);
            a.syscall();
            a.bind(ok);
        };
        auto mkPipe = [&](int off) {
            a.lea(RDI, Mem::at(RBP, off));
            a.movImm(RSI, 0x80000);
            a.movImm(RAX, 293);
            a.syscall();
            std::string ok = newLbl("xcp_pipeok");
            a.test(RAX, RAX);
            a.jcc(NS, ok);
            a.neg(RAX);
            St(C_ERRNO, RAX);
            a.jmp(cleanupPipe);
            a.bind(ok);
        };
        mkPipe(F_INR);
        mkPipe(F_OUTR);
        mkPipe(F_ERRR);
        mkPipe(F_CHANR);

        std::string child = newLbl("xcp_child");
        a.movImm(RDI, 17);
        a.xor_(RSI, RSI);
        a.xor_(RDX, RDX);
        a.xor_(R10, R10);
        a.xor_(R8, R8);
        a.movImm(RAX, 56);
        a.syscall();
        {
            std::string ok = newLbl("xcp_forkok");
            a.test(RAX, RAX);
            a.jcc(NS, ok);
            a.neg(RAX);
            St(C_ERRNO, RAX);
            a.jmp(cleanupFork);
            a.bind(ok);
        }
        a.jcc(E, child);
        // ---------------- parent ----------------
        St(C_PID, RAX);
        {
            // Block SIGPIPE in this thread so that writing to the child's
            // stdin pipe after it closed the read end returns EPIPE instead of
            // killing the process. Restored in the epilogue; the child was
            // forked before the mask change and is unaffected.
            a.movImm(R8, 0x1000);  // SIGPIPE = 13 -> bit 12
            St(C_SIGSET, R8);
            a.xor_(RDI, RDI);  // SIG_BLOCK
            a.lea(RSI, Mem::at(RBP, C_SIGSET));
            a.lea(RDX, Mem::at(RBP, C_SIGOLD));
            a.movImm(R10, 8);
            a.movImm(RAX, 14);  // rt_sigprocmask
            a.syscall();
            std::string failed = newLbl("xcp_sigblockfail");
            a.test(RAX, RAX);
            a.jcc(S, failed);
            a.movImm(R8, 1);
            St(C_SIGFLAG, R8);
            a.bind(failed);
        }
        closeSlot(F_INR);
        closeSlot(F_OUTW);
        closeSlot(F_ERRW);
        closeSlot(F_CHANW);
        // Read child setup report (blocking); 0 bytes = exec succeeded.
        {
            std::string loop = newLbl("xcp_chanloop");
            std::string got = newLbl("xcp_changot");
            std::string done = newLbl("xcp_chandone");
            a.movImm(R8, 0);
            St(C_ERRNO, R8);  // total read (temporary)
            a.bind(loop);
            loadFd(RDI, F_CHANR);
            a.test(RDI, RDI);
            a.jcc(S, done);
            a.lea(RSI, Mem::at(RBP, C_CHANBUF));
            a.mov(R8, Mem::at(RBP, C_ERRNO));
            a.add(RSI, R8);
            a.movImm(RDX, 8);
            a.sub(RDX, R8);
            a.xor_(RAX, RAX);
            a.syscall();
            a.test(RAX, RAX);
            a.jcc(G, got);
            a.jcc(E, done);
            a.neg(RAX);
            a.cmpImm(RAX, 4);
            a.jcc(E, loop);
            a.jmp(done);
            a.bind(got);
            a.mov(R8, Mem::at(RBP, C_ERRNO));
            a.add(R8, RAX);
            St(C_ERRNO, R8);
            a.cmpImm(R8, 8);
            a.jcc(B, loop);
            a.bind(done);
        }
        closeSlot(F_CHANR);
        std::string childErr = newLbl("xcp_childerr");
        {
            std::string after = newLbl("xcp_afterchan");
            a.mov(R8, Mem::at(RBP, C_ERRNO));
            a.test(R8, R8);
            a.jcc(E, after);
            a.jmp(childErr);
            a.bind(after);
        }
        // Output buffers.
        a.movImm(RDI, 4096);
        a.call("h_rt_alloc");
        St(C_OUTBUF, RAX);
        a.movImm(RDI, 4096);
        a.call("h_rt_alloc");
        St(C_ERRBUF, RAX);
        a.movImm(R8, 0);
        St(C_OUTLEN, R8);
        St(C_ERRLEN, R8);
        a.movImm(R9, 4096);
        St(C_OUTCAP, R9);
        St(C_ERRCAP, R9);
        {
            std::string open = newLbl("xcp_stdinopen");
            a.mov(R8, Mem::at(RBP, C_STDINLEN));
            a.test(R8, R8);
            a.jcc(NE, open);
            closeSlot(F_INW);
            a.bind(open);
        }
        // poll events: stdin POLLOUT, stdout/stderr POLLIN
        a.movImm(R10, 4);
        a.strh(R10, Mem::at(RBP, C_POLL + 4));
        a.movImm(R10, 1);
        a.strh(R10, Mem::at(RBP, C_POLL + 12));
        a.strh(R10, Mem::at(RBP, C_POLL + 20));

        std::string pollLoop = newLbl("xcp_poll");
        std::string timeoutReached = newLbl("xcp_timeout");
        std::string pollError = newLbl("xcp_pollerr");
        std::string waitAndFinish = newLbl("xcp_waitfinish");
        std::string finish = newLbl("xcp_finish");
        a.bind(pollLoop);
        loadFd(R8, F_INW);
        a.mov32(Mem::at(RBP, C_POLL), R8);
        loadFd(R8, F_OUTR);
        a.mov32(Mem::at(RBP, C_POLL + 8), R8);
        loadFd(R8, F_ERRR);
        a.mov32(Mem::at(RBP, C_POLL + 16), R8);
        a.xor_(R8, R8);
        a.strh(R8, Mem::at(RBP, C_POLL + 6));
        a.strh(R8, Mem::at(RBP, C_POLL + 14));
        a.strh(R8, Mem::at(RBP, C_POLL + 22));
        {
            std::string noTimeout = newLbl("xcp_notimeout2");
            std::string doPoll = newLbl("xcp_dopoll");
            a.mov(R8, Mem::at(RBP, C_DEADLINE));
            a.test(R8, R8);
            a.jcc(E, noTimeout);
            a.movImm(RDI, 1);
            a.call("h_rt_io_clock_ns");
            a.mov(R9, Mem::at(RBP, C_DEADLINE));
            a.cmp(RAX, R9);
            a.jcc(AE, timeoutReached);
            a.mov(R10, R9);
            a.sub(R10, RAX);  // remaining ns
            a.mov(RAX, R10);
            a.xor_(RDX, RDX);
            a.movImm(R10, 1000000000);
            a.div(R10);
            St(C_TS, RAX);
            St(C_TS + 8, RDX);
            a.lea(RDX, Mem::at(RBP, C_TS));
            a.jmp(doPoll);
            a.bind(noTimeout);
            a.xor_(RDX, RDX);
            a.bind(doPoll);
        }
        a.lea(RDI, Mem::at(RBP, C_POLL));
        a.movImm(RSI, 3);
        a.xor_(R10, R10);
        a.movImm(R8, 8);
        a.movImm(RAX, 271);  // ppoll
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, pollError);
        // ---- stdin writable ----
        {
            std::string inDone = newLbl("xcp_indone");
            std::string inClose = newLbl("xcp_inclose");
            std::string inWrote = newLbl("xcp_inwrote");
            a.ldrh(R9, Mem::at(RBP, C_POLL + 6));
            a.mov(R10, R9);
            a.andImm(R10, 0x1C);
            a.test(R10, R10);
            a.jcc(E, inDone);
            a.mov(R10, R9);
            a.andImm(R10, 4);
            a.test(R10, R10);
            a.jcc(E, inClose);
            loadFd(RDI, F_INW);
            a.test(RDI, RDI);
            a.jcc(S, inDone);
            a.mov(R8, Mem::at(RBP, C_STDINOFF));
            a.mov(R9, Mem::at(RBP, C_STDINLEN));
            a.mov(RDX, R9);
            a.sub(RDX, R8);
            a.movImm(R10, 4096);
            a.cmp(RDX, R10);
            a.cmov(A, RDX, R10);
            a.mov(RSI, Mem::at(RBP, C_STDINPTR));
            a.add(RSI, R8);
            a.movImm(RAX, 1);
            a.syscall();
            a.test(RAX, RAX);
            a.jcc(G, inWrote);
            a.cmpImm(RAX, -32);  // -EPIPE
            std::string notEpipe = newLbl("xcp_notepipe");
            a.jcc(NE, notEpipe);
            a.movImm(R8, 1);
            St(C_SAWEPIPE, R8);
            a.bind(notEpipe);
            a.jmp(inClose);
            a.bind(inWrote);
            a.mov(R8, Mem::at(RBP, C_STDINOFF));
            a.add(R8, RAX);
            St(C_STDINOFF, R8);
            a.mov(R9, Mem::at(RBP, C_STDINLEN));
            a.cmp(R8, R9);
            a.jcc(B, inDone);
            a.bind(inClose);
            closeSlot(F_INW);
            a.bind(inDone);
        }
        // ---- stdout readable ----
        {
            std::string outDone = newLbl("xcp_outdone");
            std::string outSpace = newLbl("xcp_outspace");
            std::string outGot = newLbl("xcp_outgot");
            std::string outEof = newLbl("xcp_outeof");
            a.ldrh(R9, Mem::at(RBP, C_POLL + 14));
            a.mov(R10, R9);
            a.andImm(R10, 0x19);
            a.test(R10, R10);
            a.jcc(E, outDone);
            loadFd(R8, F_OUTR);
            a.test(R8, R8);
            a.jcc(S, outDone);
            a.mov(R9, Mem::at(RBP, C_OUTLEN));
            a.mov(R10, Mem::at(RBP, C_OUTCAP));
            a.mov(R11, R10);
            a.sub(R11, R9);
            a.test(R11, R11);
            a.jcc(NE, outSpace);
            a.add(R10, R10);
            St(C_OUTCAP, R10);
            a.mov(RDI, Mem::at(RBP, C_OUTBUF));
            a.mov(RSI, R10);
            a.call("h_rt_realloc");
            St(C_OUTBUF, RAX);
            a.bind(outSpace);
            loadFd(RDI, F_OUTR);
            a.mov(RSI, Mem::at(RBP, C_OUTBUF));
            a.mov(R9, Mem::at(RBP, C_OUTLEN));
            a.add(RSI, R9);
            a.mov(RDX, Mem::at(RBP, C_OUTCAP));
            a.sub(RDX, R9);
            a.xor_(RAX, RAX);
            a.syscall();
            a.test(RAX, RAX);
            a.jcc(G, outGot);
            a.jcc(E, outEof);
            a.neg(RAX);
            a.cmpImm(RAX, 4);
            a.jcc(E, outDone);
            a.jmp(outEof);
            a.bind(outGot);
            a.mov(R9, Mem::at(RBP, C_OUTLEN));
            a.add(R9, RAX);
            St(C_OUTLEN, R9);
            a.jmp(outDone);
            a.bind(outEof);
            closeSlot(F_OUTR);
            a.bind(outDone);
        }
        // ---- stderr readable ----
        {
            std::string errDone = newLbl("xcp_errdone");
            std::string errSpace = newLbl("xcp_errspace");
            std::string errGot = newLbl("xcp_errgot");
            std::string errEof = newLbl("xcp_erreof");
            a.ldrh(R9, Mem::at(RBP, C_POLL + 22));
            a.mov(R10, R9);
            a.andImm(R10, 0x19);
            a.test(R10, R10);
            a.jcc(E, errDone);
            loadFd(R8, F_ERRR);
            a.test(R8, R8);
            a.jcc(S, errDone);
            a.mov(R9, Mem::at(RBP, C_ERRLEN));
            a.mov(R10, Mem::at(RBP, C_ERRCAP));
            a.mov(R11, R10);
            a.sub(R11, R9);
            a.test(R11, R11);
            a.jcc(NE, errSpace);
            a.add(R10, R10);
            St(C_ERRCAP, R10);
            a.mov(RDI, Mem::at(RBP, C_ERRBUF));
            a.mov(RSI, R10);
            a.call("h_rt_realloc");
            St(C_ERRBUF, RAX);
            a.bind(errSpace);
            loadFd(RDI, F_ERRR);
            a.mov(RSI, Mem::at(RBP, C_ERRBUF));
            a.mov(R9, Mem::at(RBP, C_ERRLEN));
            a.add(RSI, R9);
            a.mov(RDX, Mem::at(RBP, C_ERRCAP));
            a.sub(RDX, R9);
            a.xor_(RAX, RAX);
            a.syscall();
            a.test(RAX, RAX);
            a.jcc(G, errGot);
            a.jcc(E, errEof);
            a.neg(RAX);
            a.cmpImm(RAX, 4);
            a.jcc(E, errDone);
            a.jmp(errEof);
            a.bind(errGot);
            a.mov(R9, Mem::at(RBP, C_ERRLEN));
            a.add(R9, RAX);
            St(C_ERRLEN, R9);
            a.jmp(errDone);
            a.bind(errEof);
            closeSlot(F_ERRR);
            a.bind(errDone);
        }
        // Done when stdin write end and both read ends are closed.
        loadFd(R8, F_INW);
        a.test(R8, R8);
        a.jcc(NS, pollLoop);
        loadFd(R8, F_OUTR);
        a.test(R8, R8);
        a.jcc(NS, pollLoop);
        loadFd(R8, F_ERRR);
        a.test(R8, R8);
        a.jcc(NS, pollLoop);
        a.jmp(waitAndFinish);

        // ---------------- normal completion ----------------
        a.bind(waitAndFinish);
        {
            std::string waitLoop = newLbl("xcp_wait");
            std::string waitDone = newLbl("xcp_waitdone");
            std::string waitSig = newLbl("xcp_waitsig");
            std::string waitHave = newLbl("xcp_waithave");
            a.bind(waitLoop);
            a.mov(RDI, Mem::at(RBP, C_PID));
            a.lea(RSI, Mem::at(RBP, C_STATUS));
            a.xor_(RDX, RDX);
            a.xor_(R10, R10);
            a.movImm(RAX, 61);
            a.syscall();
            a.test(RAX, RAX);
            a.jcc(NS, waitDone);
            a.neg(RAX);
            a.cmpImm(RAX, 4);
            a.jcc(E, waitLoop);
            St(C_ERRNO, RAX);
            closeAll();
            hstr(RDI, sWaitPrefix);
            a.mov(RSI, Mem::at(RBP, C_ERRNO));
            a.call("h_rt_io_make_errno1");
            a.jmp(ep);
            a.bind(waitDone);
            a.mov(R9, Mem::at(RBP, C_STATUS));
            a.mov(R11, R9);
            a.andImm(R11, 0x7f);
            a.test(R11, R11);
            a.jcc(NE, waitSig);
            a.mov(R8, R9);
            a.shrImm(R8, 8);
            a.andImm(R8, 0xff);
            a.jmp(waitHave);
            a.bind(waitSig);
            a.mov(R8, R11);
            a.addImm(R8, 128);
            a.bind(waitHave);
            St(C_STATUS, R8);
            a.movImm(R8, 0);
            St(C_TIMEDOUT, R8);
            a.jmp(finish);
        }

        // ---------------- poll error ----------------
        a.bind(pollError);
        {
            a.neg(RAX);
            St(C_ERRNO, RAX);
            killTree();
            std::string wl = newLbl("xcp_pwait");
            std::string wd = newLbl("xcp_pwaitdone");
            a.bind(wl);
            a.mov(RDI, Mem::at(RBP, C_PID));
            a.lea(RSI, Mem::at(RBP, C_STATUS));
            a.xor_(RDX, RDX);
            a.xor_(R10, R10);
            a.movImm(RAX, 61);
            a.syscall();
            a.test(RAX, RAX);
            a.jcc(NS, wd);
            a.neg(RAX);
            a.cmpImm(RAX, 4);
            a.jcc(E, wl);
            a.bind(wd);
            closeAll();
            hstr(RDI, sPollPrefix);
            a.mov(RSI, Mem::at(RBP, C_ERRNO));
            a.call("h_rt_io_make_errno1");
            a.jmp(ep);
        }

        // ---------------- timeout: SIGKILL + wait + drain ----------------
        a.bind(timeoutReached);
        a.movImm(R8, 1);
        St(C_TIMEDOUT, R8);
        killTree();
        {
            std::string wl = newLbl("xcp_twait");
            std::string wd = newLbl("xcp_twaitdone");
            a.bind(wl);
            a.mov(RDI, Mem::at(RBP, C_PID));
            a.lea(RSI, Mem::at(RBP, C_STATUS));
            a.xor_(RDX, RDX);
            a.xor_(R10, R10);
            a.movImm(RAX, 61);
            a.syscall();
            a.test(RAX, RAX);
            a.jcc(NS, wd);
            a.neg(RAX);
            a.cmpImm(RAX, 4);
            a.jcc(E, wl);
            St(C_ERRNO, RAX);
            closeAll();
            hstr(RDI, sWaitPrefix);
            a.mov(RSI, Mem::at(RBP, C_ERRNO));
            a.call("h_rt_io_make_errno1");
            a.jmp(ep);
            a.bind(wd);
        }
        closeSlot(F_INW);
        {
            auto emitDrain = [&](int bufOff, int lenOff, int capOff, int fdOff) {
                std::string loop = newLbl("xcp_drain");
                std::string space = newLbl("xcp_drainspace");
                std::string got = newLbl("xcp_draingot");
                std::string eof = newLbl("xcp_draineof");
                a.bind(loop);
                a.mov(R9, Mem::at(RBP, lenOff));
                a.mov(R10, Mem::at(RBP, capOff));
                a.mov(R11, R10);
                a.sub(R11, R9);
                a.test(R11, R11);
                a.jcc(NE, space);
                a.add(R10, R10);
                St(capOff, R10);
                a.mov(RDI, Mem::at(RBP, bufOff));
                a.mov(RSI, R10);
                a.call("h_rt_realloc");
                St(bufOff, RAX);
                a.bind(space);
                loadFd(RDI, fdOff);
                a.mov(RSI, Mem::at(RBP, bufOff));
                a.mov(R9, Mem::at(RBP, lenOff));
                a.add(RSI, R9);
                a.mov(RDX, Mem::at(RBP, capOff));
                a.sub(RDX, R9);
                a.xor_(RAX, RAX);
                a.syscall();
                a.test(RAX, RAX);
                a.jcc(G, got);
                a.jcc(E, eof);
                a.neg(RAX);
                a.cmpImm(RAX, 4);
                a.jcc(E, loop);
                a.jmp(eof);
                a.bind(got);
                a.mov(R9, Mem::at(RBP, lenOff));
                a.add(R9, RAX);
                St(lenOff, R9);
                a.jmp(loop);
                a.bind(eof);
                closeSlot(fdOff);
            };
            emitDrain(C_OUTBUF, C_OUTLEN, C_OUTCAP, F_OUTR);
            emitDrain(C_ERRBUF, C_ERRLEN, C_ERRCAP, F_ERRR);
        }
        closeAll();
        a.movImm(R8, 124);
        St(C_STATUS, R8);
        a.movImm(R8, 1);
        St(C_TIMEDOUT, R8);
        a.jmp(finish);

        // ---------------- child ----------------
        a.bind(child);
        a.xor_(RDI, RDI);
        a.xor_(RSI, RSI);
        a.movImm(RAX, 109);  // setpgid(0,0)
        a.syscall();
        closeSlot(F_INW);
        closeSlot(F_OUTR);
        closeSlot(F_ERRR);
        closeSlot(F_CHANR);
        std::string setupFail = newLbl("xcp_setupfail");
        std::string chdirFail = newLbl("xcp_chdirfail");
        std::string writeChan = newLbl("xcp_writechan");
        {
            std::string ready = newLbl("xcp_inready");
            loadFd(R8, F_INR);
            a.test(R8, R8);
            a.jcc(E, ready);
            a.mov(RDI, R8);
            a.xor_(RSI, RSI);
            a.xor_(RDX, RDX);
            a.movImm(RAX, 292);  // dup3
            a.syscall();
            a.test(RAX, RAX);
            a.jcc(NS, ready);
            a.neg(RAX);
            St(C_ERRNO, RAX);
            a.jmp(setupFail);
            a.bind(ready);
            // close original only if it was not 0; check
            loadFd(R8, F_INR);
            a.test(R8, R8);
            std::string skip = newLbl("xcp_incloseok");
            a.jcc(E, skip);
            a.mov(RDI, R8);
            a.movImm(RAX, 3);
            a.syscall();
            a.bind(skip);
        }
        {
            std::string ready = newLbl("xcp_outready");
            loadFd(R8, F_OUTW);
            a.test(R8, R8);
            // if fd == 1 nothing to do
            a.movImm(R9, 1);
            a.cmp(R8, R9);
            a.jcc(E, ready);
            a.mov(RDI, R8);
            a.movImm(RSI, 1);
            a.xor_(RDX, RDX);
            a.movImm(RAX, 292);
            a.syscall();
            a.test(RAX, RAX);
            std::string ok = newLbl("xcp_outdupok");
            a.jcc(NS, ok);
            a.neg(RAX);
            St(C_ERRNO, RAX);
            a.jmp(setupFail);
            a.bind(ok);
            loadFd(RDI, F_OUTW);
            a.movImm(RAX, 3);
            a.syscall();
            a.bind(ready);
        }
        {
            std::string ready = newLbl("xcp_errready");
            loadFd(R8, F_ERRW);
            a.movImm(R9, 2);
            a.cmp(R8, R9);
            a.jcc(E, ready);
            a.mov(RDI, R8);
            a.movImm(RSI, 2);
            a.xor_(RDX, RDX);
            a.movImm(RAX, 292);
            a.syscall();
            a.test(RAX, RAX);
            std::string ok = newLbl("xcp_errdupok");
            a.jcc(NS, ok);
            a.neg(RAX);
            St(C_ERRNO, RAX);
            a.jmp(setupFail);
            a.bind(ok);
            loadFd(RDI, F_ERRW);
            a.movImm(RAX, 3);
            a.syscall();
            a.bind(ready);
        }
        {
            std::string done = newLbl("xcp_chdirdone");
            a.mov(R8, Mem::at(RBP, C_CWDCSTR));
            a.test(R8, R8);
            a.jcc(E, done);
            a.mov(RDI, R8);
            a.movImm(RAX, 80);  // chdir
            a.syscall();
            a.test(RAX, RAX);
            a.jcc(NS, done);
            a.neg(RAX);
            St(C_ERRNO, RAX);
            a.jmp(chdirFail);
            a.bind(done);
        }
        {
            std::string execLoop = newLbl("xcp_cexec");
            std::string execNext = newLbl("xcp_cnext");
            std::string shellTry = newLbl("xcp_cshell");
            std::string fbEnoent = newLbl("xcp_cfbenoent");
            std::string recShell = newLbl("xcp_crecshell");
            std::string execAllFail = newLbl("xcp_cfail");
            std::string haveReport = newLbl("xcp_chave");
            a.mov(R12, Mem::at(RBP, C_CAND));
            a.mov(R13, Mem::at(RBP, C_ARGV));
            a.mov(R14, Mem::at(RBP, C_ENVP));
            a.mov(R15, Mem::at(RBP, C_FALLBACK));
            a.xor_(R8, R8);
            a.bind(execLoop);
            a.mov(RDI, Mem::at(R12, 0));
            a.test(RDI, RDI);
            a.jcc(E, execAllFail);
            a.mov(RSI, R13);
            a.mov(RDX, R14);
            a.movImm(RAX, 59);
            a.syscall();
            a.mov(R9, RAX);
            a.neg(R9);
            a.cmpImm(R9, 8);
            a.jcc(E, shellTry);
            a.cmpImm(R9, 2);
            a.jcc(E, execNext);
            a.mov(R8, R9);
            a.jmp(execNext);
            a.bind(shellTry);
            a.mov(R10, Mem::at(R12, 0));
            a.mov(Mem::at(R15, 8), R10);
            a.mov(RDI, Mem::at(R15, 0));
            a.mov(RSI, R15);
            a.mov(RDX, R14);
            a.movImm(RAX, 59);
            a.syscall();
            a.mov(R9, RAX);
            a.neg(R9);
            a.cmpImm(R9, 2);
            a.jcc(E, fbEnoent);
            a.bind(recShell);
            a.mov(R8, R9);
            a.jmp(execNext);
            a.bind(fbEnoent);
            a.test(R8, R8);
            a.jcc(NE, execNext);
            a.movImm(R8, 8);
            a.bind(execNext);
            a.addImm(R12, 8);
            a.jmp(execLoop);
            a.bind(execAllFail);
            a.test(R8, R8);
            a.jcc(NE, haveReport);
            a.movImm(R8, 2);
            a.bind(haveReport);
            a.movImm(R9, 2);
            a.mov32(Mem::at(RBP, C_CHANBUF), R9);
            a.mov32(Mem::at(RBP, C_CHANBUF + 4), R8);
            a.jmp(writeChan);
        }
        a.bind(setupFail);
        {
            a.movImm(R9, 2);
            a.mov32(Mem::at(RBP, C_CHANBUF), R9);
            a.mov(R8, Mem::at(RBP, C_ERRNO));
            a.mov32(Mem::at(RBP, C_CHANBUF + 4), R8);
            a.jmp(writeChan);
        }
        a.bind(chdirFail);
        {
            a.movImm(R9, 1);
            a.mov32(Mem::at(RBP, C_CHANBUF), R9);
            a.mov(R8, Mem::at(RBP, C_ERRNO));
            a.mov32(Mem::at(RBP, C_CHANBUF + 4), R8);
        }
        a.bind(writeChan);
        loadFd(RDI, F_CHANW);
        a.lea(RSI, Mem::at(RBP, C_CHANBUF));
        a.movImm(RDX, 8);
        a.movImm(RAX, 1);
        a.syscall();
        a.movImm(RDI, 127);
        a.movImm(RAX, 231);
        a.syscall();
        a.ud2();

        // ---------------- parent: child setup failure ----------------
        a.bind(childErr);
        {
            a.mov(R8, Mem::at(RBP, C_ERRNO));  // bytes read into C_CHANBUF
            a.cmpImm(R8, 8);
            std::string have = newLbl("xcp_cerrhave");
            a.jcc(AE, have);
            a.movImm(R9, 2);
            a.mov32(Mem::at(RBP, C_CHANBUF), R9);
            a.mov32(Mem::at(RBP, C_CHANBUF + 4), R9);
            a.bind(have);
            std::string wl = newLbl("xcp_cwait");
            std::string wd = newLbl("xcp_cwaitdone");
            a.bind(wl);
            a.mov(RDI, Mem::at(RBP, C_PID));
            a.lea(RSI, Mem::at(RBP, C_STATUS));
            a.xor_(RDX, RDX);
            a.xor_(R10, R10);
            a.movImm(RAX, 61);
            a.syscall();
            a.test(RAX, RAX);
            a.jcc(NS, wd);
            a.neg(RAX);
            a.cmpImm(RAX, 4);
            a.jcc(E, wl);
            a.bind(wd);
            a.mov32(R8, Mem::at(RBP, C_CHANBUF));      // stage
            a.mov32(R9, Mem::at(RBP, C_CHANBUF + 4));  // errno
            St(C_DEADLINE, R8);
            St(C_ERRNO, R9);
            closeAll();
            std::string ceExec = newLbl("xcp_cexec");
            std::string ceOther = newLbl("xcp_ceother");
            a.mov(R8, Mem::at(RBP, C_DEADLINE));
            a.cmpImm(R8, 1);
            a.jcc(NE, ceExec);
            hstr(RDI, sChdirFail);
            a.mov(RSI, Mem::at(RBP, C_CWD));
            a.mov(RDX, Mem::at(RBP, C_ERRNO));
            a.call("h_rt_io_err_errno");
            a.jmp(ep);
            a.bind(ceExec);
            a.mov(R8, Mem::at(RBP, C_ERRNO));
            a.cmpImm(R8, 2);
            a.jcc(NE, ceOther);
            hstr(RDI, sCmdNotFound);
            a.mov(RSI, Mem::at(RBP, C_CMD));
            a.call("h_rt_io_make_err2");
            a.jmp(ep);
            a.bind(ceOther);
            hstr(RDI, sExecFail);
            a.mov(RSI, Mem::at(RBP, C_CMD));
            a.mov(RDX, Mem::at(RBP, C_ERRNO));
            a.call("h_rt_io_err_errno");
            a.jmp(ep);
        }

        // ---------------- finish: wrap ProcessOutput in Ok ----------------
        a.bind(finish);
        {
            a.mov(RDI, Mem::at(RBP, C_OUTBUF));
            a.mov(RSI, Mem::at(RBP, C_OUTLEN));
            a.call("h_rt_str_from_buf");
            St(C_OUTSTR, RAX);
            a.mov(RDI, Mem::at(RBP, C_ERRBUF));
            a.mov(RSI, Mem::at(RBP, C_ERRLEN));
            a.call("h_rt_str_from_buf");
            St(C_ERRSTR, RAX);
            a.movImm(RDI, 32);
            a.call("h_rt_alloc");
            a.mov(R8, Mem::at(RBP, C_STATUS));
            a.mov(Mem::at(RAX, 0), R8);
            a.mov(R8, Mem::at(RBP, C_OUTSTR));
            a.mov(Mem::at(RAX, 8), R8);
            a.mov(R8, Mem::at(RBP, C_ERRSTR));
            a.mov(Mem::at(RAX, 16), R8);
            a.mov(R8, Mem::at(RBP, C_TIMEDOUT));
            a.strb(R8, RAX, 24);
            a.mov(RSI, RAX);
            a.movImm(RDI, 0);
            a.call("h_rt_io_make_block");
            a.jmp(ep);
        }

        // ---------------- shared error paths ----------------
        a.bind(cleanupPipe);
        closeAll();
        hstr(RDI, sPipePrefix);
        a.mov(RSI, Mem::at(RBP, C_ERRNO));
        a.call("h_rt_io_make_errno1");
        a.jmp(ep);

        a.bind(cleanupFork);
        closeAll();
        hstr(RDI, sForkPrefix);
        a.mov(RSI, Mem::at(RBP, C_ERRNO));
        a.call("h_rt_io_make_errno1");
        a.jmp(ep);

        a.bind(ep);
        St(C_ERRNO, RAX);  // preserve the Result across the signal-mask calls
        {
            std::string skip = newLbl("xcp_sigskip");
            std::string skipRestore = newLbl("xcp_sigrestore");
            a.mov(R8, Mem::at(RBP, C_SIGFLAG));
            a.test(R8, R8);
            a.jcc(E, skip);
            a.mov(R9, Mem::at(RBP, C_SAWEPIPE));
            a.test(R9, R9);
            a.jcc(E, skipRestore);
            a.mov(R10, Mem::at(RBP, C_SIGOLD));
            a.mov(R11, R10);
            a.andImm(R11, 0x1000);
            a.test(R11, R11);
            a.jcc(NE, skipRestore);
            a.movImm(R8, 0);
            St(C_TS, R8);
            St(C_TS + 8, R8);
            a.lea(RDI, Mem::at(RBP, C_SIGSET));
            a.lea(RSI, Mem::at(RBP, C_SIGINFO));
            a.lea(RDX, Mem::at(RBP, C_TS));
            a.movImm(R10, 8);
            a.movImm(RAX, 128);  // rt_sigtimedwait
            a.syscall();
            a.bind(skipRestore);
            a.movImm(RDI, 2);  // SIG_SETMASK
            a.lea(RSI, Mem::at(RBP, C_SIGOLD));
            a.xor_(RDX, RDX);
            a.movImm(R10, 8);
            a.movImm(RAX, 14);
            a.syscall();
            a.bind(skip);
        }
        a.mov(RAX, Mem::at(RBP, C_ERRNO));
        epilogue();
    }
}

void emitX64IoRuntime(Asm& a, X64Target target, const X64RuntimeHooks& hooks) {
    using namespace x64;
    auto St = [&](int off, int reg) { a.mov(Mem::at(RBP, off), reg); };
    auto epilogue = [&]() {
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    };

    // ------------------------------------------------------------------
    // h_rt_realloc(RDI=old ptr, RSI=newsize) -> RAX=new ptr.
    // Allocates a new block (h_rt_alloc; OOM panics) and copies the payload
    // bytes (the smaller of the old/new total minus the 16-byte header).
    // A null old pointer just allocates.
    // With a custom global allocator (SPEC §14.7), blocks allocated by the
    // hook (header tag 1) are resized as alloc-new + copy + dealloc-old: the
    // payload is copied and the old block is released through the user
    // dealloc hook with the exact size previously passed to alloc. Blocks
    // from the bootstrap bump allocator (tag 0) take the default copy path
    // and are never handed to the user dealloc hook.
    // ------------------------------------------------------------------
    {
        std::string lNoOld = a.newLabel("re_noold");
        std::string lDone = a.newLabel("re_done");
        std::string lLoop = a.newLabel("re_loop");
        std::string lCopied = a.newLabel("re_copied");
        std::string lBump = a.newLabel("re_bump");
        a.bind("h_rt_realloc");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        a.test(RDI, RDI);
        a.jcc(E, lNoOld);
        St(-8, RDI);  // old
        a.mov(R8, Mem::at(RDI, -8));
        St(-16, R8);  // old total
        if (hooks.customAllocator) {
            std::string lCLoop = a.newLabel("re_custom_loop");
            std::string lCCopied = a.newLabel("re_custom_copied");
            std::string lCDone = a.newLabel("re_custom_done");
            a.movSymbol(R9, "h_alloc_ready");
            a.test(R9, R9);
            a.jcc(E, lBump);
            a.mov(R8, Mem::at(RDI, -16));  // header tag (0 = bump block)
            a.test(R8, R8);
            a.jcc(E, lBump);
            a.mov(RDI, RSI);
            a.call("h_rt_alloc");
            St(-24, RAX);  // new ptr
            a.mov(R9, Mem::at(RAX, -8));  // new total
            a.mov(R8, Mem::at(RBP, -16));
            a.cmp(R8, R9);
            a.cmov(A, R8, R9);  // R8 = min(oldTotal, newTotal)
            a.subImm(R8, 16);   // payload bytes to copy
            a.test(R8, R8);
            a.jcc(LE, lCDone);
            a.mov(RSI, Mem::at(RBP, -8));
            a.mov(RDI, Mem::at(RBP, -24));
            a.bind(lCLoop);
            a.mov(RAX, Mem::at(RSI, 0));
            a.mov(Mem::at(RDI, 0), RAX);
            a.subImm(R8, 8);
            a.jcc(LE, lCCopied);
            a.addImm(RSI, 8);
            a.addImm(RDI, 8);
            a.jmp(lCLoop);
            a.bind(lCCopied);
            a.bind(lCDone);
            // Release the old block through the user dealloc hook: pass the
            // chunk pointer (payload - 16) and the size previously passed to
            // alloc (the block total).
            a.movSymbol(RDI, "h_alloc_self");
            a.mov(RSI, Mem::at(RBP, -8));
            a.subImm(RSI, 16);
            a.mov(RDX, Mem::at(RBP, -16));
            a.call(hooks.allocatorDealloc);
            a.mov(RAX, Mem::at(RBP, -24));
            epilogue();
            a.bind(lBump);
        }
        a.mov(RDI, RSI);
        a.call("h_rt_alloc");
        St(-24, RAX);  // new ptr
        a.mov(R9, Mem::at(RAX, -8));  // new total
        a.mov(R8, Mem::at(RBP, -16));
        a.cmp(R8, R9);
        a.cmov(A, R8, R9);  // R8 = min(oldTotal, newTotal)
        a.subImm(R8, 16);   // payload bytes to copy
        a.test(R8, R8);
        a.jcc(LE, lDone);
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RDI, Mem::at(RBP, -24));
        a.bind(lLoop);
        a.mov(RAX, Mem::at(RSI, 0));
        a.mov(Mem::at(RDI, 0), RAX);
        a.subImm(R8, 8);
        a.jcc(LE, lCopied);
        a.addImm(RSI, 8);
        a.addImm(RDI, 8);
        a.jmp(lLoop);
        a.bind(lCopied);
        a.bind(lDone);
        a.mov(RAX, Mem::at(RBP, -24));
        epilogue();
        a.bind(lNoOld);
        a.mov(RDI, RSI);
        a.call("h_rt_alloc");
        epilogue();
    }

    // ------------------------------------------------------------------
    // Internal helpers
    // ------------------------------------------------------------------

    // h_rt_io_make_block(RDI=tag, RSI=payload) -> RAX = 16-byte block
    {
        a.bind("h_rt_io_make_block");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        St(-8, RDI);
        St(-16, RSI);
        a.movImm(RDI, 16);
        a.call("h_rt_alloc");
        a.mov(R8, Mem::at(RBP, -8));
        a.mov(Mem::at(RAX, 0), R8);
        a.mov(R8, Mem::at(RBP, -16));
        a.mov(Mem::at(RAX, 8), R8);
        epilogue();
    }

    // h_rt_io_make_err1(RDI=msg String) -> Result Err(msg)
    {
        a.bind("h_rt_io_make_err1");
        a.mov(RSI, RDI);
        a.movImm(RDI, 1);
        a.jmp("h_rt_io_make_block");
    }

    // h_rt_io_make_err2(RDI=prefix String, RSI=arg String) -> Result Err(prefix+arg)
    {
        a.bind("h_rt_io_make_err2");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        St(-8, RDI);
        St(-16, RSI);
        a.mov(RSI, Mem::at(RBP, -16));
        a.mov(RDI, Mem::at(RBP, -8));
        a.call("h_rt_str_concat");
        a.mov(RSI, RAX);
        a.movImm(RDI, 1);
        a.call("h_rt_io_make_block");
        epilogue();
    }

    // h_rt_io_err_num(RDI=prefix String, RSI=Int) -> Result Err(prefix+decimal(x))
    {
        a.bind("h_rt_io_err_num");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        St(-8, RDI);
        a.mov(RDI, RSI);
        a.call("h_rt_i64_to_str");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, -8));
        a.call("h_rt_str_concat");
        a.mov(RSI, RAX);
        a.movImm(RDI, 1);
        a.call("h_rt_io_make_block");
        epilogue();
    }

    // h_rt_io_to_cstr(RDI=String) -> RAX = heap char* with trailing NUL
    {
        const int S_SRC = -8, S_LEN = -16, S_DST = -24, S_I = -32;
        std::string lLoop = a.newLabel("c2s_loop");
        std::string lDone = a.newLabel("c2s_done");
        a.bind("h_rt_io_to_cstr");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        St(S_SRC, RDI);
        a.mov(R8, Mem::at(RDI, -8));
        St(S_LEN, R8);
        a.mov(RDI, R8);
        a.inc(RDI);
        a.call("h_rt_alloc");
        St(S_DST, RAX);
        a.movImm(R8, 0);
        St(S_I, R8);
        a.bind(lLoop);
        a.mov(R8, Mem::at(RBP, S_I));
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.cmp(R8, R9);
        a.jcc(AE, lDone);
        a.mov(R10, Mem::at(RBP, S_SRC));
        a.add(R10, R8);
        a.ldrb(R11, R10, 0);
        a.mov(R10, Mem::at(RBP, S_DST));
        a.add(R10, R8);
        a.strb(R11, R10, 0);
        a.inc(R8);
        St(S_I, R8);
        a.jmp(lLoop);
        a.bind(lDone);
        a.mov(R10, Mem::at(RBP, S_DST));
        a.mov(R8, Mem::at(RBP, S_LEN));
        a.add(R10, R8);
        a.movImm(R11, 0);
        a.strb(R11, R10, 0);
        a.mov(RAX, Mem::at(RBP, S_DST));
        epilogue();
    }

    if (target == X64Target::Windows) {
        emitX64WinIoRuntime(a);
        return;
    }

    // Static data: H strings (len header + bytes + NUL) and globals.
    const std::string sPath = a.addString("PATH");
    const std::string sDefaultPath = a.addString("/bin:/usr/bin");
    const std::string sReadOpen = a.addString("cannot open file: ");
    const std::string sReadFail = a.addString("failed to read file: ");
    const std::string sWriteOpen = a.addString("cannot open file for writing: ");
    const std::string sWriteFail = a.addString("failed to write file: ");
    const std::string sPipeErr = a.addString("pipe: ");
    const std::string sForkErr = a.addString("fork: ");
    const std::string sShell = a.addString("/bin/sh");
    const std::string sUnknownErr = a.addString("Unknown error ");
    const std::string sExitPrefix = a.addString("command failed with exit code ");
    const std::string sSigPrefix = a.addString("command failed with signal ");
    const std::string sCmdFailed = a.addString("command failed");
    const std::string sErrPerm = a.addString("Operation not permitted");
    const std::string sErrNoent = a.addString("No such file or directory");
    const std::string sErrBadf = a.addString("Bad file descriptor");
    const std::string sErrAgain = a.addString("Resource temporarily unavailable");
    const std::string sErrNomem = a.addString("Cannot allocate memory");
    const std::string sErrAcces = a.addString("Permission denied");
    const std::string sErrInval = a.addString("Invalid argument");
    const std::string sErrNfile = a.addString("Too many open files in system");
    const std::string sErrMfile = a.addString("Too many open files");
    const std::string sErrNosys = a.addString("Function not implemented");
    const std::string sErrExist = a.addString("File exists");
    const std::string sErrNotdir = a.addString("Not a directory");
    const std::string sErrIsdir = a.addString("Is a directory");
    const std::string sErrNospc = a.addString("No space left on device");
    const std::string sErrRofs = a.addString("Read-only file system");
    const std::string sErrNametoolong = a.addString("File name too long");
    const std::string sErrNotempty = a.addString("Directory not empty");
    const std::string sErrLoop = a.addString("Too many levels of symbolic links");
    const std::string sErrRange = a.addString("Numerical result out of range");
    const std::string sErrBusy = a.addString("Device or resource busy");
    const std::string sErrFault = a.addString("Bad address");
    a.addGlobal("h_io_envp", 0);
    a.addGlobal("h_io_empty_envp", 0);
    a.addGlobal("h_io_clock_start_ns", 0);

    auto hstr = [&](int reg, const std::string& header) {
        a.movAbs(reg, header);
        a.addImm(reg, 8);
    };

    // h_rt_io_get_envp() -> RAX = envp (lazy derivation from h_argc/h_argv)
    {
        std::string lHave = a.newLabel("ge_have");
        std::string lEmpty = a.newLabel("ge_empty");
        a.bind("h_rt_io_get_envp");
        a.movSymbol(RAX, "h_io_envp");
        a.test(RAX, RAX);
        a.jcc(NE, lHave);
        a.movSymbol(R8, "h_argc");
        a.movSymbol(R9, "h_argv");
        a.test(R9, R9);
        a.jcc(E, lEmpty);
        a.addImm(R8, 1);
        a.shlImm(R8, 3);
        a.add(R8, R9);
        a.mov(RAX, R8);
        a.movSymbolStore("h_io_envp", RAX);
        a.jmp(lHave);
        a.bind(lHave);
        a.ret();
        a.bind(lEmpty);
        a.movAbs(RAX, "h_io_empty_envp");
        a.ret();
    }

    // h_rt_io_env_value_cstr(RDI=name C string) -> RAX = value C string or 0
    {
        const int S_NAME = -8, S_CUR = -16, S_ENTRY = -24, S_I = -32;
        std::string lLoop = a.newLabel("ev_loop");
        std::string lCmp = a.newLabel("ev_cmp");
        std::string lEq = a.newLabel("ev_eq");
        std::string lNext = a.newLabel("ev_next");
        std::string lNone = a.newLabel("ev_none");
        a.bind("h_rt_io_env_value_cstr");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        St(S_NAME, RDI);
        a.call("h_rt_io_get_envp");
        St(S_CUR, RAX);
        a.bind(lLoop);
        a.mov(R8, Mem::at(RBP, S_CUR));
        a.mov(R9, Mem::at(R8, 0));
        a.test(R9, R9);
        a.jcc(E, lNone);
        St(S_ENTRY, R9);
        a.movImm(R10, 0);
        St(S_I, R10);
        a.bind(lCmp);
        a.mov(R10, Mem::at(RBP, S_I));
        a.mov(R8, Mem::at(RBP, S_NAME));
        a.add(R8, R10);
        a.ldrb(R11, R8, 0);
        a.test(R11, R11);
        a.jcc(E, lEq);
        a.mov(R9, Mem::at(RBP, S_ENTRY));
        a.add(R9, R10);
        a.ldrb(RAX, R9, 0);
        a.cmp(R11, RAX);
        a.jcc(NE, lNext);
        a.inc(R10);
        St(S_I, R10);
        a.jmp(lCmp);
        a.bind(lEq);
        a.mov(R10, Mem::at(RBP, S_I));
        a.mov(R9, Mem::at(RBP, S_ENTRY));
        a.add(R9, R10);
        a.ldrb(RAX, R9, 0);
        a.cmpImm(RAX, 61);  // '='
        a.jcc(NE, lNext);
        a.mov(RAX, R9);
        a.addImm(RAX, 1);
        epilogue();
        a.bind(lNext);
        a.mov(R8, Mem::at(RBP, S_CUR));
        a.addImm(R8, 8);
        St(S_CUR, R8);
        a.jmp(lLoop);
        a.bind(lNone);
        a.xor_(RAX, RAX);
        epilogue();
    }

    // h_rt_io_build_candidates(RDI=cmd C string, RSI=cmdLen) -> RAX = NULL-
    // terminated char* array of execve candidate paths (PATH search).
    {
        const int S_CMD = -8, S_LEN = -16, S_PATH = -24, S_COUNT = -32, S_ARR = -40,
                  S_OUT = -48, S_CUR = -56, S_COMPLEN = -64, S_NEXT = -72,
                  S_CAND = -88;
        std::string lSlashLoop = a.newLabel("bc_slash");
        std::string lHasSlash = a.newLabel("bc_hasslash");
        std::string lNoSlash = a.newLabel("bc_noslash");
        std::string lDone = a.newLabel("bc_done");
        std::string lPathOk = a.newLabel("bc_pathok");
        std::string lCntLoop = a.newLabel("bc_cnt");
        std::string lCntNext = a.newLabel("bc_cntnext");
        std::string lCntDone = a.newLabel("bc_cntdone");
        std::string lCompLoop = a.newLabel("bc_comp");
        std::string lScanLoop = a.newLabel("bc_scan");
        std::string lScanEnd = a.newLabel("bc_scanend");
        std::string lHaveLen = a.newLabel("bc_havelen");
        std::string lCopyComp = a.newLabel("bc_copycomp");
        std::string lCopyCompLoop = a.newLabel("bc_copycomploop");
        std::string lCopyCompDone = a.newLabel("bc_copycompdone");
        std::string lCopySep = a.newLabel("bc_copysep");
        std::string lCmdCopyLoop = a.newLabel("bc_cmdloop");
        std::string lCmdCopyDone = a.newLabel("bc_cmddone");
        std::string lCompDone = a.newLabel("bc_compdone");
        a.bind("h_rt_io_build_candidates");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 112);
        St(S_CMD, RDI);
        St(S_LEN, RSI);
        a.movImm(R8, 0);
        a.bind(lSlashLoop);
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.cmp(R8, R9);
        a.jcc(AE, lNoSlash);
        a.mov(R10, Mem::at(RBP, S_CMD));
        a.add(R10, R8);
        a.ldrb(R11, R10, 0);
        a.cmpImm(R11, 47);  // '/'
        a.jcc(E, lHasSlash);
        a.inc(R8);
        a.jmp(lSlashLoop);
        a.bind(lHasSlash);
        a.movImm(RDI, 16);
        a.call("h_rt_alloc");
        a.mov(R8, Mem::at(RBP, S_CMD));
        a.mov(Mem::at(RAX, 0), R8);
        a.movImm(R8, 0);
        a.mov(Mem::at(RAX, 8), R8);
        a.jmp(lDone);
        a.bind(lNoSlash);
        hstr(RDI, sPath);
        a.call("h_rt_io_env_value_cstr");
        a.test(RAX, RAX);
        a.jcc(NE, lPathOk);
        hstr(RAX, sDefaultPath);
        a.bind(lPathOk);
        St(S_PATH, RAX);
        // Count ':'-separated components.
        a.movImm(R8, 1);
        a.mov(R9, RAX);
        a.bind(lCntLoop);
        a.ldrb(R10, R9, 0);
        a.test(R10, R10);
        a.jcc(E, lCntDone);
        a.cmpImm(R10, 58);  // ':'
        a.jcc(NE, lCntNext);
        a.inc(R8);
        a.bind(lCntNext);
        a.inc(R9);
        a.jmp(lCntLoop);
        a.bind(lCntDone);
        St(S_COUNT, R8);
        a.mov(RDI, R8);
        a.addImm(RDI, 1);
        a.shlImm(RDI, 3);
        a.call("h_rt_alloc");
        St(S_ARR, RAX);
        a.movImm(R8, 0);
        St(S_OUT, R8);
        a.mov(R8, Mem::at(RBP, S_PATH));
        St(S_CUR, R8);
        a.bind(lCompLoop);
        a.mov(R8, Mem::at(RBP, S_CUR));
        a.bind(lScanLoop);
        a.ldrb(R9, R8, 0);
        a.test(R9, R9);
        a.jcc(E, lScanEnd);
        a.cmpImm(R9, 58);  // ':'
        a.jcc(E, lScanEnd);
        a.inc(R8);
        a.jmp(lScanLoop);
        a.bind(lScanEnd);
        a.mov(R10, Mem::at(RBP, S_CUR));
        a.mov(R11, R8);
        a.sub(R11, R10);  // compLen
        St(S_COMPLEN, R11);
        St(S_NEXT, R8);
        a.test(R11, R11);
        a.jcc(NE, lHaveLen);
        a.movImm(R11, 1);
        a.bind(lHaveLen);
        a.mov(RDI, R11);
        a.addImm(RDI, 1);
        a.mov(RDX, Mem::at(RBP, S_LEN));
        a.add(RDI, RDX);
        a.call("h_rt_alloc");
        St(S_CAND, RAX);
        a.mov(R9, Mem::at(RBP, S_CUR));
        a.mov(R10, Mem::at(RBP, S_COMPLEN));
        a.test(R10, R10);
        a.jcc(NE, lCopyComp);
        // Empty component -> ".".
        a.movImm(R11, 46);
        a.strb(R11, RAX, 0);
        a.addImm(RAX, 1);
        a.jmp(lCopySep);
        a.bind(lCopyComp);
        a.mov(R11, RAX);  // dst
        a.movImm(R8, 0);
        a.bind(lCopyCompLoop);
        a.cmp(R8, R10);
        a.jcc(AE, lCopyCompDone);
        a.mov(RSI, R9);
        a.add(RSI, R8);
        a.ldrb(RAX, RSI, 0);
        a.mov(RSI, R11);
        a.add(RSI, R8);
        a.strb(RAX, RSI, 0);
        a.inc(R8);
        a.jmp(lCopyCompLoop);
        a.bind(lCopyCompDone);
        a.mov(RAX, R11);
        a.add(RAX, R10);
        a.bind(lCopySep);
        a.movImm(R11, 47);
        a.strb(R11, RAX, 0);
        a.inc(RAX);
        // Append the command bytes.
        a.mov(R9, Mem::at(RBP, S_CMD));
        a.mov(R10, Mem::at(RBP, S_LEN));
        a.movImm(R8, 0);
        a.bind(lCmdCopyLoop);
        a.cmp(R8, R10);
        a.jcc(AE, lCmdCopyDone);
        a.mov(RSI, R9);
        a.add(RSI, R8);
        a.ldrb(R11, RSI, 0);
        a.mov(RSI, RAX);
        a.add(RSI, R8);
        a.strb(R11, RSI, 0);
        a.inc(R8);
        a.jmp(lCmdCopyLoop);
        a.bind(lCmdCopyDone);
        a.add(RAX, R10);
        a.movImm(R11, 0);
        a.strb(R11, RAX, 0);
        a.mov(R8, Mem::at(RBP, S_ARR));
        a.mov(R9, Mem::at(RBP, S_OUT));
        a.mov(R10, Mem::at(RBP, S_CAND));
        a.mov(Mem::indexed(R8, R9, 8, 0), R10);
        a.inc(R9);
        St(S_OUT, R9);
        a.mov(R8, Mem::at(RBP, S_NEXT));
        a.ldrb(R9, R8, 0);
        a.test(R9, R9);
        a.jcc(E, lCompDone);
        a.inc(R8);
        St(S_CUR, R8);
        a.jmp(lCompLoop);
        a.bind(lCompDone);
        a.mov(R8, Mem::at(RBP, S_ARR));
        a.mov(R9, Mem::at(RBP, S_OUT));
        a.movImm(R10, 0);
        a.mov(Mem::indexed(R8, R9, 8, 0), R10);
        a.mov(RAX, R8);
        a.bind(lDone);
        epilogue();
    }

    // h_rt_io_errno_str(RDI=positive errno) -> RAX = H String (glibc text)
    {
        struct ErrEnt {
            int code;
            const std::string* text;
        };
        ErrEnt ents[] = {
            {1, &sErrPerm},   {2, &sErrNoent},  {9, &sErrBadf},   {11, &sErrAgain},
            {12, &sErrNomem}, {13, &sErrAcces}, {14, &sErrFault}, {16, &sErrBusy},
            {17, &sErrExist}, {20, &sErrNotdir}, {21, &sErrIsdir}, {22, &sErrInval},
            {23, &sErrNfile}, {24, &sErrMfile},  {28, &sErrNospc}, {30, &sErrRofs},
            {34, &sErrRange}, {36, &sErrNametoolong}, {38, &sErrNosys},
            {39, &sErrNotempty}, {40, &sErrLoop},
        };
        std::string lDone = a.newLabel("ees_done");
        a.bind("h_rt_io_errno_str");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        St(-8, RDI);
        for (const auto& e : ents) {
            std::string lNext = a.newLabel("ees_next");
            a.cmpImm(RDI, e.code);
            a.jcc(NE, lNext);
            hstr(RAX, *e.text);
            a.jmp(lDone);
            a.bind(lNext);
        }
        a.mov(RDI, Mem::at(RBP, -8));
        a.call("h_rt_i64_to_str");
        a.mov(RSI, RAX);
        hstr(RDI, sUnknownErr);
        a.call("h_rt_str_concat");
        a.bind(lDone);
        epilogue();
    }

    // h_rt_io_clock_ms(RDI=clockid) -> RAX = ms since clock epoch (0 on error)
    {
        std::string lErr = a.newLabel("ck_err");
        a.bind("h_rt_io_clock_ms");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        a.lea(RSI, Mem::at(RBP, -16));
        a.movImm(RAX, 228);  // clock_gettime
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, lErr);
        a.mov(R8, Mem::at(RBP, -16));  // tv_sec
        a.mov(R9, Mem::at(RBP, -8));   // tv_nsec
        a.movImm(R10, 1000);
        a.imul(R8, R10);
        a.mov(RAX, R9);
        a.xor_(RDX, RDX);
        a.movImm(R10, 1000000);
        a.div(R10);
        a.add(RAX, R8);
        epilogue();
        a.bind(lErr);
        a.xor_(RAX, RAX);
        epilogue();
    }

    // h_rt_io_clock_ns(RDI=clockid) -> RAX = ns since clock epoch (0 on error)
    {
        std::string lErr = a.newLabel("ckn_err");
        a.bind("h_rt_io_clock_ns");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        a.lea(RSI, Mem::at(RBP, -16));
        a.movImm(RAX, 228);  // clock_gettime
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, lErr);
        a.mov(R8, Mem::at(RBP, -16));  // tv_sec
        a.mov(R9, Mem::at(RBP, -8));   // tv_nsec
        a.movImm(R10, 1000000000ULL);
        a.imul(R8, R10);
        a.add(R8, R9);
        a.mov(RAX, R8);
        epilogue();
        a.bind(lErr);
        a.xor_(RAX, RAX);
        epilogue();
    }

    // ------------------------------------------------------------------
    // Public: environment
    // ------------------------------------------------------------------

    // h_rt_env(RDI=name String) -> RAX = Option<String>
    {
        const int S_NAME = -8, S_NAMELEN = -16, S_CUR = -24, S_ENTRY = -32, S_I = -40;
        std::string lLoop = a.newLabel("env_loop");
        std::string lCmp = a.newLabel("env_cmp");
        std::string lEq = a.newLabel("env_eq");
        std::string lNext = a.newLabel("env_next");
        std::string lNone = a.newLabel("env_none");
        a.bind("h_rt_env");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        St(S_NAME, RDI);
        a.mov(R8, Mem::at(RDI, -8));
        St(S_NAMELEN, R8);
        a.call("h_rt_io_get_envp");
        St(S_CUR, RAX);
        a.bind(lLoop);
        a.mov(R8, Mem::at(RBP, S_CUR));
        a.mov(R9, Mem::at(R8, 0));
        a.test(R9, R9);
        a.jcc(E, lNone);
        St(S_ENTRY, R9);
        a.movImm(R10, 0);
        St(S_I, R10);
        a.bind(lCmp);
        a.mov(R10, Mem::at(RBP, S_I));
        a.mov(R11, Mem::at(RBP, S_NAMELEN));
        a.cmp(R10, R11);
        a.jcc(AE, lEq);
        a.mov(R8, Mem::at(RBP, S_NAME));
        a.add(R8, R10);
        a.ldrb(R9, R8, 0);
        a.mov(R8, Mem::at(RBP, S_ENTRY));
        a.add(R8, R10);
        a.ldrb(RAX, R8, 0);
        a.cmp(R9, RAX);
        a.jcc(NE, lNext);
        a.inc(R10);
        St(S_I, R10);
        a.jmp(lCmp);
        a.bind(lEq);
        a.mov(R10, Mem::at(RBP, S_I));
        a.mov(R8, Mem::at(RBP, S_ENTRY));
        a.add(R8, R10);
        a.ldrb(RAX, R8, 0);
        a.cmpImm(RAX, 61);  // '='
        a.jcc(NE, lNext);
        a.mov(RDI, R8);
        a.addImm(RDI, 1);
        a.call("h_rt_cstr_to_str");
        a.mov(RSI, RAX);
        a.movImm(RDI, 0);  // Some
        a.call("h_rt_io_make_block");
        epilogue();
        a.bind(lNext);
        a.mov(R8, Mem::at(RBP, S_CUR));
        a.addImm(R8, 8);
        St(S_CUR, R8);
        a.jmp(lLoop);
        a.bind(lNone);
        a.movImm(RDI, 1);  // None
        a.movImm(RSI, 0);
        a.call("h_rt_io_make_block");
        epilogue();
    }

    // h_rt_init_env(RDI=argc, RSI=argv): explicit startup init.
    {
        std::string lClear = a.newLabel("ie_clear");
        a.bind("h_rt_init_env");
        a.movSymbolStore("h_argc", RDI);
        a.movSymbolStore("h_argv", RSI);
        a.test(RSI, RSI);
        a.jcc(E, lClear);
        a.addImm(RDI, 1);
        a.shlImm(RDI, 3);
        a.add(RDI, RSI);
        a.movSymbolStore("h_io_envp", RDI);
        a.ret();
        a.bind(lClear);
        a.movImm(R8, 0);
        a.movSymbolStore("h_io_envp", R8);
        a.ret();
    }

    // ------------------------------------------------------------------
    // Public: read_line
    // ------------------------------------------------------------------

    // h_rt_read_line() -> RAX = Option<String>
    {
        const int S_BUF = -8, S_CAP = -16, S_LEN = -24, S_BYTE = -32;
        std::string lLoop = a.newLabel("rl_loop");
        std::string lGot = a.newLabel("rl_got");
        std::string lEof = a.newLabel("rl_eof");
        std::string lSome = a.newLabel("rl_some");
        std::string lNone = a.newLabel("rl_none");
        std::string lNoGrow = a.newLabel("rl_nogrow");
        a.bind("h_rt_read_line");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        a.movImm(RDI, 64);
        a.call("h_rt_alloc");
        St(S_BUF, RAX);
        a.movImm(R8, 64);
        St(S_CAP, R8);
        a.movImm(R8, 0);
        St(S_LEN, R8);
        a.bind(lLoop);
        a.xor_(RDI, RDI);  // fd 0
        a.lea(RSI, Mem::at(RBP, S_BYTE));
        a.movImm(RDX, 1);
        a.movImm(RAX, 0);  // read
        a.syscall();
        a.cmpImm(RAX, 1);
        a.jcc(E, lGot);
        a.test(RAX, RAX);
        a.jcc(E, lEof);
        a.cmpImm(RAX, -4);  // -EINTR
        a.jcc(E, lLoop);
        a.jmp(lNone);
        a.bind(lGot);
        a.ldrb(R8, Mem::at(RBP, S_BYTE));
        a.cmpImm(R8, 10);  // '\n'
        a.jcc(E, lSome);
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.mov(R10, Mem::at(RBP, S_CAP));
        a.cmp(R9, R10);
        a.jcc(B, lNoGrow);
        a.mov(R10, Mem::at(RBP, S_CAP));
        a.shlImm(R10, 1);
        St(S_CAP, R10);
        a.mov(RDI, Mem::at(RBP, S_BUF));
        a.mov(RSI, R10);
        a.mov(Mem::at(RBP, -40), R8);
        a.call("h_rt_realloc");
        St(S_BUF, RAX);
        a.mov(R8, Mem::at(RBP, -40));
        a.bind(lNoGrow);
        a.mov(R9, Mem::at(RBP, S_BUF));
        a.mov(R10, Mem::at(RBP, S_LEN));
        a.add(R9, R10);
        a.strb(R8, R9, 0);
        a.inc(R10);
        St(S_LEN, R10);
        a.jmp(lLoop);
        a.bind(lEof);
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.test(R9, R9);
        a.jcc(E, lNone);
        a.bind(lSome);
        a.mov(RDI, Mem::at(RBP, S_BUF));
        a.mov(RSI, Mem::at(RBP, S_LEN));
        a.call("h_rt_str_from_buf");
        a.mov(RSI, RAX);
        a.movImm(RDI, 0);  // Some
        a.call("h_rt_io_make_block");
        epilogue();
        a.bind(lNone);
        a.movImm(RDI, 1);  // None
        a.movImm(RSI, 0);
        a.call("h_rt_io_make_block");
        epilogue();
    }

    // ------------------------------------------------------------------
    // Public: files
    // ------------------------------------------------------------------

    // h_rt_read_file(RDI=path String) -> RAX = Result<String,String>
    {
        const int S_PATH = -8, S_CSTR = -16, S_FD = -24, S_BUF = -32, S_LEN = -40,
                  S_CAP = -48;
        std::string lReadLoop = a.newLabel("rf_loop");
        std::string lSpace = a.newLabel("rf_space");
        std::string lPos = a.newLabel("rf_pos");
        std::string lOk = a.newLabel("rf_ok");
        std::string lFail = a.newLabel("rf_fail");
        std::string lOpenFail = a.newLabel("rf_openfail");
        std::string lRet = a.newLabel("rf_ret");
        a.bind("h_rt_read_file");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        St(S_PATH, RDI);
        a.call("h_rt_io_to_cstr");
        St(S_CSTR, RAX);
        a.movImm(RDI, -100);  // AT_FDCWD
        a.mov(RSI, RAX);
        a.xor_(RDX, RDX);  // O_RDONLY
        a.xor_(R10, R10);
        a.movImm(RAX, 257);  // openat
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, lOpenFail);
        St(S_FD, RAX);
        a.movImm(RDI, 4096);
        a.call("h_rt_alloc");
        St(S_BUF, RAX);
        a.movImm(R8, 0);
        St(S_LEN, R8);
        a.movImm(R8, 4096);
        St(S_CAP, R8);
        a.bind(lReadLoop);
        a.mov(R8, Mem::at(RBP, S_LEN));
        a.mov(R9, Mem::at(RBP, S_CAP));
        a.cmp(R8, R9);
        a.jcc(B, lSpace);
        a.mov(R9, Mem::at(RBP, S_CAP));
        a.shlImm(R9, 1);
        St(S_CAP, R9);
        a.mov(RDI, Mem::at(RBP, S_BUF));
        a.mov(RSI, R9);
        a.call("h_rt_realloc");
        St(S_BUF, RAX);
        a.bind(lSpace);
        a.mov(RDI, Mem::at(RBP, S_FD));
        a.mov(RSI, Mem::at(RBP, S_BUF));
        a.mov(R8, Mem::at(RBP, S_LEN));
        a.add(RSI, R8);
        a.mov(RDX, Mem::at(RBP, S_CAP));
        a.sub(RDX, R8);
        a.movImm(RAX, 0);  // read
        a.syscall();
        a.cmpImm(RAX, 0);
        a.jcc(G, lPos);
        a.jcc(E, lOk);
        a.cmpImm(RAX, -21);  // -EISDIR: directory reads as Ok("")
        a.jcc(E, lOk);
        a.cmpImm(RAX, -4);   // -EINTR
        a.jcc(E, lReadLoop);
        a.jmp(lFail);
        a.bind(lPos);
        a.mov(R8, Mem::at(RBP, S_LEN));
        a.add(R8, RAX);
        St(S_LEN, R8);
        a.jmp(lReadLoop);
        a.bind(lOk);
        a.mov(RDI, Mem::at(RBP, S_FD));
        a.movImm(RAX, 3);  // close
        a.syscall();
        a.mov(RDI, Mem::at(RBP, S_BUF));
        a.mov(RSI, Mem::at(RBP, S_LEN));
        a.call("h_rt_str_from_buf");
        a.mov(RSI, RAX);
        a.movImm(RDI, 0);  // Ok
        a.call("h_rt_io_make_block");
        a.jmp(lRet);
        a.bind(lFail);
        a.mov(RDI, Mem::at(RBP, S_FD));
        a.movImm(RAX, 3);
        a.syscall();
        hstr(RDI, sReadFail);
        a.mov(RSI, Mem::at(RBP, S_PATH));
        a.call("h_rt_io_make_err2");
        a.jmp(lRet);
        a.bind(lOpenFail);
        hstr(RDI, sReadOpen);
        a.mov(RSI, Mem::at(RBP, S_PATH));
        a.call("h_rt_io_make_err2");
        a.bind(lRet);
        epilogue();
    }

    // h_rt_write_file(RDI=path String, RSI=content String) -> Result<Unit,String>
    {
        const int S_PATH = -8, S_CONTENT = -16, S_CSTR = -24, S_FD = -32,
                  S_CLEN = -40, S_WRITTEN = -48;
        std::string lWriteLoop = a.newLabel("wf_loop");
        std::string lPos = a.newLabel("wf_pos");
        std::string lDone = a.newLabel("wf_done");
        std::string lFail = a.newLabel("wf_fail");
        std::string lOpenFail = a.newLabel("wf_openfail");
        std::string lRet = a.newLabel("wf_ret");
        a.bind("h_rt_write_file");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        St(S_PATH, RDI);
        St(S_CONTENT, RSI);
        a.call("h_rt_io_to_cstr");
        St(S_CSTR, RAX);
        a.movImm(RDI, -100);  // AT_FDCWD
        a.mov(RSI, RAX);
        a.movImm(RDX, 577);   // O_WRONLY|O_CREAT|O_TRUNC
        a.movImm(R10, 438);   // 0666
        a.movImm(RAX, 257);   // openat
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, lOpenFail);
        St(S_FD, RAX);
        a.mov(R8, Mem::at(RBP, S_CONTENT));
        a.mov(R8, Mem::at(R8, -8));
        St(S_CLEN, R8);
        a.movImm(R8, 0);
        St(S_WRITTEN, R8);
        a.bind(lWriteLoop);
        a.mov(R8, Mem::at(RBP, S_WRITTEN));
        a.mov(R9, Mem::at(RBP, S_CLEN));
        a.cmp(R8, R9);
        a.jcc(AE, lDone);
        a.mov(RDI, Mem::at(RBP, S_FD));
        a.mov(RSI, Mem::at(RBP, S_CONTENT));
        a.add(RSI, R8);
        a.mov(RDX, R9);
        a.sub(RDX, R8);
        a.movImm(RAX, 1);  // write
        a.syscall();
        a.cmpImm(RAX, 0);
        a.jcc(G, lPos);
        a.cmpImm(RAX, -4);  // -EINTR
        a.jcc(E, lWriteLoop);
        a.jmp(lFail);
        a.bind(lPos);
        a.mov(R8, Mem::at(RBP, S_WRITTEN));
        a.add(R8, RAX);
        St(S_WRITTEN, R8);
        a.jmp(lWriteLoop);
        a.bind(lDone);
        a.mov(RDI, Mem::at(RBP, S_FD));
        a.movImm(RAX, 3);  // close
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, lFail);
        a.movImm(RDI, 0);  // Ok(Unit)
        a.movImm(RSI, 0);
        a.call("h_rt_io_make_block");
        a.jmp(lRet);
        a.bind(lFail);
        a.mov(RDI, Mem::at(RBP, S_FD));
        a.movImm(RAX, 3);
        a.syscall();
        hstr(RDI, sWriteFail);
        a.mov(RSI, Mem::at(RBP, S_PATH));
        a.call("h_rt_io_make_err2");
        a.jmp(lRet);
        a.bind(lOpenFail);
        hstr(RDI, sWriteOpen);
        a.mov(RSI, Mem::at(RBP, S_PATH));
        a.call("h_rt_io_make_err2");
        a.bind(lRet);
        epilogue();
    }

    // ------------------------------------------------------------------
    // Public: time
    // ------------------------------------------------------------------

    // h_rt_now_ms() -> RAX = CLOCK_REALTIME milliseconds
    {
        a.bind("h_rt_now_ms");
        a.xor_(RDI, RDI);
        a.jmp("h_rt_io_clock_ms");
    }

    // h_rt_monotonic_ms() -> RAX = CLOCK_MONOTONIC milliseconds
    {
        a.bind("h_rt_monotonic_ms");
        a.movImm(RDI, 1);
        a.jmp("h_rt_io_clock_ms");
    }

    // h_rt_clock() -> RAX = Float bits: CLOCK_MONOTONIC seconds elapsed since
    // the first call (the first call lazily captures the epoch and returns
    // ~0.0), matching the ARM64 runtime / C++ clock_seconds.
    {
        std::string lHave = a.newLabel("clk_have");
        a.bind("h_rt_clock");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        a.movImm(RDI, 1);  // CLOCK_MONOTONIC
        a.call("h_rt_io_clock_ns");
        a.mov(R9, RAX);  // ns
        a.movSymbol(R8, "h_io_clock_start_ns");
        a.test(R8, R8);
        a.jcc(NE, lHave);
        a.movSymbolStore("h_io_clock_start_ns", R9);
        a.mov(R8, R9);
        a.bind(lHave);
        a.sub(R9, R8);
        a.cvtsi2sd(XMM0, R9);
        a.movImm(R11, 0x41CDCD6500000000ULL);  // 1e9
        a.movqToXmm(XMM1, R11);
        a.divsd(XMM0, XMM1);
        a.movqFromXmm(RAX, XMM0);
        epilogue();
    }

    // h_rt_sleep_ms(RDI=ms) -> RAX = 0 (Unit)
    {
        std::string lZero = a.newLabel("sl_zero");
        std::string lLoop = a.newLabel("sl_loop");
        a.bind("h_rt_sleep_ms");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        a.test(RDI, RDI);
        a.jcc(LE, lZero);
        a.mov(RAX, RDI);
        a.xor_(RDX, RDX);
        a.movImm(R10, 1000);
        a.div(R10);  // sec = ms / 1000, rem = ms % 1000
        a.mov(Mem::at(RBP, -16), RAX);  // tv_sec
        a.movImm(R10, 1000000);
        a.imul(RDX, R10);
        a.mov(Mem::at(RBP, -8), RDX);   // tv_nsec
        a.bind(lLoop);
        a.lea(RDI, Mem::at(RBP, -16));
        a.xor_(RSI, RSI);
        a.movImm(RAX, 35);  // nanosleep
        a.syscall();
        a.cmpImm(RAX, -4);
        a.jcc(E, lLoop);
        a.bind(lZero);
        a.xor_(RAX, RAX);
        epilogue();
    }

    // ------------------------------------------------------------------
    // Public: exec (fork + execvp semantics, capture stdout)
    // ------------------------------------------------------------------
    {
        const int S_CMDSTR = -8, S_ARGS = -16, S_CMDLEN = -24, S_CMDCSTR = -32,
                  S_ENVP = -40, S_ARGV = -48, S_FALLBACK = -56, S_CAND = -64,
                  S_READFD = -72, S_WRITEFD = -80, S_PID = -88, S_STATUS = -96,
                  S_FDS = -112, S_OUTBUF = -120, S_OUTLEN = -128, S_OUTCAP = -136,
                  S_N = -144, S_I = -152, S_ERRSAVE = -160;
        std::string lArgvLoop = a.newLabel("ex_argv");
        std::string lArgvDone = a.newLabel("ex_argvdone");
        std::string lFbLoop = a.newLabel("ex_fbloop");
        std::string lFbDone = a.newLabel("ex_fbdone");
        std::string lPipeFail = a.newLabel("ex_pipefail");
        std::string lForkFail = a.newLabel("ex_forkfail");
        std::string lChild = a.newLabel("ex_child");
        std::string lPReadLoop = a.newLabel("ex_pread");
        std::string lPSpace = a.newLabel("ex_pspace");
        std::string lPPos = a.newLabel("ex_ppos");
        std::string lPDone = a.newLabel("ex_pdone");
        std::string lWaitLoop = a.newLabel("ex_wait");
        std::string lWaitDone = a.newLabel("ex_waitdone");
        std::string lSignaled = a.newLabel("ex_sig");
        std::string lExitNonzero = a.newLabel("ex_exitnz");
        std::string lSigMsg = a.newLabel("ex_sigmsg");
        std::string lEpilogue = a.newLabel("ex_ret");
        std::string lChildNoDup = a.newLabel("ex_child_nodup");
        std::string lChildNoClose = a.newLabel("ex_child_noclose");
        std::string lChildFail = a.newLabel("ex_child_fail");
        std::string lExecLoop = a.newLabel("ex_cexec");
        std::string lExecNext = a.newLabel("ex_cnext");
        a.bind("h_rt_exec");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 192);
        St(S_CMDSTR, RDI);
        St(S_ARGS, RSI);
        a.mov(R9, Mem::at(RDI, -8));
        St(S_CMDLEN, R9);
        a.call("h_rt_io_get_envp");
        St(S_ENVP, RAX);
        a.mov(RDI, Mem::at(RBP, S_CMDSTR));
        a.call("h_rt_io_to_cstr");
        St(S_CMDCSTR, RAX);
        // argv = [cmd, args..., NULL]
        a.mov(R8, Mem::at(RBP, S_ARGS));
        a.mov(R8, Mem::at(R8, 0));
        St(S_N, R8);
        a.mov(RDI, R8);
        a.addImm(RDI, 2);
        a.shlImm(RDI, 3);
        a.call("h_rt_alloc");
        St(S_ARGV, RAX);
        a.mov(R9, Mem::at(RBP, S_CMDCSTR));
        a.mov(Mem::at(RAX, 0), R9);
        a.movImm(R8, 0);
        St(S_I, R8);
        a.bind(lArgvLoop);
        a.mov(R8, Mem::at(RBP, S_I));
        a.mov(R9, Mem::at(RBP, S_N));
        a.cmp(R8, R9);
        a.jcc(AE, lArgvDone);
        a.mov(R10, Mem::at(RBP, S_ARGS));
        a.mov(RDI, Mem::indexed(R10, R8, 8, 16));
        a.call("h_rt_io_to_cstr");
        a.mov(R8, Mem::at(RBP, S_I));
        a.mov(R10, Mem::at(RBP, S_ARGV));
        a.mov(Mem::indexed(R10, R8, 8, 8), RAX);
        a.inc(R8);
        St(S_I, R8);
        a.jmp(lArgvLoop);
        a.bind(lArgvDone);
        a.mov(R8, Mem::at(RBP, S_N));
        a.mov(R10, Mem::at(RBP, S_ARGV));
        a.movImm(R9, 0);
        a.mov(Mem::indexed(R10, R8, 8, 8), R9);
        // ENOEXEC fallback argv: ["/bin/sh", candidate, args..., NULL]
        a.mov(R8, Mem::at(RBP, S_N));
        a.mov(RDI, R8);
        a.addImm(RDI, 3);
        a.shlImm(RDI, 3);
        a.call("h_rt_alloc");
        St(S_FALLBACK, RAX);
        hstr(R9, sShell);
        a.mov(R10, RAX);
        a.mov(Mem::at(R10, 0), R9);
        a.movImm(R9, 0);
        a.mov(Mem::at(R10, 8), R9);
        a.movImm(R8, 0);
        St(S_I, R8);
        a.bind(lFbLoop);
        a.mov(R8, Mem::at(RBP, S_I));
        a.mov(R9, Mem::at(RBP, S_N));
        a.cmp(R8, R9);
        a.jcc(AE, lFbDone);
        a.mov(R10, Mem::at(RBP, S_ARGV));
        a.mov(R11, Mem::indexed(R10, R8, 8, 8));  // argv[i+1]
        a.mov(R10, Mem::at(RBP, S_FALLBACK));
        a.mov(Mem::indexed(R10, R8, 8, 16), R11);  // fallback[i+2]
        a.inc(R8);
        St(S_I, R8);
        a.jmp(lFbLoop);
        a.bind(lFbDone);
        a.mov(R8, Mem::at(RBP, S_N));
        a.mov(R10, Mem::at(RBP, S_FALLBACK));
        a.movImm(R9, 0);
        a.mov(Mem::indexed(R10, R8, 8, 16), R9);
        // execve candidates (PATH search when cmd has no '/')
        a.mov(RDI, Mem::at(RBP, S_CMDCSTR));
        a.mov(RSI, Mem::at(RBP, S_CMDLEN));
        a.call("h_rt_io_build_candidates");
        St(S_CAND, RAX);
        // pipe2(fds, 0)
        a.lea(RDI, Mem::at(RBP, S_FDS));
        a.xor_(RSI, RSI);
        a.movImm(RAX, 293);
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, lPipeFail);
        // readFd = low u32, writeFd = high u32
        a.mov(R8, Mem::at(RBP, S_FDS));
        a.mov32(R9, R8);
        St(S_READFD, R9);
        a.mov(R10, R8);
        a.shrImm(R10, 32);
        a.mov32(R10, R10);
        St(S_WRITEFD, R10);
        // clone(SIGCHLD, 0, 0, 0, 0)
        a.movImm(RDI, 17);
        a.xor_(RSI, RSI);
        a.xor_(RDX, RDX);
        a.xor_(R10, R10);
        a.xor_(R8, R8);
        a.movImm(RAX, 56);
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, lForkFail);
        a.jcc(E, lChild);
        // ---------------- parent ----------------
        St(S_PID, RAX);
        a.mov(RDI, Mem::at(RBP, S_WRITEFD));
        a.movImm(RAX, 3);
        a.syscall();
        a.movImm(R8, 4096);
        St(S_OUTCAP, R8);
        a.movImm(RDI, 4096);
        a.call("h_rt_alloc");
        St(S_OUTBUF, RAX);
        a.movImm(R8, 0);
        St(S_OUTLEN, R8);
        a.bind(lPReadLoop);
        a.mov(R8, Mem::at(RBP, S_OUTLEN));
        a.mov(R9, Mem::at(RBP, S_OUTCAP));
        a.cmp(R8, R9);
        a.jcc(B, lPSpace);
        a.mov(R9, Mem::at(RBP, S_OUTCAP));
        a.shlImm(R9, 1);
        St(S_OUTCAP, R9);
        a.mov(RDI, Mem::at(RBP, S_OUTBUF));
        a.mov(RSI, R9);
        a.call("h_rt_realloc");
        St(S_OUTBUF, RAX);
        a.bind(lPSpace);
        a.mov(RDI, Mem::at(RBP, S_READFD));
        a.mov(RSI, Mem::at(RBP, S_OUTBUF));
        a.mov(R8, Mem::at(RBP, S_OUTLEN));
        a.add(RSI, R8);
        a.mov(RDX, Mem::at(RBP, S_OUTCAP));
        a.sub(RDX, R8);
        a.movImm(RAX, 0);
        a.syscall();
        a.cmpImm(RAX, 0);
        a.jcc(G, lPPos);
        a.jcc(E, lPDone);
        a.cmpImm(RAX, -4);
        a.jcc(E, lPReadLoop);
        a.jmp(lPDone);
        a.bind(lPPos);
        a.mov(R8, Mem::at(RBP, S_OUTLEN));
        a.add(R8, RAX);
        St(S_OUTLEN, R8);
        a.jmp(lPReadLoop);
        a.bind(lPDone);
        a.mov(RDI, Mem::at(RBP, S_READFD));
        a.movImm(RAX, 3);
        a.syscall();
        // wait4(pid, &status, 0, NULL)
        a.movImm(R8, 0);
        St(S_STATUS, R8);
        a.bind(lWaitLoop);
        a.mov(RDI, Mem::at(RBP, S_PID));
        a.lea(RSI, Mem::at(RBP, S_STATUS));
        a.xor_(RDX, RDX);
        a.xor_(R10, R10);
        a.movImm(RAX, 61);
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(NS, lWaitDone);
        a.cmpImm(RAX, -4);
        a.jcc(E, lWaitLoop);
        a.bind(lWaitDone);
        a.mov(R9, Mem::at(RBP, S_STATUS));
        a.mov(R11, R9);
        a.andImm(R11, 0x7f);
        a.test(R11, R11);
        a.jcc(NE, lSignaled);
        // WIFEXITED: exit code = (status >> 8) & 0xff
        a.mov(R8, R9);
        a.shrImm(R8, 8);
        a.andImm(R8, 0xff);
        a.test(R8, R8);
        a.jcc(NE, lExitNonzero);
        // exit 0 -> Ok(output)
        a.mov(RDI, Mem::at(RBP, S_OUTBUF));
        a.mov(RSI, Mem::at(RBP, S_OUTLEN));
        a.call("h_rt_str_from_buf");
        a.mov(RSI, RAX);
        a.movImm(RDI, 0);  // Ok
        a.call("h_rt_io_make_block");
        a.jmp(lEpilogue);
        a.bind(lExitNonzero);
        hstr(RDI, sExitPrefix);
        a.mov(RSI, R8);
        a.call("h_rt_io_err_num");
        a.jmp(lEpilogue);
        a.bind(lSignaled);
        a.cmpImm(R11, 0x7f);
        a.jcc(NE, lSigMsg);
        hstr(RDI, sCmdFailed);
        a.call("h_rt_io_make_err1");
        a.jmp(lEpilogue);
        a.bind(lSigMsg);
        hstr(RDI, sSigPrefix);
        a.mov(RSI, R11);
        a.call("h_rt_io_err_num");
        a.jmp(lEpilogue);
        // pipe2 / clone failures: "pipe: <strerror>" / "fork: <strerror>"
        a.bind(lPipeFail);
        a.mov(RDI, RAX);
        a.neg(RDI);
        a.call("h_rt_io_errno_str");
        a.mov(RSI, RAX);
        hstr(RDI, sPipeErr);
        a.call("h_rt_str_concat");
        a.mov(RSI, RAX);
        a.movImm(RDI, 1);
        a.call("h_rt_io_make_block");
        a.jmp(lEpilogue);
        a.bind(lForkFail);
        St(S_ERRSAVE, RAX);
        a.mov(RDI, Mem::at(RBP, S_READFD));
        a.movImm(RAX, 3);
        a.syscall();
        a.mov(RDI, Mem::at(RBP, S_WRITEFD));
        a.movImm(RAX, 3);
        a.syscall();
        a.mov(RDI, Mem::at(RBP, S_ERRSAVE));
        a.neg(RDI);
        a.call("h_rt_io_errno_str");
        a.mov(RSI, RAX);
        hstr(RDI, sForkErr);
        a.call("h_rt_str_concat");
        a.mov(RSI, RAX);
        a.movImm(RDI, 1);
        a.call("h_rt_io_make_block");
        a.jmp(lEpilogue);
        // ---------------- child ----------------
        a.bind(lChild);
        a.mov(RDI, Mem::at(RBP, S_WRITEFD));
        a.cmpImm(RDI, 1);
        a.jcc(E, lChildNoDup);
        a.movImm(RSI, 1);
        a.xor_(RDX, RDX);
        a.movImm(RAX, 292);  // dup3(writeFd, 1, 0)
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(S, lChildFail);
        a.mov(RDI, Mem::at(RBP, S_WRITEFD));
        a.movImm(RAX, 3);
        a.syscall();
        a.bind(lChildNoDup);
        a.mov(R8, Mem::at(RBP, S_READFD));
        a.cmpImm(R8, 1);
        a.jcc(E, lChildNoClose);
        a.mov(RDI, R8);
        a.movImm(RAX, 3);
        a.syscall();
        a.bind(lChildNoClose);
        a.bind(lExecLoop);
        a.mov(R8, Mem::at(RBP, S_CAND));
        a.mov(R9, Mem::at(R8, 0));
        a.test(R9, R9);
        a.jcc(E, lChildFail);
        a.mov(RDI, R9);
        a.mov(RSI, Mem::at(RBP, S_ARGV));
        a.mov(RDX, Mem::at(RBP, S_ENVP));
        a.movImm(RAX, 59);  // execve
        a.syscall();
        a.cmpImm(RAX, -8);  // -ENOEXEC
        a.jcc(NE, lExecNext);
        // execvp shell fallback: /bin/sh <candidate> <args...>
        a.mov(R8, Mem::at(RBP, S_CAND));
        a.mov(R9, Mem::at(R8, 0));
        a.mov(R10, Mem::at(RBP, S_FALLBACK));
        a.mov(Mem::at(R10, 8), R9);
        a.mov(RDI, Mem::at(R10, 0));
        a.mov(RSI, R10);
        a.mov(RDX, Mem::at(RBP, S_ENVP));
        a.movImm(RAX, 59);
        a.syscall();
        a.bind(lExecNext);
        a.mov(R8, Mem::at(RBP, S_CAND));
        a.addImm(R8, 8);
        St(S_CAND, R8);
        a.jmp(lExecLoop);
        a.bind(lChildFail);
        a.movImm(RDI, 127);
        a.movImm(RAX, 231);  // exit_group
        a.syscall();
        a.ud2();
        a.bind(lEpilogue);
        epilogue();
    }

    emitX64HostRuntime(a);
}

// ---------------------------------------------------------------------------
// JSON runtime (x86-64 machine code).
//
// Mirrors src/native_rt_json.cpp / native_rt_json.hpp byte for byte: Json is
// an 8-byte pointer to a 16-byte heap node ([0]=tag, [8]=payload); tags are
// 0 Null, 1 Bool, 2 Int, 3 Float, 4 String, 5 Array, 6 Object (Map<String,
// Json>).  Result<Json,String> and Option<T> blocks share the 16-byte
// [tag, payload] layout (0=Ok/Some, 1=Err/None).  Nodes are immutable.
//
// Public labels (all follow the H x64 ABI; second result in RDX where used):
//   Constructors: h_rt_json_null/bool/int/float/string/array/object
//   Parsing:      h_rt_json_parse(RDI=String) -> RAX=Result<Json,String>
//   Serializing:  h_rt_json_stringify / _pretty / to_string / to_pretty
//   Equality:     h_rt_json_eq(RDI=a, RSI=b) -> RAX=0/1
//   Predicates:   h_rt_json_is_{null,bool,int,float,string,array,object}
//   Accessors:    h_rt_json_as_{bool,int,float,string,array,object} -> Option
//                 h_rt_json_get(node,key) / h_rt_json_at(node,idx) -> Option
//                 h_rt_json_len(node) -> Int
// Parser error strings: "JSON parse error at byte <pos>: <message>" with the
// same byte offsets and messages as the ARM64 runtime; number parsing uses
// h_rt_str_parse_int / h_rt_str_parse_float_json; floats are formatted with
// the shortest-round-trip algorithm (libstdc++ std::to_chars general style
// plus the ".0" JSON rule; non-finite -> null), using exact big-integer digit
// extraction and h_rt_str_parse_float_core for the round-trip test.
// ---------------------------------------------------------------------------
struct X64JsonData {
    std::string errPrefix;
    std::string errColon;
    std::string unexpectedPrefix;
    std::string msgExpectedString;
    std::string msgUnterminatedEscape;
    std::string msgInvalidHex;
    std::string msgIncompleteUnicode;
    std::string msgUnpairedHigh;
    std::string msgInvalidLow;
    std::string msgUnpairedLow;
    std::string msgInvalidEscape;
    std::string msgUnterminatedString;
    std::string msgUnescapedControl;
    std::string msgInvalidNumber;
    std::string msgLeadingZero;
    std::string msgInvalidFraction;
    std::string msgInvalidExponent;
    std::string msgNumberOutOfRange;
    std::string msgUnexpectedEnd;
    std::string msgInvalidLiteral;
    std::string msgUnterminatedArray;
    std::string msgExpectedCommaBracket;
    std::string msgExpectedObjKey;
    std::string msgExpectedColon;
    std::string msgUnterminatedObject;
    std::string msgExpectedCommaBrace;
    std::string msgNestingTooDeep;
    std::string msgTrailing;
    std::string litNull;
    std::string litTrue;
    std::string litFalse;
    std::string dotZero;
    std::string zeroFloat;
    std::string negZeroFloat;
};

X64JsonData emitX64JsonData(Asm& a) {
    X64JsonData d;
    d.errPrefix = a.addString("JSON parse error at byte ");
    d.errColon = a.addString(": ");
    d.unexpectedPrefix = a.addString("unexpected character '");
    d.msgExpectedString = a.addString("expected string");
    d.msgUnterminatedEscape = a.addString("unterminated escape sequence");
    d.msgInvalidHex = a.addString("invalid hex digit in unicode escape");
    d.msgIncompleteUnicode = a.addString("incomplete unicode escape");
    d.msgUnpairedHigh = a.addString("unpaired high surrogate");
    d.msgInvalidLow = a.addString("invalid low surrogate");
    d.msgUnpairedLow = a.addString("unpaired low surrogate");
    d.msgInvalidEscape = a.addString("invalid escape sequence");
    d.msgUnterminatedString = a.addString("unterminated string");
    d.msgUnescapedControl = a.addString("unescaped control character in string");
    d.msgInvalidNumber = a.addString("invalid number");
    d.msgLeadingZero = a.addString("leading zero in number");
    d.msgInvalidFraction = a.addString("invalid fraction");
    d.msgInvalidExponent = a.addString("invalid exponent");
    d.msgNumberOutOfRange = a.addString("number out of range");
    d.msgUnexpectedEnd = a.addString("unexpected end of input");
    d.msgInvalidLiteral = a.addString("invalid literal");
    d.msgUnterminatedArray = a.addString("unterminated array");
    d.msgExpectedCommaBracket = a.addString("expected ',' or ']' in array");
    d.msgExpectedObjKey = a.addString("expected object key string");
    d.msgExpectedColon = a.addString("expected ':' after object key");
    d.msgUnterminatedObject = a.addString("unterminated object");
    d.msgExpectedCommaBrace = a.addString("expected ',' or '}' in object");
    d.msgNestingTooDeep = a.addString("nesting too deep");
    d.msgTrailing = a.addString("unexpected trailing characters");
    d.litNull = a.addString("null");
    d.litTrue = a.addString("true");
    d.litFalse = a.addString("false");
    d.dotZero = a.addString(".0");
    d.zeroFloat = a.addString("0.0");
    d.negZeroFloat = a.addString("-0.0");
    return d;
}

// Leaf H-string wrapper: load the header label+8 into reg.
static void x64JsonHstr(Asm& a, int reg, const std::string& header) {
    a.movAbs(reg, header);
    a.addImm(reg, 8);
}

// h_rt_json__alloc_node(RDI=tag, RSI=payload) -> RAX = 16-byte block
static void emitX64JsonNodeHelpers(Asm& a, const X64JsonData& d) {
    using namespace x64;
    // h_rt_json__alloc_node
    {
        a.bind("h_rt_json__alloc_node");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        a.mov(Mem::at(RBP, -8), RDI);
        a.mov(Mem::at(RBP, -16), RSI);
        a.movImm(RDI, 16);
        a.call("h_rt_alloc");
        a.mov(R8, Mem::at(RBP, -8));
        a.mov(Mem::at(RAX, 0), R8);
        a.mov(R8, Mem::at(RBP, -16));
        a.mov(Mem::at(RAX, 8), R8);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // Constructors (tail-jump to h_rt_json__alloc_node).
    a.bind("h_rt_json_null");
    a.xor_(RDI, RDI);
    a.xor_(RSI, RSI);
    a.jmp("h_rt_json__alloc_node");

    a.bind("h_rt_json_bool");
    a.test(RDI, RDI);
    a.setcc(NE, RAX);
    a.movzx8(RAX, RAX);
    a.mov(RSI, RAX);
    a.movImm(RDI, 1);
    a.jmp("h_rt_json__alloc_node");

    a.bind("h_rt_json_int");
    a.mov(RSI, RDI);
    a.movImm(RDI, 2);
    a.jmp("h_rt_json__alloc_node");

    a.bind("h_rt_json_float");
    a.mov(RSI, RDI);
    a.movImm(RDI, 3);
    a.jmp("h_rt_json__alloc_node");

    a.bind("h_rt_json_string");
    a.mov(RSI, RDI);
    a.movImm(RDI, 4);
    a.jmp("h_rt_json__alloc_node");

    // h_rt_json_array(RDI=Array<Json>) -> node (copies the array shallowly)
    a.bind("h_rt_json_array");
    a.push(RBP);
    a.mov(RBP, RSP);
    a.call("h_rt_arr_clone");
    a.mov(RSI, RAX);
    a.movImm(RDI, 5);
    a.call("h_rt_json__alloc_node");
    a.mov(RSP, RBP);
    a.pop(RBP);
    a.ret();

    // h_rt_json_object(RDI=Map<String,Json>) -> node (copies the map)
    a.bind("h_rt_json_object");
    a.push(RBP);
    a.mov(RBP, RSP);
    a.movAbs(RSI, "h_rt_str_eq");
    a.xor_(RDX, RDX);
    a.xor_(RCX, RCX);
    a.call("h_rt_map_clone");
    a.mov(RSI, RAX);
    a.movImm(RDI, 6);
    a.call("h_rt_json__alloc_node");
    a.mov(RSP, RBP);
    a.pop(RBP);
    a.ret();

    // h_rt_json__fail(RDI=ctx, RSI=message String) -> RAX = 0
    // ctx: [0]=s, [8]=len, [16]=pos, [24]=err.
    {
        std::string lAlready = a.newLabel("jfail_already");
        a.bind("h_rt_json__fail");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        a.mov(Mem::at(RBP, -8), RDI);   // ctx
        a.mov(Mem::at(RBP, -16), RSI);  // message
        a.mov(R9, Mem::at(RDI, 24));
        a.test(R9, R9);
        a.jcc(NE, lAlready);
        a.mov(RDI, Mem::at(RDI, 16));
        a.call("h_rt_i64_to_str");  // RAX = posStr
        a.mov(RSI, RAX);
        x64JsonHstr(a, RDI, d.errPrefix);
        a.call("h_rt_str_concat");  // "JSON parse error at byte <pos>"
        a.mov(Mem::at(RBP, -24), RAX);
        x64JsonHstr(a, RDI, d.errColon);
        a.mov(RSI, Mem::at(RBP, -16));
        a.call("h_rt_str_concat");  // ": <msg>"
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, -24));
        a.call("h_rt_str_concat");
        a.mov(R8, Mem::at(RBP, -8));
        a.mov(Mem::at(R8, 24), RAX);
        a.bind(lAlready);
        a.xor_(RAX, RAX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json__skipws(RDI=ctx): advances ctx->pos past JSON whitespace.
    {
        std::string lLoop = a.newLabel("jws_loop");
        std::string lAdv = a.newLabel("jws_adv");
        std::string lDone = a.newLabel("jws_done");
        a.bind("h_rt_json__skipws");
        a.mov(R8, Mem::at(RDI, 16));  // pos
        a.mov(R9, Mem::at(RDI, 8));   // len
        a.mov(R10, Mem::at(RDI, 0));  // s
        a.bind(lLoop);
        a.cmp(R8, R9);
        a.jcc(GE, lDone);
        a.mov(R11, R10);
        a.add(R11, R8);
        a.ldrb(R11, R11, 0);
        a.cmpImm(R11, 32);
        a.jcc(E, lAdv);
        a.cmpImm(R11, 9);
        a.jcc(E, lAdv);
        a.cmpImm(R11, 10);
        a.jcc(E, lAdv);
        a.cmpImm(R11, 13);
        a.jcc(E, lAdv);
        a.jmp(lDone);
        a.bind(lAdv);
        a.inc(R8);
        a.jmp(lLoop);
        a.bind(lDone);
        a.mov(Mem::at(RDI, 16), R8);
        a.ret();
    }

    // h_rt_json__match_lit(RDI=s, RSI=pos, RDX=len, RCX=literal H String ptr)
    //   -> RAX = 1 when s[pos..pos+litLen) == literal, else 0.
    {
        std::string lFail = a.newLabel("jml_fail");
        std::string lLoop = a.newLabel("jml_loop");
        std::string lOk = a.newLabel("jml_ok");
        a.bind("h_rt_json__match_lit");
        a.mov(R8, Mem::at(RCX, -8));  // litLen
        a.mov(R9, RSI);
        a.add(R9, R8);
        a.cmp(R9, RDX);
        a.jcc(GT, lFail);
        a.movImm(R10, 0);
        a.bind(lLoop);
        a.cmp(R10, R8);
        a.jcc(GE, lOk);
        a.mov(R11, RDI);
        a.add(R11, RSI);
        a.add(R11, R10);
        a.ldrb(RAX, R11, 0);
        a.mov(R11, RCX);
        a.add(R11, R10);
        a.ldrb(R11, R11, 0);
        a.cmp(RAX, R11);
        a.jcc(NE, lFail);
        a.inc(R10);
        a.jmp(lLoop);
        a.bind(lOk);
        a.movImm(RAX, 1);
        a.ret();
        a.bind(lFail);
        a.xor_(RAX, RAX);
        a.ret();
    }

    // h_rt_json__readhex4(RDI=ctx) -> RAX = ok(0/1), RDX = value
    {
        const int S_CTX = -8, S_POS = -16, S_V = -24, S_K = -32;
        std::string lHave = a.newLabel("jrh_have");
        std::string lFailInc = a.newLabel("jrh_incomplete");
        std::string lLoop = a.newLabel("jrh_loop");
        std::string lDone = a.newLabel("jrh_done");
        std::string lInvalid = a.newLabel("jrh_invalid");
        std::string lLower = a.newLabel("jrh_lower");
        std::string lGot = a.newLabel("jrh_got");
        a.bind("h_rt_json__readhex4");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        a.mov(Mem::at(RBP, S_CTX), RDI);
        a.mov(R8, Mem::at(RDI, 16));
        a.mov(Mem::at(RBP, S_POS), R8);
        a.mov(R9, Mem::at(RDI, 8));
        a.mov(R10, R8);
        a.addImm(R10, 4);
        a.cmp(R10, R9);
        a.jcc(LE, lHave);
        a.bind(lFailInc);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        x64JsonHstr(a, RSI, d.msgIncompleteUnicode);
        a.call("h_rt_json__fail");
        a.xor_(RAX, RAX);
        a.xor_(RDX, RDX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lHave);
        a.movImm(R8, 0);
        a.mov(Mem::at(RBP, S_V), R8);
        a.mov(Mem::at(RBP, S_K), R8);
        a.bind(lLoop);
        a.mov(R8, Mem::at(RBP, S_K));
        a.cmpImm(R8, 4);
        a.jcc(GE, lDone);
        a.mov(R9, Mem::at(RBP, S_CTX));
        a.mov(R9, Mem::at(R9, 0));  // s
        a.mov(R10, Mem::at(RBP, S_POS));
        a.mov(RAX, R9);
        a.add(RAX, R10);
        a.ldrb(R11, RAX, 0);  // c
        a.inc(R10);
        a.mov(Mem::at(RBP, S_POS), R10);
        a.mov(RAX, Mem::at(RBP, S_V));
        a.shlImm(RAX, 4);
        a.mov(RCX, R11);
        a.subImm(RCX, 48);
        a.cmpImm(RCX, 9);
        a.jcc(BE, lGot);
        a.mov(RCX, R11);
        a.subImm(RCX, 97);
        a.cmpImm(RCX, 5);
        a.jcc(BE, lLower);
        a.mov(RCX, R11);
        a.subImm(RCX, 65);
        a.cmpImm(RCX, 5);
        a.jcc(A, lInvalid);
        a.addImm(RCX, 10);
        a.jmp(lGot);
        a.bind(lLower);
        a.addImm(RCX, 10);
        a.bind(lGot);
        a.or_(RAX, RCX);
        a.mov(Mem::at(RBP, S_V), RAX);
        a.mov(R8, Mem::at(RBP, S_K));
        a.inc(R8);
        a.mov(Mem::at(RBP, S_K), R8);
        a.jmp(lLoop);
        a.bind(lInvalid);
        a.mov(R9, Mem::at(RBP, S_CTX));
        a.mov(R10, Mem::at(RBP, S_POS));
        a.mov(Mem::at(R9, 16), R10);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        x64JsonHstr(a, RSI, d.msgInvalidHex);
        a.call("h_rt_json__fail");
        a.xor_(RAX, RAX);
        a.xor_(RDX, RDX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lDone);
        a.mov(R9, Mem::at(RBP, S_CTX));
        a.mov(R10, Mem::at(RBP, S_POS));
        a.mov(Mem::at(R9, 16), R10);
        a.movImm(RAX, 1);
        a.mov(RDX, Mem::at(RBP, S_V));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json__append_utf8(RDI=codepoint, RSI=dst) -> RAX = updated dst
    {
        std::string l2 = a.newLabel("ju2");
        std::string l3 = a.newLabel("ju3");
        std::string l4 = a.newLabel("ju4");
        a.bind("h_rt_json__append_utf8");
        a.cmpImm(RDI, 0x7F);
        a.jcc(A, l2);
        a.strb(RDI, RSI, 0);
        a.mov(RAX, RSI);
        a.inc(RAX);
        a.ret();
        a.bind(l2);
        a.cmpImm(RDI, 0x7FF);
        a.jcc(A, l3);
        a.mov(RAX, RDI);
        a.shrImm(RAX, 6);
        a.orImm(RAX, 0xC0);
        a.strb(RAX, RSI, 0);
        a.mov(RAX, RDI);
        a.andImm(RAX, 0x3F);
        a.orImm(RAX, 0x80);
        a.strb(RAX, RSI, 1);
        a.mov(RAX, RSI);
        a.addImm(RAX, 2);
        a.ret();
        a.bind(l3);
        a.cmpImm(RDI, 0xFFFF);
        a.jcc(A, l4);
        a.mov(RAX, RDI);
        a.shrImm(RAX, 12);
        a.orImm(RAX, 0xE0);
        a.strb(RAX, RSI, 0);
        a.mov(RAX, RDI);
        a.shrImm(RAX, 6);
        a.andImm(RAX, 0x3F);
        a.orImm(RAX, 0x80);
        a.strb(RAX, RSI, 1);
        a.mov(RAX, RDI);
        a.andImm(RAX, 0x3F);
        a.orImm(RAX, 0x80);
        a.strb(RAX, RSI, 2);
        a.mov(RAX, RSI);
        a.addImm(RAX, 3);
        a.ret();
        a.bind(l4);
        a.mov(RAX, RDI);
        a.shrImm(RAX, 18);
        a.orImm(RAX, 0xF0);
        a.strb(RAX, RSI, 0);
        a.mov(RAX, RDI);
        a.shrImm(RAX, 12);
        a.andImm(RAX, 0x3F);
        a.orImm(RAX, 0x80);
        a.strb(RAX, RSI, 1);
        a.mov(RAX, RDI);
        a.shrImm(RAX, 6);
        a.andImm(RAX, 0x3F);
        a.orImm(RAX, 0x80);
        a.strb(RAX, RSI, 2);
        a.mov(RAX, RDI);
        a.andImm(RAX, 0x3F);
        a.orImm(RAX, 0x80);
        a.strb(RAX, RSI, 3);
        a.mov(RAX, RSI);
        a.addImm(RAX, 4);
        a.ret();
    }

    // h_rt_json__fail_unexpected(RDI=ctx, RSI=byte) -> RAX = 0
    {
        const int S_CTX = -8, S_BYTE = -16, S_BASE = -24;
        std::string lLoop = a.newLabel("jfu_loop");
        std::string lDone = a.newLabel("jfu_done");
        a.bind("h_rt_json__fail_unexpected");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        a.mov(Mem::at(RBP, S_CTX), RDI);
        a.mov(Mem::at(RBP, S_BYTE), RSI);
        a.movImm(RDI, 32);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_BASE), RAX);
        // Copy the 22-byte prefix "unexpected character '".
        x64JsonHstr(a, R9, d.unexpectedPrefix);
        a.mov(R10, RAX);
        a.addImm(R10, 8);
        a.movImm(R11, 0);
        a.bind(lLoop);
        a.cmpImm(R11, 22);
        a.jcc(GE, lDone);
        a.mov(RCX, R9);
        a.add(RCX, R11);
        a.ldrb(RDX, RCX, 0);
        a.mov(RCX, R10);
        a.add(RCX, R11);
        a.strb(RDX, RCX, 0);
        a.inc(R11);
        a.jmp(lLoop);
        a.bind(lDone);
        a.mov(RAX, Mem::at(RBP, S_BASE));
        a.mov(RDX, Mem::at(RBP, S_BYTE));
        a.strb(RDX, RAX, 30);  // base + 8 + 22
        a.movImm(RDX, 39);     // '\''
        a.strb(RDX, RAX, 31);
        a.movImm(RDX, 24);
        a.mov(Mem::at(RAX, 0), RDX);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, RAX);
        a.addImm(RSI, 8);
        a.call("h_rt_json__fail");
        a.xor_(RAX, RAX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }
}

// Parser internals (string/number/value/root).  Mirrors emitParseString /
// emitParseNumber / emitParseValue / emitParse in native_rt_json.cpp.
static void emitX64JsonParser(Asm& a, const X64JsonData& d) {
    using namespace x64;

    // h_rt_json__parse_string(RDI=ctx) -> RAX = String ptr, or 0 on error.
    {
        const int S_CTX = -8, S_S = -16, S_LEN = -24, S_POS = -32, S_BASE = -40,
                  S_DST = -48, S_C = -56, S_LO = -64;
        std::string lLoop = a.newLabel("jps_loop");
        std::string lDone = a.newLabel("jps_done");
        std::string lRetFail = a.newLabel("jps_retfail");
        std::string lFailExpected = a.newLabel("jps_expected");
        std::string lFailUnterm = a.newLabel("jps_unterm");
        std::string lFailCtrl = a.newLabel("jps_ctrl");
        std::string lFailUntermEsc = a.newLabel("jps_untermesc");
        std::string lFailInvalidEsc = a.newLabel("jps_invalidesc");
        std::string lFailUnpairedHigh = a.newLabel("jps_unpairedhigh");
        std::string lFailInvalidLow = a.newLabel("jps_invalidlow");
        std::string lFailUnpairedLow = a.newLabel("jps_unpairedlow");
        std::string lEsc = a.newLabel("jps_esc");
        std::string lEscSame = a.newLabel("jps_escsame");
        std::string lEscB = a.newLabel("jps_escb");
        std::string lEscF = a.newLabel("jps_escf");
        std::string lEscN = a.newLabel("jps_escn");
        std::string lEscR = a.newLabel("jps_escr");
        std::string lEscT = a.newLabel("jps_esct");
        std::string lEscU = a.newLabel("jps_escu");
        std::string lCheckLow = a.newLabel("jps_checklow");
        std::string lAppendCp = a.newLabel("jps_appendcp");
        auto failTo = [&](const std::string& msgLabel, const std::string& target) {
            a.mov(R8, Mem::at(RBP, S_POS));
            a.mov(R9, Mem::at(RBP, S_CTX));
            a.mov(Mem::at(R9, 16), R8);
            a.mov(RDI, Mem::at(RBP, S_CTX));
            x64JsonHstr(a, RSI, msgLabel);
            a.call("h_rt_json__fail");
            a.jmp(target);
        };
        a.bind("h_rt_json__parse_string");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 80);
        a.mov(Mem::at(RBP, S_CTX), RDI);
        a.mov(R8, Mem::at(RDI, 0));
        a.mov(Mem::at(RBP, S_S), R8);
        a.mov(R8, Mem::at(RDI, 8));
        a.mov(Mem::at(RBP, S_LEN), R8);
        a.mov(R8, Mem::at(RDI, 16));
        a.mov(Mem::at(RBP, S_POS), R8);
        // Must start with '"'.
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R8, RCX);
        a.jcc(GE, lFailExpected);
        a.mov(R9, Mem::at(RBP, S_S));
        a.add(R9, R8);
        a.ldrb(R10, R9, 0);
        a.cmpImm(R10, 34);
        a.jcc(NE, lFailExpected);
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        // Allocate maxOut + 8 where maxOut = len - pos.
        a.mov(RDI, Mem::at(RBP, S_LEN));
        a.sub(RDI, R8);
        a.addImm(RDI, 8);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_BASE), RAX);
        a.addImm(RAX, 8);
        a.mov(Mem::at(RBP, S_DST), RAX);
        a.bind(lLoop);
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.cmp(R8, R9);
        a.jcc(GE, lFailUnterm);
        a.mov(R10, Mem::at(RBP, S_S));
        a.add(R10, R8);
        a.ldrb(R11, R10, 0);
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        a.cmpImm(R11, 34);
        a.jcc(E, lDone);
        a.cmpImm(R11, 0x20);
        a.jcc(B, lFailCtrl);
        a.cmpImm(R11, 92);
        a.jcc(E, lEsc);
        // Plain byte.
        a.mov(R10, Mem::at(RBP, S_DST));
        a.strb(R11, R10, 0);
        a.inc(R10);
        a.mov(Mem::at(RBP, S_DST), R10);
        a.jmp(lLoop);
        // Escape sequence.
        a.bind(lEsc);
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.cmp(R8, R9);
        a.jcc(GE, lFailUntermEsc);
        a.mov(R10, Mem::at(RBP, S_S));
        a.add(R10, R8);
        a.ldrb(R11, R10, 0);
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        a.cmpImm(R11, 34);
        a.jcc(E, lEscSame);
        a.cmpImm(R11, 92);
        a.jcc(E, lEscSame);
        a.cmpImm(R11, 47);
        a.jcc(E, lEscSame);
        a.cmpImm(R11, 98);
        a.jcc(E, lEscB);
        a.cmpImm(R11, 102);
        a.jcc(E, lEscF);
        a.cmpImm(R11, 110);
        a.jcc(E, lEscN);
        a.cmpImm(R11, 114);
        a.jcc(E, lEscR);
        a.cmpImm(R11, 116);
        a.jcc(E, lEscT);
        a.cmpImm(R11, 117);
        a.jcc(E, lEscU);
        a.jmp(lFailInvalidEsc);
        a.bind(lEscSame);
        a.mov(R10, Mem::at(RBP, S_DST));
        a.strb(R11, R10, 0);
        a.inc(R10);
        a.mov(Mem::at(RBP, S_DST), R10);
        a.jmp(lLoop);
        a.bind(lEscB);
        a.movImm(R11, 8);
        a.jmp(lEscSame);
        a.bind(lEscF);
        a.movImm(R11, 12);
        a.jmp(lEscSame);
        a.bind(lEscN);
        a.movImm(R11, 10);
        a.jmp(lEscSame);
        a.bind(lEscR);
        a.movImm(R11, 13);
        a.jmp(lEscSame);
        a.bind(lEscT);
        a.movImm(R11, 9);
        a.jmp(lEscSame);
        // \uXXXX with surrogate pair handling.
        a.bind(lEscU);
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(R9, Mem::at(RBP, S_CTX));
        a.mov(Mem::at(R9, 16), R8);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__readhex4");  // RAX = ok, RDX = cp
        a.mov(R8, Mem::at(RBP, S_CTX));
        a.mov(R9, Mem::at(R8, 16));
        a.mov(Mem::at(RBP, S_POS), R9);
        a.test(RAX, RAX);
        a.jcc(E, lRetFail);
        a.mov(Mem::at(RBP, S_C), RDX);
        a.cmpImm(RDX, 0xD800);
        a.jcc(L, lCheckLow);
        a.cmpImm(RDX, 0xDBFF);
        a.jcc(G, lCheckLow);
        // Need a "\uXXXX" low surrogate starting at pos.
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(R9, R8);
        a.addImm(R9, 1);
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R9, RCX);
        a.jcc(GE, lFailUnpairedHigh);
        a.mov(R10, Mem::at(RBP, S_S));
        a.add(R10, R8);
        a.ldrb(R11, R10, 0);
        a.cmpImm(R11, 92);
        a.jcc(NE, lFailUnpairedHigh);
        a.ldrb(R11, R10, 1);
        a.cmpImm(R11, 117);
        a.jcc(NE, lFailUnpairedHigh);
        a.addImm(R8, 2);
        a.mov(Mem::at(RBP, S_POS), R8);
        a.mov(R9, Mem::at(RBP, S_CTX));
        a.mov(Mem::at(R9, 16), R8);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__readhex4");
        a.mov(R8, Mem::at(RBP, S_CTX));
        a.mov(R9, Mem::at(R8, 16));
        a.mov(Mem::at(RBP, S_POS), R9);
        a.test(RAX, RAX);
        a.jcc(E, lRetFail);
        a.mov(Mem::at(RBP, S_LO), RDX);
        a.cmpImm(RDX, 0xDC00);
        a.jcc(L, lFailInvalidLow);
        a.cmpImm(RDX, 0xDFFF);
        a.jcc(G, lFailInvalidLow);
        // cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00)
        a.mov(RAX, Mem::at(RBP, S_C));
        a.subImm(RAX, 0xD800);
        a.shlImm(RAX, 10);
        a.mov(RCX, Mem::at(RBP, S_LO));
        a.subImm(RCX, 0xDC00);
        a.add(RAX, RCX);
        a.addImm(RAX, 0x10000);
        a.mov(Mem::at(RBP, S_C), RAX);
        a.jmp(lAppendCp);
        // Lone low surrogate?
        a.bind(lCheckLow);
        a.cmpImm(RDX, 0xDC00);
        a.jcc(L, lAppendCp);
        a.cmpImm(RDX, 0xDFFF);
        a.jcc(G, lAppendCp);
        a.jmp(lFailUnpairedLow);
        // Encode UTF-8.
        a.bind(lAppendCp);
        a.mov(RDI, Mem::at(RBP, S_C));
        a.mov(RSI, Mem::at(RBP, S_DST));
        a.call("h_rt_json__append_utf8");
        a.mov(Mem::at(RBP, S_DST), RAX);
        a.jmp(lLoop);
        // Failure paths.
        a.bind(lFailExpected);
        failTo(d.msgExpectedString, lRetFail);
        a.bind(lFailUnterm);
        failTo(d.msgUnterminatedString, lRetFail);
        a.bind(lFailCtrl);
        failTo(d.msgUnescapedControl, lRetFail);
        a.bind(lFailUntermEsc);
        failTo(d.msgUnterminatedEscape, lRetFail);
        a.bind(lFailInvalidEsc);
        failTo(d.msgInvalidEscape, lRetFail);
        a.bind(lFailUnpairedHigh);
        failTo(d.msgUnpairedHigh, lRetFail);
        a.bind(lFailInvalidLow);
        failTo(d.msgInvalidLow, lRetFail);
        a.bind(lFailUnpairedLow);
        failTo(d.msgUnpairedLow, lRetFail);
        a.bind(lRetFail);
        a.xor_(RAX, RAX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lDone);
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(R9, Mem::at(RBP, S_CTX));
        a.mov(Mem::at(R9, 16), R8);
        a.mov(RAX, Mem::at(RBP, S_DST));
        a.mov(R8, Mem::at(RBP, S_BASE));
        a.sub(RAX, R8);
        a.subImm(RAX, 8);
        a.mov(Mem::at(R8, 0), RAX);
        a.mov(RAX, R8);
        a.addImm(RAX, 8);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json__parse_number(RDI=ctx) -> RAX = Json node, or 0 on error.
    {
        const int S_CTX = -8, S_S = -16, S_LEN = -24, S_POS = -32, S_START = -40,
                  S_ISFLOAT = -48, S_TOKEN = -56, S_TMP = -64;
        std::string lFailInvalid = a.newLabel("jpn_invalid");
        std::string lFailLeadingZero = a.newLabel("jpn_leadingzero");
        std::string lFailFraction = a.newLabel("jpn_fraction");
        std::string lFailExponent = a.newLabel("jpn_exponent");
        std::string lFailRange = a.newLabel("jpn_range");
        std::string lRetFail = a.newLabel("jpn_retfail");
        std::string lRetNode = a.newLabel("jpn_retnode");
        std::string lAfterMinus = a.newLabel("jpn_afterminus");
        std::string lNonzero = a.newLabel("jpn_nonzero");
        std::string lDigLoop = a.newLabel("jpn_digloop");
        std::string lAfterInt = a.newLabel("jpn_afterint");
        std::string lFracLoop = a.newLabel("jpn_fracloop");
        std::string lCheckExp = a.newLabel("jpn_checkexp");
        std::string lExpStart = a.newLabel("jpn_expstart");
        std::string lExpSign = a.newLabel("jpn_expsign");
        std::string lExpDigits = a.newLabel("jpn_expdigits");
        std::string lExpLoop = a.newLabel("jpn_exploop");
        std::string lNumberDone = a.newLabel("jpn_numberdone");
        std::string lTryFloat = a.newLabel("jpn_tryfloat");
        auto failPos = [&](const std::string& msgLabel, const std::string& target) {
            a.mov(R8, Mem::at(RBP, S_POS));
            a.mov(R9, Mem::at(RBP, S_CTX));
            a.mov(Mem::at(R9, 16), R8);
            a.mov(RDI, Mem::at(RBP, S_CTX));
            x64JsonHstr(a, RSI, msgLabel);
            a.call("h_rt_json__fail");
            a.jmp(target);
        };
        auto loadS = [&]() {
            a.mov(R10, Mem::at(RBP, S_S));
        };
        (void)loadS;
        a.bind("h_rt_json__parse_number");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 80);
        a.mov(Mem::at(RBP, S_CTX), RDI);
        a.mov(R8, Mem::at(RDI, 0));
        a.mov(Mem::at(RBP, S_S), R8);
        a.mov(R8, Mem::at(RDI, 8));
        a.mov(Mem::at(RBP, S_LEN), R8);
        a.mov(R8, Mem::at(RDI, 16));
        a.mov(Mem::at(RBP, S_POS), R8);
        a.mov(Mem::at(RBP, S_START), R8);
        a.movImm(R9, 0);
        a.mov(Mem::at(RBP, S_ISFLOAT), R9);
        // Optional '-'.
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R8, RCX);
        a.jcc(GE, lAfterMinus);
        a.mov(R9, Mem::at(RBP, S_S));
        a.add(R9, R8);
        a.ldrb(R10, R9, 0);
        a.cmpImm(R10, 45);
        a.jcc(NE, lAfterMinus);
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        a.bind(lAfterMinus);
        // Integer part: at least one digit.
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R8, RCX);
        a.jcc(GE, lFailInvalid);
        a.mov(R9, Mem::at(RBP, S_S));
        a.add(R9, R8);
        a.ldrb(R10, R9, 0);
        a.mov(R11, R10);
        a.subImm(R11, 48);
        a.cmpImm(R11, 9);
        a.jcc(A, lFailInvalid);
        a.cmpImm(R10, 48);
        a.jcc(NE, lNonzero);
        // Leading zero: consume it, then reject an immediately following digit.
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R8, RCX);
        a.jcc(GE, lAfterInt);
        a.mov(R9, Mem::at(RBP, S_S));
        a.add(R9, R8);
        a.ldrb(R10, R9, 0);
        a.mov(R11, R10);
        a.subImm(R11, 48);
        a.cmpImm(R11, 9);
        a.jcc(BE, lFailLeadingZero);
        a.jmp(lAfterInt);
        a.bind(lNonzero);
        a.bind(lDigLoop);
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R8, RCX);
        a.jcc(GE, lAfterInt);
        a.mov(R9, Mem::at(RBP, S_S));
        a.add(R9, R8);
        a.ldrb(R10, R9, 0);
        a.mov(R11, R10);
        a.subImm(R11, 48);
        a.cmpImm(R11, 9);
        a.jcc(A, lAfterInt);
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        a.jmp(lDigLoop);
        a.bind(lAfterInt);
        // Optional fraction.
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R8, RCX);
        a.jcc(GE, lCheckExp);
        a.mov(R9, Mem::at(RBP, S_S));
        a.add(R9, R8);
        a.ldrb(R10, R9, 0);
        a.cmpImm(R10, 46);
        a.jcc(NE, lCheckExp);
        a.movImm(R11, 1);
        a.mov(Mem::at(RBP, S_ISFLOAT), R11);
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R8, RCX);
        a.jcc(GE, lFailFraction);
        a.mov(R9, Mem::at(RBP, S_S));
        a.add(R9, R8);
        a.ldrb(R10, R9, 0);
        a.mov(R11, R10);
        a.subImm(R11, 48);
        a.cmpImm(R11, 9);
        a.jcc(A, lFailFraction);
        a.bind(lFracLoop);
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R8, RCX);
        a.jcc(GE, lCheckExp);
        a.mov(R9, Mem::at(RBP, S_S));
        a.add(R9, R8);
        a.ldrb(R10, R9, 0);
        a.mov(R11, R10);
        a.subImm(R11, 48);
        a.cmpImm(R11, 9);
        a.jcc(A, lCheckExp);
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        a.jmp(lFracLoop);
        a.bind(lCheckExp);
        // Optional exponent.
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R8, RCX);
        a.jcc(GE, lNumberDone);
        a.mov(R9, Mem::at(RBP, S_S));
        a.add(R9, R8);
        a.ldrb(R10, R9, 0);
        a.cmpImm(R10, 101);
        a.jcc(E, lExpStart);
        a.cmpImm(R10, 69);
        a.jcc(NE, lNumberDone);
        a.bind(lExpStart);
        a.movImm(R11, 1);
        a.mov(Mem::at(RBP, S_ISFLOAT), R11);
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R8, RCX);
        a.jcc(GE, lFailExponent);
        a.mov(R9, Mem::at(RBP, S_S));
        a.add(R9, R8);
        a.ldrb(R10, R9, 0);
        a.cmpImm(R10, 43);
        a.jcc(E, lExpSign);
        a.cmpImm(R10, 45);
        a.jcc(NE, lExpDigits);
        a.bind(lExpSign);
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        a.bind(lExpDigits);
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R8, RCX);
        a.jcc(GE, lFailExponent);
        a.mov(R9, Mem::at(RBP, S_S));
        a.add(R9, R8);
        a.ldrb(R10, R9, 0);
        a.mov(R11, R10);
        a.subImm(R11, 48);
        a.cmpImm(R11, 9);
        a.jcc(A, lFailExponent);
        a.bind(lExpLoop);
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R8, RCX);
        a.jcc(GE, lNumberDone);
        a.mov(R9, Mem::at(RBP, S_S));
        a.add(R9, R8);
        a.ldrb(R10, R9, 0);
        a.mov(R11, R10);
        a.subImm(R11, 48);
        a.cmpImm(R11, 9);
        a.jcc(A, lNumberDone);
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        a.jmp(lExpLoop);
        a.bind(lNumberDone);
        a.mov(R8, Mem::at(RBP, S_POS));
        a.mov(R9, Mem::at(RBP, S_CTX));
        a.mov(Mem::at(R9, 16), R8);
        // token = s[start..pos)
        a.mov(RDI, Mem::at(RBP, S_S));
        a.mov(R9, Mem::at(RBP, S_START));
        a.add(RDI, R9);
        a.mov(RSI, R8);
        a.sub(RSI, R9);
        a.call("h_rt_str_from_buf");
        a.mov(Mem::at(RBP, S_TOKEN), RAX);
        // Integers first; fall back to Float on overflow.
        a.mov(R8, Mem::at(RBP, S_ISFLOAT));
        a.test(R8, R8);
        a.jcc(NE, lTryFloat);
        a.mov(RDI, Mem::at(RBP, S_TOKEN));
        a.call("h_rt_str_parse_int");  // RAX = value, RDX = 0 ok / 1 invalid
        a.mov(Mem::at(RBP, S_TMP), RAX);
        a.test(RDX, RDX);
        a.jcc(NE, lTryFloat);
        a.movImm(RDI, 2);
        a.mov(RSI, Mem::at(RBP, S_TMP));
        a.call("h_rt_json__alloc_node");
        a.jmp(lRetNode);
        a.bind(lTryFloat);
        a.mov(RDI, Mem::at(RBP, S_TOKEN));
        a.call("h_rt_str_parse_float_json");  // RAX = Option<Float>
        a.mov(R8, Mem::at(RAX, 0));
        a.test(R8, R8);
        a.jcc(NE, lFailRange);
        a.mov(RSI, Mem::at(RAX, 8));
        a.movImm(RDI, 3);
        a.call("h_rt_json__alloc_node");
        a.jmp(lRetNode);
        a.bind(lFailInvalid);
        failPos(d.msgInvalidNumber, lRetFail);
        a.bind(lFailLeadingZero);
        failPos(d.msgLeadingZero, lRetFail);
        a.bind(lFailFraction);
        failPos(d.msgInvalidFraction, lRetFail);
        a.bind(lFailExponent);
        failPos(d.msgInvalidExponent, lRetFail);
        a.bind(lFailRange);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        x64JsonHstr(a, RSI, d.msgNumberOutOfRange);
        a.call("h_rt_json__fail");
        a.bind(lRetFail);
        a.xor_(RAX, RAX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lRetNode);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json__parse_value(RDI=ctx, RSI=depth) -> RAX = Json node, or 0.
    {
        const int S_CTX = -8, S_DEPTH = -16, S_NODE = -24, S_S = -32, S_LEN = -40,
                  S_POS = -48, S_C = -56, S_KEY = -64, S_VAL = -72;
        std::string lRetZero = a.newLabel("jpv_retzero");
        std::string lRetNode = a.newLabel("jpv_retnode");
        std::string lDepthOk = a.newLabel("jpv_depthok");
        std::string lHaveChar = a.newLabel("jpv_havechar");
        std::string lParseStr = a.newLabel("jpv_str");
        std::string lParseArr = a.newLabel("jpv_arr");
        std::string lParseObj = a.newLabel("jpv_obj");
        std::string lParseNum = a.newLabel("jpv_num");
        std::string lLitNull = a.newLabel("jpv_null");
        std::string lLitTrue = a.newLabel("jpv_true");
        std::string lLitFalse = a.newLabel("jpv_false");
        std::string lFailLiteral = a.newLabel("jpv_faillit");
        std::string lFailEnd = a.newLabel("jpv_failend");
        std::string lFailDeep = a.newLabel("jpv_faildeep");
        std::string lFailUnexpected = a.newLabel("jpv_failunexpected");
        auto failTo = [&](const std::string& msgLabel, const std::string& target) {
            a.mov(RDI, Mem::at(RBP, S_CTX));
            x64JsonHstr(a, RSI, msgLabel);
            a.call("h_rt_json__fail");
            a.jmp(target);
        };
        auto reload = [&]() {
            a.mov(R8, Mem::at(RBP, S_CTX));
            a.mov(R9, Mem::at(R8, 0));
            a.mov(Mem::at(RBP, S_S), R9);
            a.mov(R9, Mem::at(R8, 8));
            a.mov(Mem::at(RBP, S_LEN), R9);
            a.mov(R9, Mem::at(R8, 16));
            a.mov(Mem::at(RBP, S_POS), R9);
        };
        auto storePos = [&]() {
            a.mov(R8, Mem::at(RBP, S_POS));
            a.mov(R9, Mem::at(RBP, S_CTX));
            a.mov(Mem::at(R9, 16), R8);
        };
        a.bind("h_rt_json__parse_value");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 96);
        a.mov(Mem::at(RBP, S_CTX), RDI);
        a.mov(Mem::at(RBP, S_DEPTH), RSI);
        // Depth check happens before skipWs.
        a.cmpImm(RSI, 512);
        a.jcc(G, lFailDeep);
        a.bind(lDepthOk);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__skipws");
        reload();
        a.mov(R9, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R9, RCX);
        a.jcc(L, lHaveChar);
        a.jmp(lFailEnd);
        a.bind(lHaveChar);
        a.mov(R10, Mem::at(RBP, S_S));
        a.add(R10, R9);
        a.ldrb(R11, R10, 0);
        a.mov(Mem::at(RBP, S_C), R11);
        a.cmpImm(R11, 110);
        a.jcc(E, lLitNull);
        a.cmpImm(R11, 116);
        a.jcc(E, lLitTrue);
        a.cmpImm(R11, 102);
        a.jcc(E, lLitFalse);
        a.cmpImm(R11, 34);
        a.jcc(E, lParseStr);
        a.cmpImm(R11, 91);
        a.jcc(E, lParseArr);
        a.cmpImm(R11, 123);
        a.jcc(E, lParseObj);
        a.cmpImm(R11, 45);
        a.jcc(E, lParseNum);
        a.mov(RAX, R11);
        a.subImm(RAX, 48);
        a.cmpImm(RAX, 9);
        a.jcc(BE, lParseNum);
        a.jmp(lFailUnexpected);
        // ---- literals ----
        auto emitLiteral = [&](const std::string& litHdr, int litLen, int tag, int payload) {
            a.mov(RDI, Mem::at(RBP, S_S));
            a.mov(RSI, Mem::at(RBP, S_POS));
            a.mov(RDX, Mem::at(RBP, S_LEN));
            x64JsonHstr(a, RCX, litHdr);
            a.call("h_rt_json__match_lit");
            a.test(RAX, RAX);
            a.jcc(E, lFailLiteral);
            a.mov(R8, Mem::at(RBP, S_POS));
            a.addImm(R8, litLen);
            a.mov(Mem::at(RBP, S_POS), R8);
            a.mov(R9, Mem::at(RBP, S_CTX));
            a.mov(Mem::at(R9, 16), R8);
            a.movImm(RDI, tag);
            a.movImm(RSI, payload);
            a.call("h_rt_json__alloc_node");
            a.jmp(lRetNode);
        };
        a.bind(lLitNull);
        emitLiteral(d.litNull, 4, 0, 0);
        a.bind(lLitTrue);
        emitLiteral(d.litTrue, 4, 1, 1);
        a.bind(lLitFalse);
        emitLiteral(d.litFalse, 5, 1, 0);
        // ---- string ----
        a.bind(lParseStr);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__parse_string");
        a.mov(Mem::at(RBP, S_NODE), RAX);
        a.test(RAX, RAX);
        a.jcc(E, lRetZero);
        a.movImm(RDI, 4);
        a.mov(RSI, RAX);
        a.call("h_rt_json__alloc_node");
        a.jmp(lRetNode);
        // ---- number ----
        a.bind(lParseNum);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__parse_number");
        a.jmp(lRetNode);
        // ---- array ----
        a.bind(lParseArr);
        a.mov(R8, Mem::at(RBP, S_POS));
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        storePos();
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__skipws");
        reload();
        std::string lArrNonEmpty = a.newLabel("jpv_arrne");
        std::string lArrLoop = a.newLabel("jpv_arrloop");
        std::string lArrComma = a.newLabel("jpv_arrcomma");
        std::string lArrClose = a.newLabel("jpv_arrclose");
        std::string lArrUnterminated = a.newLabel("jpv_arrunterm");
        std::string lArrExpect = a.newLabel("jpv_arrexpect");
        std::string lArrDone = a.newLabel("jpv_arrdone");
        a.mov(R9, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R9, RCX);
        a.jcc(GE, lArrNonEmpty);
        a.mov(R10, Mem::at(RBP, S_S));
        a.add(R10, R9);
        a.ldrb(R11, R10, 0);
        a.cmpImm(R11, 93);
        a.jcc(NE, lArrNonEmpty);
        // Empty array.
        a.inc(R9);
        a.mov(Mem::at(RBP, S_POS), R9);
        storePos();
        a.xor_(RDI, RDI);
        a.call("h_rt_arr_new");
        a.mov(Mem::at(RBP, S_NODE), RAX);
        a.movImm(RDI, 5);
        a.mov(RSI, RAX);
        a.call("h_rt_json__alloc_node");
        a.jmp(lRetNode);
        a.bind(lArrNonEmpty);
        a.xor_(RDI, RDI);
        a.call("h_rt_arr_new");
        a.mov(Mem::at(RBP, S_NODE), RAX);
        a.bind(lArrLoop);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, Mem::at(RBP, S_DEPTH));
        a.inc(RSI);
        a.call("h_rt_json__parse_value");
        a.test(RAX, RAX);
        a.jcc(E, lRetZero);
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, S_NODE));
        a.call("h_rt_arr_push");
        a.mov(Mem::at(RBP, S_NODE), RAX);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__skipws");
        reload();
        a.mov(R9, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R9, RCX);
        a.jcc(GE, lArrUnterminated);
        a.mov(R10, Mem::at(RBP, S_S));
        a.add(R10, R9);
        a.ldrb(R11, R10, 0);
        a.cmpImm(R11, 44);
        a.jcc(E, lArrComma);
        a.cmpImm(R11, 93);
        a.jcc(E, lArrClose);
        a.jmp(lArrExpect);
        a.bind(lArrComma);
        a.inc(R9);
        a.mov(Mem::at(RBP, S_POS), R9);
        storePos();
        a.jmp(lArrLoop);
        a.bind(lArrClose);
        a.inc(R9);
        a.mov(Mem::at(RBP, S_POS), R9);
        storePos();
        a.jmp(lArrDone);
        a.bind(lArrUnterminated);
        failTo(d.msgUnterminatedArray, lRetZero);
        a.bind(lArrExpect);
        failTo(d.msgExpectedCommaBracket, lRetZero);
        a.bind(lArrDone);
        a.movImm(RDI, 5);
        a.mov(RSI, Mem::at(RBP, S_NODE));
        a.call("h_rt_json__alloc_node");
        a.jmp(lRetNode);
        // ---- object ----
        a.bind(lParseObj);
        a.mov(R8, Mem::at(RBP, S_POS));
        a.inc(R8);
        a.mov(Mem::at(RBP, S_POS), R8);
        storePos();
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__skipws");
        reload();
        std::string lObjNonEmpty = a.newLabel("jpv_objne");
        std::string lObjLoop = a.newLabel("jpv_objloop");
        std::string lObjComma = a.newLabel("jpv_objcomma");
        std::string lObjClose = a.newLabel("jpv_objclose");
        std::string lObjUnterminated = a.newLabel("jpv_objunterm");
        std::string lObjExpectedKey = a.newLabel("jpv_objexpkey");
        std::string lObjExpectedColon = a.newLabel("jpv_objexpcolon");
        std::string lObjExpectedSep = a.newLabel("jpv_objexpsep");
        std::string lObjDone = a.newLabel("jpv_objdone");
        a.mov(R9, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R9, RCX);
        a.jcc(GE, lObjNonEmpty);
        a.mov(R10, Mem::at(RBP, S_S));
        a.add(R10, R9);
        a.ldrb(R11, R10, 0);
        a.cmpImm(R11, 125);
        a.jcc(NE, lObjNonEmpty);
        // Empty object.
        a.inc(R9);
        a.mov(Mem::at(RBP, S_POS), R9);
        storePos();
        a.xor_(RDI, RDI);
        a.call("h_rt_map_new");
        a.mov(Mem::at(RBP, S_NODE), RAX);
        a.movImm(RDI, 6);
        a.mov(RSI, RAX);
        a.call("h_rt_json__alloc_node");
        a.jmp(lRetNode);
        a.bind(lObjNonEmpty);
        a.xor_(RDI, RDI);
        a.call("h_rt_map_new");
        a.mov(Mem::at(RBP, S_NODE), RAX);
        a.bind(lObjLoop);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__skipws");
        reload();
        a.mov(R9, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R9, RCX);
        a.jcc(GE, lObjExpectedKey);
        a.mov(R10, Mem::at(RBP, S_S));
        a.add(R10, R9);
        a.ldrb(R11, R10, 0);
        a.cmpImm(R11, 34);
        a.jcc(NE, lObjExpectedKey);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__parse_string");
        a.mov(Mem::at(RBP, S_KEY), RAX);
        a.test(RAX, RAX);
        a.jcc(E, lRetZero);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__skipws");
        reload();
        a.mov(R9, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R9, RCX);
        a.jcc(GE, lObjExpectedColon);
        a.mov(R10, Mem::at(RBP, S_S));
        a.add(R10, R9);
        a.ldrb(R11, R10, 0);
        a.cmpImm(R11, 58);
        a.jcc(NE, lObjExpectedColon);
        a.inc(R9);
        a.mov(Mem::at(RBP, S_POS), R9);
        storePos();
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, Mem::at(RBP, S_DEPTH));
        a.inc(RSI);
        a.call("h_rt_json__parse_value");
        a.mov(Mem::at(RBP, S_VAL), RAX);
        a.test(RAX, RAX);
        a.jcc(E, lRetZero);
        a.mov(RDI, Mem::at(RBP, S_NODE));
        a.mov(RSI, Mem::at(RBP, S_KEY));
        a.mov(RDX, Mem::at(RBP, S_VAL));
        a.movAbs(RCX, "h_rt_str_eq");
        a.call("h_rt_map_set");
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__skipws");
        reload();
        a.mov(R9, Mem::at(RBP, S_POS));
        a.mov(RCX, Mem::at(RBP, S_LEN));
        a.cmp(R9, RCX);
        a.jcc(GE, lObjUnterminated);
        a.mov(R10, Mem::at(RBP, S_S));
        a.add(R10, R9);
        a.ldrb(R11, R10, 0);
        a.cmpImm(R11, 44);
        a.jcc(E, lObjComma);
        a.cmpImm(R11, 125);
        a.jcc(E, lObjClose);
        a.jmp(lObjExpectedSep);
        a.bind(lObjComma);
        a.inc(R9);
        a.mov(Mem::at(RBP, S_POS), R9);
        storePos();
        a.jmp(lObjLoop);
        a.bind(lObjClose);
        a.inc(R9);
        a.mov(Mem::at(RBP, S_POS), R9);
        storePos();
        a.jmp(lObjDone);
        a.bind(lObjUnterminated);
        failTo(d.msgUnterminatedObject, lRetZero);
        a.bind(lObjExpectedKey);
        failTo(d.msgExpectedObjKey, lRetZero);
        a.bind(lObjExpectedColon);
        failTo(d.msgExpectedColon, lRetZero);
        a.bind(lObjExpectedSep);
        failTo(d.msgExpectedCommaBrace, lRetZero);
        a.bind(lObjDone);
        a.movImm(RDI, 6);
        a.mov(RSI, Mem::at(RBP, S_NODE));
        a.call("h_rt_json__alloc_node");
        a.jmp(lRetNode);
        // ---- failure paths ----
        a.bind(lFailLiteral);
        failTo(d.msgInvalidLiteral, lRetZero);
        a.bind(lFailEnd);
        failTo(d.msgUnexpectedEnd, lRetZero);
        a.bind(lFailDeep);
        failTo(d.msgNestingTooDeep, lRetZero);
        a.bind(lFailUnexpected);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, Mem::at(RBP, S_C));
        a.call("h_rt_json__fail_unexpected");
        a.jmp(lRetZero);
        a.bind(lRetZero);
        a.xor_(RAX, RAX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lRetNode);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json_parse(RDI = input String) -> RAX = Result<Json,String>
    {
        const int S_IN = -8, S_CTX = -16, S_NODE = -24;
        std::string lParsedOk = a.newLabel("jparse_ok");
        std::string lTrailing = a.newLabel("jparse_trailing");
        a.bind("h_rt_json_parse");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        a.mov(Mem::at(RBP, S_IN), RDI);
        a.movImm(RDI, 32);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, S_CTX), RAX);
        a.mov(R9, Mem::at(RBP, S_IN));
        a.mov(Mem::at(RAX, 0), R9);
        a.mov(R10, Mem::at(R9, -8));
        a.mov(Mem::at(RAX, 8), R10);
        a.movImm(R10, 0);
        a.mov(Mem::at(RAX, 16), R10);
        a.mov(Mem::at(RAX, 24), R10);
        // Parse the root value at depth 0.
        a.mov(RDI, RAX);
        a.xor_(RSI, RSI);
        a.call("h_rt_json__parse_value");
        a.mov(Mem::at(RBP, S_NODE), RAX);
        a.test(RAX, RAX);
        a.jcc(NE, lParsedOk);
        // Failure: Err(ctx->err).
        a.mov(R8, Mem::at(RBP, S_CTX));
        a.mov(RSI, Mem::at(R8, 24));
        a.movImm(RDI, 1);
        a.call("h_rt_json__alloc_node");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lParsedOk);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__skipws");
        a.mov(R8, Mem::at(RBP, S_CTX));
        a.mov(R9, Mem::at(R8, 16));
        a.mov(R10, Mem::at(R8, 8));
        a.cmp(R9, R10);
        a.jcc(NE, lTrailing);
        // Ok(node).
        a.movImm(RDI, 0);
        a.mov(RSI, Mem::at(RBP, S_NODE));
        a.call("h_rt_json__alloc_node");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lTrailing);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        x64JsonHstr(a, RSI, d.msgTrailing);
        a.call("h_rt_json__fail");
        a.mov(R8, Mem::at(RBP, S_CTX));
        a.mov(RSI, Mem::at(R8, 24));
        a.movImm(RDI, 1);
        a.call("h_rt_json__alloc_node");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }
}

// h_rt_json__format_double(RDI = double bits) -> RAX = String.
// Exact port of emitFormatDouble in native_rt_json.cpp (shortest round-trip
// digits via big-integer decimal extraction + binary search over precision
// using h_rt_str_parse_float_core; libstdc++ to_chars general style with the
// JSON ".0" rule; non-finite -> "null"; +/-0 -> "0.0"/"-0.0").
// RBX points at the frame during the body and is preserved for callers; the
// internal fmt_* subroutines read the parent frame through RBX.
static void emitX64JsonFormatDouble(Asm& a, const X64JsonData& d) {
    using namespace x64;
    constexpr int LIMBS_OFF = 0;
    constexpr int CHUNKS_OFF = 768;
    constexpr int DIGITS_OFF = 1536;
    constexpr int CAND_OFF = 2304;
    constexpr int OUT_OFF = 2360;
    constexpr int ABS_OFF = 2704;
    constexpr int TRYKK_OFF = 2720;
    constexpr int BESTP_OFF = 2728;
    constexpr int BESTK_OFF = 2736;
    constexpr int CURD_OFF = 2744;
    constexpr int BESTD_OFF = 2768;
    constexpr int SIGN_OFF = 2816;
    constexpr int F_OFF = 2824;
    constexpr int K_OFF = 2840;
    constexpr int D_OFF = 2848;
    constexpr int T0_OFF = 2856;
    constexpr int T1_OFF = 2864;
    constexpr int T2_OFF = 2872;
    constexpr int T4_OFF = 2888;
    constexpr int T5_OFF = 2896;
    constexpr int T6_OFF = 2904;
    constexpr int T8_OFF = 2920;
    constexpr int FRAME = 3072;

    // ---- h_rt_json__fmt_round(RDI=p) -> RAX=kk; CURD = rounded digits ----
    {
        std::string lCp = a.newLabel("jfr_cp");
        std::string lCpDone = a.newLabel("jfr_cpdone");
        std::string lPad = a.newLabel("jfr_pad");
        std::string lPadDone = a.newLabel("jfr_paddone");
        std::string lRet = a.newLabel("jfr_ret");
        std::string lHaveUp = a.newLabel("jfr_haveup");
        std::string lNoUp = a.newLabel("jfr_noup");
        std::string lIncStart = a.newLabel("jfr_incstart");
        std::string lRest = a.newLabel("jfr_rest");
        std::string lRestDone = a.newLabel("jfr_restdone");
        std::string lCarry = a.newLabel("jfr_carry");
        std::string lCarryInc = a.newLabel("jfr_carryinc");
        std::string lAllNine = a.newLabel("jfr_allnine");
        std::string lCarryDone = a.newLabel("jfr_carrydone");
        std::string lZl = a.newLabel("jfr_zl");
        std::string lZd = a.newLabel("jfr_zldone");
        a.bind("h_rt_json__fmt_round");
        a.mov(R9, RDI);
        a.mov(R11, Mem::at(RBX, D_OFF));
        a.cmp(R9, R11);
        a.cmov(L, R11, R9);
        a.mov(RSI, RBX);
        a.addImm(RSI, DIGITS_OFF);
        a.mov(RDI, RBX);
        a.addImm(RDI, CURD_OFF);
        a.movImm(R10, 0);
        a.bind(lCp);
        a.cmp(R10, R11);
        a.jcc(GE, lCpDone);
        a.mov(RAX, RSI);
        a.add(RAX, R10);
        a.ldrb(RCX, RAX, 0);
        a.mov(RAX, RDI);
        a.add(RAX, R10);
        a.strb(RCX, RAX, 0);
        a.inc(R10);
        a.jmp(lCp);
        a.bind(lCpDone);
        a.bind(lPad);
        a.cmp(R10, R9);
        a.jcc(GE, lPadDone);
        a.mov(RAX, RDI);
        a.add(RAX, R10);
        a.movImm(RCX, 0);
        a.strb(RCX, RAX, 0);
        a.inc(R10);
        a.jmp(lPad);
        a.bind(lPadDone);
        a.mov(R8, Mem::at(RBX, K_OFF));
        a.mov(R11, Mem::at(RBX, D_OFF));
        a.cmp(R9, R11);
        a.jcc(GE, lRet);
        a.mov(RSI, RBX);
        a.addImm(RSI, DIGITS_OFF);
        a.mov(RAX, RSI);
        a.add(RAX, R9);
        a.ldrb(RCX, RAX, 0);
        a.cmpImm(RCX, 5);
        a.jcc(G, lHaveUp);
        a.jcc(L, lNoUp);
        a.mov(R10, R9);
        a.inc(R10);
        a.bind(lRest);
        a.mov(R11, Mem::at(RBX, D_OFF));
        a.cmp(R10, R11);
        a.jcc(GE, lRestDone);
        a.mov(RAX, RSI);
        a.add(RAX, R10);
        a.ldrb(RCX, RAX, 0);
        a.test(RCX, RCX);
        a.jcc(NE, lHaveUp);
        a.inc(R10);
        a.jmp(lRest);
        a.bind(lRestDone);
        a.mov(R10, R9);
        a.dec(R10);
        a.mov(RAX, RDI);
        a.add(RAX, R10);
        a.ldrb(RCX, RAX, 0);
        a.testImm(RCX, 1);
        a.jcc(NE, lHaveUp);
        a.jmp(lNoUp);
        a.bind(lHaveUp);
        a.movImm(RCX, 1);
        a.jmp(lIncStart);
        a.bind(lNoUp);
        a.movImm(RCX, 0);
        a.bind(lIncStart);
        a.test(RCX, RCX);
        a.jcc(E, lRet);
        a.mov(R10, R9);
        a.dec(R10);
        a.bind(lCarry);
        a.mov(RAX, RDI);
        a.add(RAX, R10);
        a.ldrb(RCX, RAX, 0);
        a.cmpImm(RCX, 9);
        a.jcc(NE, lCarryInc);
        a.movImm(RDX, 0);
        a.strb(RDX, RAX, 0);
        a.test(R10, R10);
        a.jcc(E, lAllNine);
        a.dec(R10);
        a.jmp(lCarry);
        a.bind(lCarryInc);
        a.inc(RCX);
        a.strb(RCX, RAX, 0);
        a.jmp(lCarryDone);
        a.bind(lAllNine);
        a.mov(RAX, RDI);
        a.movImm(RCX, 1);
        a.strb(RCX, RAX, 0);
        a.movImm(R10, 1);
        a.bind(lZl);
        a.cmp(R10, R9);
        a.jcc(GE, lZd);
        a.mov(RAX, RDI);
        a.add(RAX, R10);
        a.movImm(RCX, 0);
        a.strb(RCX, RAX, 0);
        a.inc(R10);
        a.jmp(lZl);
        a.bind(lZd);
        a.inc(R8);
        a.bind(lCarryDone);
        a.bind(lRet);
        a.mov(RAX, R8);
        a.ret();
    }

    // ---- h_rt_json__fmt_test(RDI=p, RSI=kk) -> RAX = 1 if the p-digit
    // decimal in CURD with exponent kk round-trips to |v| (ABS_OFF), else 0.
    {
        std::string lCp = a.newLabel("jft_cp");
        std::string lCpDone = a.newLabel("jft_cpdone");
        std::string lEpos = a.newLabel("jft_epos");
        std::string lUnder100 = a.newLabel("jft_u100");
        std::string lChk = a.newLabel("jft_chk");
        std::string lNo = a.newLabel("jft_no");
        std::string lExit = a.newLabel("jft_exit");
        a.bind("h_rt_json__fmt_test");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        a.mov(Mem::at(RBP, -8), RDI);
        a.mov(Mem::at(RBX, TRYKK_OFF), RSI);
        a.mov(R9, RSI);
        a.mov(R10, RDI);
        a.dec(R10);
        a.sub(R9, R10);  // E = kk - (p-1)
        a.movImm(R10, 0);
        a.mov(RSI, RBX);
        a.addImm(RSI, CURD_OFF);
        a.mov(RDI, RBX);
        a.addImm(RDI, CAND_OFF + 8);
        a.bind(lCp);
        a.mov(RAX, Mem::at(RBP, -8));
        a.cmp(R10, RAX);
        a.jcc(GE, lCpDone);
        a.mov(RAX, RSI);
        a.add(RAX, R10);
        a.ldrb(RCX, RAX, 0);
        a.addImm(RCX, 48);
        a.mov(RAX, RDI);
        a.add(RAX, R10);
        a.strb(RCX, RAX, 0);
        a.inc(R10);
        a.jmp(lCp);
        a.bind(lCpDone);
        a.mov(R11, RDI);
        a.add(R11, R10);
        a.movImm(RAX, 101);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.test(R9, R9);
        a.jcc(NS, lEpos);
        a.movImm(RAX, 45);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.neg(R9);
        a.bind(lEpos);
        a.movImm(R10, 100);
        a.cmp(R9, R10);
        a.jcc(L, lUnder100);
        a.mov(RAX, R9);
        a.xor_(RDX, RDX);
        a.div(R10);
        a.mov(RCX, RAX);
        a.imul(RCX, R10);
        a.sub(R9, RCX);
        a.addImm(RAX, 48);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.bind(lUnder100);
        a.movImm(R10, 10);
        a.mov(RAX, R9);
        a.xor_(RDX, RDX);
        a.div(R10);
        a.mov(RCX, RAX);
        a.imul(RCX, R10);
        a.sub(R9, RCX);
        a.addImm(RAX, 48);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.addImm(R9, 48);
        a.strb(R9, R11, 0);
        a.inc(R11);
        a.mov(R9, R11);
        a.mov(R10, RBX);
        a.addImm(R10, CAND_OFF + 8);
        a.sub(R9, R10);
        a.mov(R10, RBX);
        a.mov(Mem::at(R10, CAND_OFF), R9);
        a.mov(RDI, RBX);
        a.addImm(RDI, CAND_OFF + 8);
        a.call("h_rt_str_parse_float_core");
        a.test(RAX, RAX);
        a.jcc(E, lChk);
        a.cmpImm(RAX, 2);
        a.jcc(NE, lNo);
        a.bind(lChk);
        a.mov(R9, Mem::at(RBX, ABS_OFF));
        a.cmp(RDX, R9);
        a.jcc(NE, lNo);
        a.movImm(RAX, 1);
        a.jmp(lExit);
        a.bind(lNo);
        a.xor_(RAX, RAX);
        a.bind(lExit);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // ---- h_rt_json__fmt_try(RDI=p) -> RAX = 1/0 ----
    {
        a.bind("h_rt_json__fmt_try");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        a.mov(Mem::at(RBP, -8), RDI);
        a.call("h_rt_json__fmt_round");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, -8));
        a.call("h_rt_json__fmt_test");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // ---- h_rt_json__fmt_trunc(RDI=p) -> RAX=k; CURD = first p digits ----
    {
        std::string lCp = a.newLabel("jfu_cp");
        std::string lCpDone = a.newLabel("jfu_cpdone");
        std::string lPad = a.newLabel("jfu_pad");
        std::string lPadDone = a.newLabel("jfu_paddone");
        a.bind("h_rt_json__fmt_trunc");
        a.mov(R9, RDI);
        a.mov(R11, Mem::at(RBX, D_OFF));
        a.cmp(R9, R11);
        a.cmov(L, R11, R9);
        a.mov(RSI, RBX);
        a.addImm(RSI, DIGITS_OFF);
        a.mov(RDI, RBX);
        a.addImm(RDI, CURD_OFF);
        a.movImm(R10, 0);
        a.bind(lCp);
        a.cmp(R10, R11);
        a.jcc(GE, lCpDone);
        a.mov(RAX, RSI);
        a.add(RAX, R10);
        a.ldrb(RCX, RAX, 0);
        a.mov(RAX, RDI);
        a.add(RAX, R10);
        a.strb(RCX, RAX, 0);
        a.inc(R10);
        a.jmp(lCp);
        a.bind(lCpDone);
        a.bind(lPad);
        a.cmp(R10, R9);
        a.jcc(GE, lPadDone);
        a.mov(RAX, RDI);
        a.add(RAX, R10);
        a.movImm(RCX, 0);
        a.strb(RCX, RAX, 0);
        a.inc(R10);
        a.jmp(lPad);
        a.bind(lPadDone);
        a.mov(RAX, Mem::at(RBX, K_OFF));
        a.ret();
    }

    // ---- h_rt_json__fmt_inc(RDI=p, RSI=kk) -> RAX=new kk; CURD += 1 ----
    {
        std::string lLoop = a.newLabel("jfi_loop");
        std::string lInc = a.newLabel("jfi_inc");
        std::string lAll9 = a.newLabel("jfi_all9");
        std::string lDone = a.newLabel("jfi_done");
        std::string lZl = a.newLabel("jfi_zl");
        std::string lZld = a.newLabel("jfi_zld");
        a.bind("h_rt_json__fmt_inc");
        a.mov(R9, RDI);
        a.mov(R10, RSI);
        a.mov(RDI, RBX);
        a.addImm(RDI, CURD_OFF);
        a.mov(R11, R9);
        a.dec(R11);
        a.bind(lLoop);
        a.mov(RAX, RDI);
        a.add(RAX, R11);
        a.ldrb(RCX, RAX, 0);
        a.cmpImm(RCX, 9);
        a.jcc(NE, lInc);
        a.movImm(RDX, 0);
        a.strb(RDX, RAX, 0);
        a.test(R11, R11);
        a.jcc(E, lAll9);
        a.dec(R11);
        a.jmp(lLoop);
        a.bind(lInc);
        a.inc(RCX);
        a.strb(RCX, RAX, 0);
        a.jmp(lDone);
        a.bind(lAll9);
        a.movImm(RCX, 1);
        a.strb(RCX, RDI, 0);
        a.movImm(R11, 1);
        a.bind(lZl);
        a.cmp(R11, R9);
        a.jcc(GE, lZld);
        a.mov(RAX, RDI);
        a.add(RAX, R11);
        a.movImm(RDX, 0);
        a.strb(RDX, RAX, 0);
        a.inc(R11);
        a.jmp(lZl);
        a.bind(lZld);
        a.inc(R10);
        a.bind(lDone);
        a.mov(RAX, R10);
        a.ret();
    }

    // ---- h_rt_json__format_double ----
    {
        std::string lRet = a.newLabel("jfd_ret");
        std::string lFinite = a.newLabel("jfd_finite");
        std::string lNonzero = a.newLabel("jfd_nonzero");
        std::string lZpos = a.newLabel("jfd_zpos");
        std::string lSubnormal = a.newLabel("jfd_subnormal");
        std::string lUnpacked = a.newLabel("jfd_unpacked");
        std::string lNegE = a.newLabel("jfd_nege");
        std::string lM13 = a.newLabel("jfd_m13");
        std::string lM1 = a.newLabel("jfd_m1");
        std::string lExtract = a.newLabel("jfd_extract");
        std::string lShiftChk = a.newLabel("jfd_shiftchk");
        std::string lShiftLoop = a.newLabel("jfd_shiftloop");
        std::string lNoSrc = a.newLabel("jfd_nosrc");
        std::string lStoreV = a.newLabel("jfd_storev");
        std::string lFindTop = a.newLabel("jfd_findtop");
        std::string lFindTopDone = a.newLabel("jfd_findtopdone");
        std::string lDivChunk = a.newLabel("jfd_divchunk");
        std::string lDivLimb = a.newLabel("jfd_divlimb");
        std::string lDivLimbDone = a.newLabel("jfd_divlimbdone");
        std::string lShrinkTop = a.newLabel("jfd_shrinktop");
        std::string lExtractDone = a.newLabel("jfd_extractdone");
        std::string lMsLoop = a.newLabel("jfd_msloop");
        std::string lMsDone = a.newLabel("jfd_msdone");
        std::string lFillChunk = a.newLabel("jfd_fillchunk");
        std::string lCntOk = a.newLabel("jfd_fillcntok");
        std::string lFillDigit = a.newLabel("jfd_filldigit");
        std::string lFillNext = a.newLabel("jfd_fillnext");
        std::string lFillDone = a.newLabel("jfd_filldone");
        std::string lBsLoop = a.newLabel("jfd_bsloop");
        std::string lBsFail = a.newLabel("jfd_bsfail");
        std::string lBsDone = a.newLabel("jfd_bsdone");
        std::string lCp1 = a.newLabel("jfd_cp1");
        std::string lCp1Done = a.newLabel("jfd_cp1done");
        std::string lPrevDone = a.newLabel("jfd_prevdone");
        std::string lPrevTruncOk = a.newLabel("jfd_prevtruncok");
        std::string lCp2 = a.newLabel("jfd_cp2");
        std::string lCp2Done = a.newLabel("jfd_cp2done");
        std::string lTrim = a.newLabel("jfd_trim");
        std::string lTrimDone = a.newLabel("jfd_trimdone");
        std::string lNoSign = a.newLabel("jfd_nosign");
        std::string lFixedNeg = a.newLabel("jfd_fixedneg");
        std::string lFixedInt = a.newLabel("jfd_fixedint");
        std::string lFixedLenDone = a.newLabel("jfd_fixedlendone");
        std::string lNoPt = a.newLabel("jfd_nopt");
        std::string lAbsOk = a.newLabel("jfd_absok");
        std::string lSciPath = a.newLabel("jfd_sci");
        std::string lFixedPos = a.newLabel("jfd_fixedpos");
        std::string lFixedInt2 = a.newLabel("jfd_fixedint2");
        std::string lFz = a.newLabel("jfd_fz");
        std::string lFzDone = a.newLabel("jfd_fzdone");
        std::string lFnegOut = a.newLabel("jfd_fnegout");
        std::string lFnegDone = a.newLabel("jfd_fnegdone");
        std::string lFInt = a.newLabel("jfd_fint");
        std::string lFIntDone = a.newLabel("jfd_fintdone");
        std::string lFFrac = a.newLabel("jfd_ffrac");
        std::string lExact = a.newLabel("jfd_exactint");
        std::string lExactDone = a.newLabel("jfd_exactdone");
        std::string lFixedEnd = a.newLabel("jfd_fixedend");
        std::string lSciNoPt = a.newLabel("jfd_scinopt");
        std::string lSciLoop = a.newLabel("jfd_sciloop");
        std::string lSciDone = a.newLabel("jfd_scidone");
        std::string lExpPos = a.newLabel("jfd_exppos");
        std::string lExpAbs = a.newLabel("jfd_expabs");
        std::string lExp2 = a.newLabel("jfd_exp2");
        std::string lOCopy = a.newLabel("jfd_ocopy");
        std::string lOCopyDone = a.newLabel("jfd_ocopydone");
        auto emitMulSmall = [&]() {
            const std::string lLoop = a.newLabel("jfd_ms");
            a.mov(RSI, RBX);
            a.addImm(RSI, LIMBS_OFF);
            a.movImm(R8, 0);
            a.movImm(R9, 0);
            a.movImm(RDX, 0xFFFFFFFF);
            a.bind(lLoop);
            a.mov(RAX, Mem::indexed(RSI, R9, 8, 0));
            a.mov(R10, Mem::at(RBX, T6_OFF));
            a.imul(RAX, R10);
            a.add(RAX, R8);
            a.mov(R11, RAX);
            a.and_(R11, RDX);
            a.mov(Mem::indexed(RSI, R9, 8, 0), R11);
            a.mov(R8, RAX);
            a.shrImm(R8, 32);
            a.inc(R9);
            a.cmpImm(R9, 96);
            a.jcc(L, lLoop);
        };
        a.bind("h_rt_json__format_double");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RBX);
        a.subImm(RSP, FRAME + 8);
        a.mov(RBX, RSP);
        a.mov(Mem::at(RBX, T8_OFF), RDI);
        // Non-finite -> "null".
        a.movImm(R9, 0x7FF0000000000000ULL);
        a.mov(R10, RDI);
        a.and_(R10, R9);
        a.cmp(R10, R9);
        a.jcc(NE, lFinite);
        x64JsonHstr(a, RAX, d.litNull);
        a.jmp(lRet);
        a.bind(lFinite);
        // Zero -> "0.0" / "-0.0".
        a.movImm(R9, 0x7FFFFFFFFFFFFFFFULL);
        a.mov(R10, RDI);
        a.and_(R10, R9);
        a.test(R10, R10);
        a.jcc(NE, lNonzero);
        a.mov(R11, RDI);
        a.shrImm(R11, 63);
        a.test(R11, R11);
        a.jcc(E, lZpos);
        x64JsonHstr(a, RAX, d.negZeroFloat);
        a.jmp(lRet);
        a.bind(lZpos);
        x64JsonHstr(a, RAX, d.zeroFloat);
        a.jmp(lRet);
        a.bind(lNonzero);
        a.mov(Mem::at(RBX, ABS_OFF), R10);
        // ---- unpack ----
        a.mov(R8, Mem::at(RBX, T8_OFF));
        a.mov(R9, R8);
        a.shrImm(R9, 63);
        a.mov(Mem::at(RBX, SIGN_OFF), R9);
        a.mov(R10, Mem::at(RBX, ABS_OFF));
        a.mov(R11, R10);
        a.shrImm(R11, 52);
        a.movImm(RCX, 0x000FFFFFFFFFFFFFULL);
        a.and_(R10, RCX);
        a.test(R11, R11);
        a.jcc(E, lSubnormal);
        a.movImm(RCX, 1ULL << 52);
        a.mov(R8, R10);
        a.or_(R8, RCX);
        a.mov(R9, R11);
        a.subImm(R9, 1075);
        a.cmpImm(R9, 0);
        a.jcc(L, lNegE);
        a.movImm(RCX, 0);
        a.mov(Mem::at(RBX, F_OFF), RCX);
        a.mov(Mem::at(RBX, T0_OFF), R9);
        a.jmp(lUnpacked);
        a.bind(lNegE);
        a.mov(RCX, R9);
        a.neg(RCX);
        a.mov(Mem::at(RBX, F_OFF), RCX);
        a.movImm(RCX, 0);
        a.mov(Mem::at(RBX, T0_OFF), RCX);
        a.jmp(lUnpacked);
        a.bind(lSubnormal);
        a.mov(R8, R10);
        a.movImm(RCX, 1074);
        a.mov(Mem::at(RBX, F_OFF), RCX);
        a.movImm(RCX, 0);
        a.mov(Mem::at(RBX, T0_OFF), RCX);
        a.bind(lUnpacked);
        a.mov(Mem::at(RBX, T5_OFF), R8);
        // ---- M = m * 5^f or m << e, 96 32-bit limbs in 8-byte slots ----
        a.movImm(RCX, 0xFFFFFFFF);
        a.mov(R9, R8);
        a.and_(R9, RCX);
        a.mov(Mem::at(RBX, LIMBS_OFF + 0), R9);
        a.mov(R9, R8);
        a.shrImm(R9, 32);
        a.mov(Mem::at(RBX, LIMBS_OFF + 8), R9);
        a.movImm(R10, 2);
        a.xor_(R9, R9);
        std::string lZLimbs = a.newLabel("jfd_zlimbs");
        std::string lZLimbsDone = a.newLabel("jfd_zlimbsdone");
        a.bind(lZLimbs);
        a.cmpImm(R10, 96);
        a.jcc(GE, lZLimbsDone);
        a.mov(RAX, RBX);
        a.addImm(RAX, LIMBS_OFF);
        a.mov(Mem::indexed(RAX, R10, 8, 0), R9);
        a.inc(R10);
        a.jmp(lZLimbs);
        a.bind(lZLimbsDone);
        std::string lMulDone = a.newLabel("jfd_muldone");
        a.mov(R8, Mem::at(RBX, F_OFF));
        a.test(R8, R8);
        a.jcc(E, lShiftChk);
        a.mov(Mem::at(RBX, T1_OFF), R8);  // working copy; F_OFF stays = f
        a.bind(lM13);
        a.mov(R8, Mem::at(RBX, T1_OFF));
        a.cmpImm(R8, 13);
        a.jcc(L, lM1);
        a.movImm(R9, 1220703125);
        a.mov(Mem::at(RBX, T6_OFF), R9);
        emitMulSmall();
        a.mov(R8, Mem::at(RBX, T1_OFF));
        a.subImm(R8, 13);
        a.mov(Mem::at(RBX, T1_OFF), R8);
        a.jmp(lM13);
        a.bind(lM1);
        a.mov(R8, Mem::at(RBX, T1_OFF));
        a.test(R8, R8);
        a.jcc(E, lMulDone);
        a.movImm(R9, 5);
        a.mov(Mem::at(RBX, T6_OFF), R9);
        emitMulSmall();
        a.mov(R8, Mem::at(RBX, T1_OFF));
        a.dec(R8);
        a.mov(Mem::at(RBX, T1_OFF), R8);
        a.jmp(lM1);
        a.bind(lMulDone);
        a.jmp(lExtract);
        a.bind(lShiftChk);
        a.mov(R8, Mem::at(RBX, T0_OFF));
        a.test(R8, R8);
        a.jcc(E, lExtract);
        a.mov(R9, R8);
        a.shrImm(R9, 5);
        a.mov(R10, R8);
        a.andImm(R10, 31);
        a.mov(RSI, RBX);
        a.addImm(RSI, LIMBS_OFF);
        a.movImm(R11, 95);
        a.movImm(RDX, 0xFFFFFFFF);
        a.bind(lShiftLoop);
        a.mov(RAX, R11);
        a.sub(RAX, R9);
        a.cmpImm(RAX, 0);
        a.jcc(L, lNoSrc);
        a.mov(RDI, Mem::indexed(RSI, RAX, 8, 0));
        a.mov(RCX, R10);
        a.shlCl(RDI);
        a.test(R10, R10);
        a.jcc(E, lStoreV);
        a.test(RAX, RAX);
        a.jcc(E, lStoreV);
        a.dec(RAX);
        a.mov(RAX, Mem::indexed(RSI, RAX, 8, 0));
        a.movImm(RCX, 32);
        a.sub(RCX, R10);
        a.shrCl(RAX);
        a.or_(RDI, RAX);
        a.jmp(lStoreV);
        a.bind(lNoSrc);
        a.xor_(RDI, RDI);
        a.bind(lStoreV);
        a.and_(RDI, RDX);
        a.mov(Mem::indexed(RSI, R11, 8, 0), RDI);
        a.test(R11, R11);
        a.jcc(E, lExtract);
        a.dec(R11);
        a.jmp(lShiftLoop);
        // ---- extract base-10^9 chunks of M ----
        a.bind(lExtract);
        a.mov(RSI, RBX);
        a.addImm(RSI, LIMBS_OFF);
        a.movImm(R9, 96);
        a.bind(lFindTop);
        a.test(R9, R9);
        a.jcc(E, lFindTopDone);
        a.mov(RAX, R9);
        a.dec(RAX);
        a.mov(RCX, Mem::indexed(RSI, RAX, 8, 0));
        a.test(RCX, RCX);
        a.jcc(NE, lFindTopDone);
        a.dec(R9);
        a.jmp(lFindTop);
        a.bind(lFindTopDone);
        a.mov(Mem::at(RBX, T0_OFF), R9);
        a.xor_(R10, R10);
        a.movImm(R11, 1000000000);
        a.mov(RDI, RBX);
        a.addImm(RDI, CHUNKS_OFF);
        a.bind(lDivChunk);
        a.xor_(R8, R8);
        a.mov(R9, Mem::at(RBX, T0_OFF));
        a.dec(R9);
        a.bind(lDivLimb);
        a.mov(RAX, R8);
        a.shlImm(RAX, 32);
        a.mov(RCX, Mem::indexed(RSI, R9, 8, 0));
        a.or_(RAX, RCX);
        a.xor_(RDX, RDX);
        a.div(R11);
        a.mov(Mem::indexed(RSI, R9, 8, 0), RAX);
        a.mov(R8, RDX);
        a.test(R9, R9);
        a.jcc(E, lDivLimbDone);
        a.dec(R9);
        a.jmp(lDivLimb);
        a.bind(lDivLimbDone);
        a.mov(Mem::indexed(RDI, R10, 8, 0), R8);
        a.inc(R10);
        a.bind(lShrinkTop);
        a.mov(R9, Mem::at(RBX, T0_OFF));
        a.test(R9, R9);
        a.jcc(E, lExtractDone);
        a.mov(RAX, R9);
        a.dec(RAX);
        a.mov(RCX, Mem::indexed(RSI, RAX, 8, 0));
        a.test(RCX, RCX);
        a.jcc(NE, lDivChunk);
        a.dec(R9);
        a.mov(Mem::at(RBX, T0_OFF), R9);
        a.jmp(lShrinkTop);
        a.bind(lExtractDone);
        a.mov(Mem::at(RBX, T2_OFF), R10);
        // ---- digits of M, most significant first ----
        a.mov(R9, R10);
        a.dec(R9);
        a.mov(RDI, RBX);
        a.addImm(RDI, CHUNKS_OFF);
        a.mov(RAX, Mem::indexed(RDI, R9, 8, 0));
        a.movImm(R11, 1);
        a.bind(lMsLoop);
        a.cmpImm(RAX, 10);
        a.jcc(L, lMsDone);
        a.xor_(RDX, RDX);
        a.movImm(R10, 10);
        a.div(R10);
        a.inc(R11);
        a.jmp(lMsLoop);
        a.bind(lMsDone);
        a.mov(Mem::at(RBX, T4_OFF), R11);
        a.mov(R9, Mem::at(RBX, T2_OFF));
        a.dec(R9);
        a.mov(R10, R9);
        a.imul(R10, R9, 9);
        a.add(R10, R11);
        a.mov(Mem::at(RBX, D_OFF), R10);
        a.mov(R11, R10);
        a.movImm(R9, 0);
        a.mov(RSI, RBX);
        a.addImm(RSI, CHUNKS_OFF);
        a.mov(RDI, RBX);
        a.addImm(RDI, DIGITS_OFF);
        a.bind(lFillChunk);
        a.mov(RCX, Mem::at(RBX, T2_OFF));
        a.cmp(R9, RCX);
        a.jcc(GE, lFillDone);
        a.mov(R8, Mem::indexed(RSI, R9, 8, 0));
        a.movImm(R10, 9);
        a.mov(RAX, R9);
        a.inc(RAX);
        a.mov(RCX, Mem::at(RBX, T2_OFF));
        a.cmp(RAX, RCX);
        a.jcc(NE, lCntOk);
        a.mov(R10, Mem::at(RBX, T4_OFF));
        a.bind(lCntOk);
        a.mov(Mem::at(RBX, T5_OFF), R10);
        a.xor_(RCX, RCX);
        a.bind(lFillDigit);
        a.mov(R10, Mem::at(RBX, T5_OFF));
        a.cmp(RCX, R10);
        a.jcc(GE, lFillNext);
        a.movImm(R10, 10);
        a.mov(RAX, R8);
        a.xor_(RDX, RDX);
        a.div(R10);
        a.mov(R8, RAX);
        a.dec(R11);
        a.mov(RAX, RDI);
        a.add(RAX, R11);
        a.strb(RDX, RAX, 0);
        a.inc(RCX);
        a.jmp(lFillDigit);
        a.bind(lFillNext);
        a.inc(R9);
        a.jmp(lFillChunk);
        a.bind(lFillDone);
        // k = D - 1 - f
        a.mov(R9, Mem::at(RBX, D_OFF));
        a.dec(R9);
        a.mov(R8, Mem::at(RBX, F_OFF));
        a.sub(R9, R8);
        a.mov(Mem::at(RBX, K_OFF), R9);
        // ---- binary search shortest round-tripping precision p in [1,17] ----
        a.movImm(R9, 1);
        a.mov(Mem::at(RBX, T0_OFF), R9);
        a.movImm(R10, 17);
        a.mov(Mem::at(RBX, T1_OFF), R10);
        a.bind(lBsLoop);
        a.mov(R9, Mem::at(RBX, T0_OFF));
        a.mov(R10, Mem::at(RBX, T1_OFF));
        a.cmp(R9, R10);
        a.jcc(GE, lBsDone);
        a.mov(RDI, R9);
        a.add(RDI, R10);
        a.shrImm(RDI, 1);
        a.mov(Mem::at(RBX, T2_OFF), RDI);
        a.call("h_rt_json__fmt_try");
        a.mov(RDI, Mem::at(RBX, T2_OFF));
        a.test(RAX, RAX);
        a.jcc(E, lBsFail);
        a.mov(Mem::at(RBX, T1_OFF), RDI);
        a.jmp(lBsLoop);
        a.bind(lBsFail);
        a.mov(RDI, Mem::at(RBX, T2_OFF));
        a.inc(RDI);
        a.mov(Mem::at(RBX, T0_OFF), RDI);
        a.jmp(lBsLoop);
        a.bind(lBsDone);
        a.mov(RDI, Mem::at(RBX, T0_OFF));
        a.call("h_rt_json__fmt_try");
        a.mov(R9, Mem::at(RBX, T0_OFF));
        a.mov(Mem::at(RBX, BESTP_OFF), R9);
        a.mov(R10, Mem::at(RBX, TRYKK_OFF));
        a.mov(Mem::at(RBX, BESTK_OFF), R10);
        a.mov(RSI, RBX);
        a.addImm(RSI, CURD_OFF);
        a.mov(RDI, RBX);
        a.addImm(RDI, BESTD_OFF);
        a.movImm(R10, 0);
        a.bind(lCp1);
        a.cmp(R10, R9);
        a.jcc(GE, lCp1Done);
        a.mov(RAX, RSI);
        a.add(RAX, R10);
        a.ldrb(RCX, RAX, 0);
        a.mov(RAX, RDI);
        a.add(RAX, R10);
        a.strb(RCX, RAX, 0);
        a.inc(R10);
        a.jmp(lCp1);
        a.bind(lCp1Done);
        // ---- also try floor/ceil at p0 - 1 ----
        a.mov(R9, Mem::at(RBX, T0_OFF));
        a.cmpImm(R9, 1);
        a.jcc(LE, lPrevDone);
        a.dec(R9);
        a.mov(Mem::at(RBX, T1_OFF), R9);
        a.mov(RDI, R9);
        a.call("h_rt_json__fmt_trunc");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBX, T1_OFF));
        a.call("h_rt_json__fmt_test");
        a.test(RAX, RAX);
        a.jcc(NE, lPrevTruncOk);
        a.mov(RDI, Mem::at(RBX, T1_OFF));
        a.mov(RSI, Mem::at(RBX, K_OFF));
        a.call("h_rt_json__fmt_inc");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBX, T1_OFF));
        a.call("h_rt_json__fmt_test");
        a.test(RAX, RAX);
        a.jcc(E, lPrevDone);
        a.bind(lPrevTruncOk);
        a.mov(R9, Mem::at(RBX, TRYKK_OFF));
        a.mov(Mem::at(RBX, BESTK_OFF), R9);
        a.mov(R9, Mem::at(RBX, T1_OFF));
        a.mov(Mem::at(RBX, BESTP_OFF), R9);
        a.mov(RSI, RBX);
        a.addImm(RSI, CURD_OFF);
        a.mov(RDI, RBX);
        a.addImm(RDI, BESTD_OFF);
        a.movImm(R10, 0);
        a.bind(lCp2);
        a.cmp(R10, R9);
        a.jcc(GE, lCp2Done);
        a.mov(RAX, RSI);
        a.add(RAX, R10);
        a.ldrb(RCX, RAX, 0);
        a.mov(RAX, RDI);
        a.add(RAX, R10);
        a.strb(RCX, RAX, 0);
        a.inc(R10);
        a.jmp(lCp2);
        a.bind(lCp2Done);
        a.bind(lPrevDone);
        // ---- trim trailing zeros; pd -> T0, kk -> T1 ----
        a.mov(R9, Mem::at(RBX, BESTP_OFF));
        a.mov(R10, Mem::at(RBX, BESTK_OFF));
        a.mov(Mem::at(RBX, T0_OFF), R9);
        a.mov(Mem::at(RBX, T1_OFF), R10);
        a.bind(lTrim);
        a.mov(R9, Mem::at(RBX, T0_OFF));
        a.cmpImm(R9, 1);
        a.jcc(LE, lTrimDone);
        a.mov(R10, R9);
        a.dec(R10);
        a.mov(RAX, RBX);
        a.addImm(RAX, BESTD_OFF);
        a.add(RAX, R10);
        a.ldrb(RCX, RAX, 0);
        a.test(RCX, RCX);
        a.jcc(NE, lTrimDone);
        a.mov(Mem::at(RBX, T0_OFF), R10);
        a.jmp(lTrim);
        a.bind(lTrimDone);
        // ---- choose fixed vs scientific (tie -> fixed) ----
        a.mov(R11, RBX);
        a.addImm(R11, OUT_OFF);
        a.mov(R8, Mem::at(RBX, SIGN_OFF));
        a.test(R8, R8);
        a.jcc(E, lNoSign);
        a.movImm(RAX, 45);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.bind(lNoSign);
        a.mov(R8, Mem::at(RBX, T1_OFF));
        a.test(R8, R8);
        a.jcc(S, lFixedNeg);
        a.mov(R10, R8);
        a.inc(R10);
        a.mov(R9, Mem::at(RBX, T0_OFF));
        a.cmp(R9, R10);
        a.jcc(LE, lFixedInt);
        a.inc(R9);
        a.jmp(lFixedLenDone);
        a.bind(lFixedInt);
        a.mov(R9, R10);
        a.jmp(lFixedLenDone);
        a.bind(lFixedNeg);
        a.mov(R9, Mem::at(RBX, T0_OFF));
        a.sub(R9, R8);
        a.inc(R9);
        a.bind(lFixedLenDone);
        a.mov(R10, Mem::at(RBX, T0_OFF));
        a.cmpImm(R10, 1);
        a.jcc(LE, lNoPt);
        a.inc(R10);
        a.bind(lNoPt);
        a.addImm(R10, 2);
        a.mov(R8, Mem::at(RBX, T1_OFF));
        a.mov(RCX, R8);
        a.test(RCX, RCX);
        a.jcc(NS, lAbsOk);
        a.neg(RCX);
        a.bind(lAbsOk);
        a.movImm(RAX, 100);
        a.movImm(RDX, 2);
        a.movImm(RSI, 3);
        a.cmp(RCX, RAX);
        a.cmov(GE, RDX, RSI);
        a.add(R10, RDX);
        a.cmp(R9, R10);
        a.jcc(G, lSciPath);
        // ---- fixed notation ----
        a.mov(R8, Mem::at(RBX, T1_OFF));
        a.test(R8, R8);
        a.jcc(NS, lFixedPos);
        a.movImm(RAX, 48);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.movImm(RAX, 46);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.mov(RCX, R8);
        a.neg(RCX);
        a.dec(RCX);
        a.xor_(R9, R9);
        a.bind(lFz);
        a.cmp(R9, RCX);
        a.jcc(GE, lFzDone);
        a.movImm(RAX, 48);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.inc(R9);
        a.jmp(lFz);
        a.bind(lFzDone);
        a.mov(RSI, RBX);
        a.addImm(RSI, BESTD_OFF);
        a.mov(R10, Mem::at(RBX, T0_OFF));
        a.xor_(R9, R9);
        a.bind(lFnegOut);
        a.cmp(R9, R10);
        a.jcc(GE, lFnegDone);
        a.mov(RAX, RSI);
        a.add(RAX, R9);
        a.ldrb(RCX, RAX, 0);
        a.addImm(RCX, 48);
        a.strb(RCX, R11, 0);
        a.inc(R11);
        a.inc(R9);
        a.jmp(lFnegOut);
        a.bind(lFnegDone);
        a.jmp(lFixedEnd);
        a.bind(lFixedPos);
        a.mov(R10, R8);
        a.inc(R10);
        a.mov(R9, Mem::at(RBX, T0_OFF));
        a.cmp(R9, R10);
        a.jcc(LE, lFixedInt2);
        a.mov(RSI, RBX);
        a.addImm(RSI, BESTD_OFF);
        a.xor_(RCX, RCX);
        a.bind(lFInt);
        a.cmp(RCX, R10);
        a.jcc(GE, lFIntDone);
        a.mov(RAX, RSI);
        a.add(RAX, RCX);
        a.ldrb(RDX, RAX, 0);
        a.addImm(RDX, 48);
        a.strb(RDX, R11, 0);
        a.inc(R11);
        a.inc(RCX);
        a.jmp(lFInt);
        a.bind(lFIntDone);
        a.movImm(RAX, 46);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.bind(lFFrac);
        a.cmp(RCX, R9);
        a.jcc(GE, lFixedEnd);
        a.mov(RAX, RSI);
        a.add(RAX, RCX);
        a.ldrb(RDX, RAX, 0);
        a.addImm(RDX, 48);
        a.strb(RDX, R11, 0);
        a.inc(R11);
        a.inc(RCX);
        a.jmp(lFFrac);
        a.bind(lFixedInt2);
        a.mov(RSI, RBX);
        a.addImm(RSI, DIGITS_OFF);
        a.mov(R10, R8);
        a.inc(R10);
        a.xor_(RCX, RCX);
        a.bind(lExact);
        a.cmp(RCX, R10);
        a.jcc(GE, lExactDone);
        a.mov(RAX, RSI);
        a.add(RAX, RCX);
        a.ldrb(RDX, RAX, 0);
        a.addImm(RDX, 48);
        a.strb(RDX, R11, 0);
        a.inc(R11);
        a.inc(RCX);
        a.jmp(lExact);
        a.bind(lExactDone);
        a.movImm(RAX, 46);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.movImm(RAX, 48);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.jmp(lFixedEnd);
        // ---- scientific notation ----
        a.bind(lSciPath);
        a.mov(RSI, RBX);
        a.addImm(RSI, BESTD_OFF);
        a.ldrb(RAX, RSI, 0);
        a.addImm(RAX, 48);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.mov(R10, Mem::at(RBX, T0_OFF));
        a.cmpImm(R10, 1);
        a.jcc(LE, lSciNoPt);
        a.movImm(RAX, 46);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.movImm(R9, 1);
        a.bind(lSciLoop);
        a.cmp(R9, R10);
        a.jcc(GE, lSciNoPt);
        a.mov(RAX, RSI);
        a.add(RAX, R9);
        a.ldrb(RCX, RAX, 0);
        a.addImm(RCX, 48);
        a.strb(RCX, R11, 0);
        a.inc(R11);
        a.inc(R9);
        a.jmp(lSciLoop);
        a.bind(lSciNoPt);
        a.movImm(RAX, 101);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.mov(R8, Mem::at(RBX, T1_OFF));
        a.test(R8, R8);
        a.jcc(NS, lExpPos);
        a.movImm(RAX, 45);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.neg(R8);
        a.jmp(lExpAbs);
        a.bind(lExpPos);
        a.movImm(RAX, 43);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.bind(lExpAbs);
        a.movImm(R10, 100);
        a.cmp(R8, R10);
        a.jcc(L, lExp2);
        a.mov(RAX, R8);
        a.xor_(RDX, RDX);
        a.div(R10);
        a.mov(RCX, RAX);
        a.imul(RCX, R10);
        a.sub(R8, RCX);
        a.addImm(RAX, 48);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.bind(lExp2);
        a.movImm(R10, 10);
        a.mov(RAX, R8);
        a.xor_(RDX, RDX);
        a.div(R10);
        a.mov(RCX, RAX);
        a.imul(RCX, R10);
        a.sub(R8, RCX);
        a.addImm(RAX, 48);
        a.strb(RAX, R11, 0);
        a.inc(R11);
        a.addImm(R8, 48);
        a.strb(R8, R11, 0);
        a.inc(R11);
        // ---- copy the stack output into a heap H String ----
        a.bind(lFixedEnd);
        a.mov(R9, RBX);
        a.addImm(R9, OUT_OFF);
        a.mov(R10, R11);
        a.sub(R10, R9);
        a.mov(Mem::at(RBX, T0_OFF), R10);
        a.mov(Mem::at(RBX, T1_OFF), R9);
        a.mov(RDI, R10);
        a.addImm(RDI, 8);
        a.call("h_rt_alloc");
        a.mov(R10, Mem::at(RBX, T0_OFF));
        a.mov(Mem::at(RAX, 0), R10);
        a.mov(R9, Mem::at(RBX, T1_OFF));
        a.mov(RSI, R9);
        a.mov(RDI, RAX);
        a.addImm(RDI, 8);
        a.mov(RCX, R10);
        a.bind(lOCopy);
        a.test(RCX, RCX);
        a.jcc(E, lOCopyDone);
        a.ldrb(RDX, RSI, 0);
        a.strb(RDX, RDI, 0);
        a.inc(RSI);
        a.inc(RDI);
        a.dec(RCX);
        a.jmp(lOCopy);
        a.bind(lOCopyDone);
        a.addImm(RAX, 8);
        a.jmp(lRet);
        a.bind(lRet);
        a.mov(RBX, Mem::at(RBP, -8));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }
}

// Writer (stringify) internals.  wctx layout: [0]=buf, [8]=len, [16]=cap,
// [24]=reserved.  Mirrors emitWEnsure / emitWBytes / emitWByte /
// emitWStatic / emitWStr / emitWSpaces / emitWEscaped / emitWValue /
// emitFinish / emitWriteStart / emitStringifyAliases in native_rt_json.cpp.
static void emitX64JsonWriter(Asm& a, const X64JsonData& d) {
    using namespace x64;

    // h_rt_json__w_ensure(RDI=wctx, RSI=extra)
    {
        std::string lDone = a.newLabel("jwe_done");
        std::string lLoop = a.newLabel("jwe_loop");
        std::string lZero = a.newLabel("jwe_zero");
        std::string lGrow = a.newLabel("jwe_grow");
        a.bind("h_rt_json__w_ensure");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        a.mov(Mem::at(RBP, -8), RDI);
        a.mov(Mem::at(RBP, -16), RSI);
        a.mov(R8, Mem::at(RDI, 8));
        a.add(R8, RSI);
        a.mov(Mem::at(RBP, -24), R8);  // needed
        a.mov(R9, Mem::at(RDI, 16));   // cap
        a.cmp(R8, R9);
        a.jcc(LE, lDone);
        a.test(R9, R9);
        a.jcc(NE, lLoop);
        a.movImm(R9, 64);
        a.bind(lLoop);
        a.cmp(R8, R9);
        a.jcc(LE, lGrow);
        a.shlImm(R9, 1);
        a.jmp(lLoop);
        a.bind(lGrow);
        a.mov(Mem::at(RBP, -32), R9);
        a.mov(RDI, Mem::at(RBP, -8));
        a.mov(RDI, Mem::at(RDI, 0));
        a.mov(RSI, R9);
        a.call("h_rt_realloc");
        a.mov(R8, Mem::at(RBP, -8));
        a.mov(Mem::at(R8, 0), RAX);
        a.mov(R9, Mem::at(RBP, -32));
        a.mov(Mem::at(R8, 16), R9);
        a.bind(lDone);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json__w_bytes(RDI=wctx, RSI=src, RDX=n)
    {
        std::string lLoop = a.newLabel("jwb_loop");
        std::string lDone = a.newLabel("jwb_done");
        a.bind("h_rt_json__w_bytes");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        a.mov(Mem::at(RBP, -8), RDI);
        a.mov(Mem::at(RBP, -16), RSI);
        a.mov(Mem::at(RBP, -24), RDX);
        a.mov(RSI, RDX);
        a.call("h_rt_json__w_ensure");
        a.mov(R8, Mem::at(RBP, -8));
        a.mov(R9, Mem::at(R8, 0));   // buf
        a.mov(R10, Mem::at(R8, 8));  // len
        a.mov(RDI, Mem::at(RBP, -16));
        a.mov(RCX, Mem::at(RBP, -24));
        a.xor_(R11, R11);
        a.bind(lLoop);
        a.cmp(R11, RCX);
        a.jcc(GE, lDone);
        a.mov(RAX, RDI);
        a.add(RAX, R11);
        a.ldrb(RDX, RAX, 0);
        a.mov(RAX, R9);
        a.add(RAX, R10);
        a.add(RAX, R11);
        a.strb(RDX, RAX, 0);
        a.inc(R11);
        a.jmp(lLoop);
        a.bind(lDone);
        a.add(R10, RCX);
        a.mov(R8, Mem::at(RBP, -8));
        a.mov(Mem::at(R8, 8), R10);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json__w_byte(RDI=wctx, RSI=byte)
    {
        a.bind("h_rt_json__w_byte");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        a.mov(Mem::at(RBP, -8), RDI);
        a.mov(Mem::at(RBP, -16), RSI);
        a.movImm(RSI, 1);
        a.call("h_rt_json__w_ensure");
        a.mov(R8, Mem::at(RBP, -8));
        a.mov(R9, Mem::at(R8, 0));
        a.mov(R10, Mem::at(R8, 8));
        a.mov(RAX, R9);
        a.add(RAX, R10);
        a.mov(R11, Mem::at(RBP, -16));
        a.strb(R11, RAX, 0);
        a.inc(R10);
        a.mov(Mem::at(R8, 8), R10);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json__w_static(RDI=wctx, RSI=static H String pointer = header+8)
    a.bind("h_rt_json__w_static");
    a.mov(RDX, Mem::at(RSI, -8));
    a.jmp("h_rt_json__w_bytes");

    // h_rt_json__w_str(RDI=wctx, RSI=H String ptr)
    a.bind("h_rt_json__w_str");
    a.mov(RDX, Mem::at(RSI, -8));
    a.jmp("h_rt_json__w_bytes");

    // h_rt_json__w_spaces(RDI=wctx, RSI=count)
    {
        std::string lDone = a.newLabel("jwsp_done");
        std::string lLoop = a.newLabel("jwsp_loop");
        std::string lFillDone = a.newLabel("jwsp_filldone");
        a.bind("h_rt_json__w_spaces");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        a.mov(Mem::at(RBP, -8), RDI);
        a.mov(Mem::at(RBP, -16), RSI);
        a.test(RSI, RSI);
        a.jcc(LE, lDone);
        a.call("h_rt_json__w_ensure");
        a.mov(R8, Mem::at(RBP, -8));
        a.mov(R9, Mem::at(R8, 0));   // buf
        a.mov(R10, Mem::at(R8, 8));  // len
        a.movImm(R11, 32);
        a.xor_(RCX, RCX);
        a.bind(lLoop);
        a.mov(RAX, Mem::at(RBP, -16));
        a.cmp(RCX, RAX);
        a.jcc(GE, lFillDone);
        a.mov(RAX, R9);
        a.add(RAX, R10);
        a.add(RAX, RCX);
        a.strb(R11, RAX, 0);
        a.inc(RCX);
        a.jmp(lLoop);
        a.bind(lFillDone);
        a.mov(RAX, Mem::at(RBP, -16));
        a.add(R10, RAX);
        a.mov(Mem::at(R8, 8), R10);
        a.bind(lDone);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json__w_escaped(RDI=wctx, RSI=String)
    {
        const int S_CTX = -8, S_S = -16, S_LEN = -24, S_I = -32, S_C = -40,
                  S_HI = -48, S_LO = -56;
        std::string lLoop = a.newLabel("jwec_loop");
        std::string lDone = a.newLabel("jwec_done");
        std::string lQuote = a.newLabel("jwec_quote");
        std::string lBack = a.newLabel("jwec_bslash");
        std::string lB = a.newLabel("jwec_b");
        std::string lF = a.newLabel("jwec_f");
        std::string lN = a.newLabel("jwec_n");
        std::string lR = a.newLabel("jwec_r");
        std::string lT = a.newLabel("jwec_t");
        std::string lCtrl = a.newLabel("jwec_ctrl");
        std::string lPair = a.newLabel("jwec_pair");
        std::string lHiSmall = a.newLabel("jwec_hismall");
        std::string lHiDone = a.newLabel("jwec_hidone");
        std::string lLoSmall = a.newLabel("jwec_losmall");
        std::string lLoDone = a.newLabel("jwec_lodone");
        auto wbyteImm = [&](int b) {
            a.mov(RDI, Mem::at(RBP, S_CTX));
            a.movImm(RSI, b);
            a.call("h_rt_json__w_byte");
        };
        a.bind("h_rt_json__w_escaped");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 80);
        a.mov(Mem::at(RBP, S_CTX), RDI);
        a.mov(Mem::at(RBP, S_S), RSI);
        a.mov(R8, Mem::at(RSI, -8));
        a.mov(Mem::at(RBP, S_LEN), R8);
        a.movImm(R8, 0);
        a.mov(Mem::at(RBP, S_I), R8);
        wbyteImm(34);
        a.bind(lLoop);
        a.mov(R8, Mem::at(RBP, S_I));
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.cmp(R8, R9);
        a.jcc(GE, lDone);
        a.mov(R10, Mem::at(RBP, S_S));
        a.add(R10, R8);
        a.ldrb(R11, R10, 0);
        a.mov(Mem::at(RBP, S_C), R11);
        a.inc(R8);
        a.mov(Mem::at(RBP, S_I), R8);
        a.cmpImm(R11, 34);
        a.jcc(E, lQuote);
        a.cmpImm(R11, 92);
        a.jcc(E, lBack);
        a.cmpImm(R11, 8);
        a.jcc(E, lB);
        a.cmpImm(R11, 12);
        a.jcc(E, lF);
        a.cmpImm(R11, 10);
        a.jcc(E, lN);
        a.cmpImm(R11, 13);
        a.jcc(E, lR);
        a.cmpImm(R11, 9);
        a.jcc(E, lT);
        a.cmpImm(R11, 0x20);
        a.jcc(B, lCtrl);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, R11);
        a.call("h_rt_json__w_byte");
        a.jmp(lLoop);
        a.bind(lQuote);
        a.movImm(R11, 34);
        a.jmp(lPair);
        a.bind(lBack);
        a.movImm(R11, 92);
        a.jmp(lPair);
        a.bind(lB);
        a.movImm(R11, 98);
        a.jmp(lPair);
        a.bind(lF);
        a.movImm(R11, 102);
        a.jmp(lPair);
        a.bind(lN);
        a.movImm(R11, 110);
        a.jmp(lPair);
        a.bind(lR);
        a.movImm(R11, 114);
        a.jmp(lPair);
        a.bind(lT);
        a.movImm(R11, 116);
        a.bind(lPair);
        a.mov(Mem::at(RBP, S_C), R11);
        wbyteImm(92);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, Mem::at(RBP, S_C));
        a.call("h_rt_json__w_byte");
        a.jmp(lLoop);
        a.bind(lCtrl);
        a.mov(R8, Mem::at(RBP, S_C));
        a.mov(R9, R8);
        a.shrImm(R9, 4);
        a.andImm(R9, 15);
        a.andImm(R8, 15);
        a.cmpImm(R9, 10);
        a.jcc(L, lHiSmall);
        a.addImm(R9, 87);
        a.jmp(lHiDone);
        a.bind(lHiSmall);
        a.addImm(R9, 48);
        a.bind(lHiDone);
        a.cmpImm(R8, 10);
        a.jcc(L, lLoSmall);
        a.addImm(R8, 87);
        a.jmp(lLoDone);
        a.bind(lLoSmall);
        a.addImm(R8, 48);
        a.bind(lLoDone);
        a.mov(Mem::at(RBP, S_HI), R9);
        a.mov(Mem::at(RBP, S_LO), R8);
        wbyteImm(92);
        wbyteImm(117);
        wbyteImm(48);
        wbyteImm(48);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, Mem::at(RBP, S_HI));
        a.call("h_rt_json__w_byte");
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, Mem::at(RBP, S_LO));
        a.call("h_rt_json__w_byte");
        a.jmp(lLoop);
        a.bind(lDone);
        wbyteImm(34);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json__w_value(RDI=wctx, RSI=node, RDX=indent, RCX=depth)
    {
        const int S_CTX = -8, S_NODE = -16, S_INDENT = -24, S_DEPTH = -32,
                  S_TAG = -40, S_PAYLOAD = -48, S_N = -56, S_K = -64,
                  S_KEYS = -72, S_KEY = -80;
        std::string lDone = a.newLabel("jwv_done");
        std::string lNull = a.newLabel("jwv_null");
        std::string lBool = a.newLabel("jwv_bool");
        std::string lBoolFalse = a.newLabel("jwv_boolfalse");
        std::string lInt = a.newLabel("jwv_int");
        std::string lFloat = a.newLabel("jwv_float");
        std::string lString = a.newLabel("jwv_string");
        std::string lArray = a.newLabel("jwv_array");
        std::string lObject = a.newLabel("jwv_object");
        std::string lArrNonEmpty = a.newLabel("jwv_arrne");
        std::string lArrLoop = a.newLabel("jwv_arrloop");
        std::string lArrNoComma = a.newLabel("jwv_arrnc");
        std::string lArrNoIndent = a.newLabel("jwv_arrni");
        std::string lArrAfter = a.newLabel("jwv_arrafter");
        std::string lArrClose = a.newLabel("jwv_arrclose");
        std::string lObjNonEmpty = a.newLabel("jwv_objne");
        std::string lObjLoop = a.newLabel("jwv_objloop");
        std::string lObjNoComma = a.newLabel("jwv_objnc");
        std::string lObjNoIndent = a.newLabel("jwv_objni");
        std::string lObjNoSpace = a.newLabel("jwv_objnsp");
        std::string lObjAfter = a.newLabel("jwv_objafter");
        std::string lObjClose = a.newLabel("jwv_objclose");
        auto wbyte = [&](int b) {
            a.mov(RDI, Mem::at(RBP, S_CTX));
            a.movImm(RSI, b);
            a.call("h_rt_json__w_byte");
        };
        a.bind("h_rt_json__w_value");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 128);
        a.mov(Mem::at(RBP, S_CTX), RDI);
        a.mov(Mem::at(RBP, S_NODE), RSI);
        a.mov(Mem::at(RBP, S_INDENT), RDX);
        a.mov(Mem::at(RBP, S_DEPTH), RCX);
        a.mov(R8, Mem::at(RSI, 0));
        a.mov(Mem::at(RBP, S_TAG), R8);
        a.mov(R8, Mem::at(RSI, 8));
        a.mov(Mem::at(RBP, S_PAYLOAD), R8);
        a.mov(R8, Mem::at(RBP, S_TAG));
        a.cmpImm(R8, 0);
        a.jcc(E, lNull);
        a.cmpImm(R8, 1);
        a.jcc(E, lBool);
        a.cmpImm(R8, 2);
        a.jcc(E, lInt);
        a.cmpImm(R8, 3);
        a.jcc(E, lFloat);
        a.cmpImm(R8, 4);
        a.jcc(E, lString);
        a.cmpImm(R8, 5);
        a.jcc(E, lArray);
        a.cmpImm(R8, 6);
        a.jcc(E, lObject);
        a.jmp(lDone);
        a.bind(lNull);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        x64JsonHstr(a, RSI, d.litNull);
        a.call("h_rt_json__w_static");
        a.jmp(lDone);
        a.bind(lBool);
        a.mov(R8, Mem::at(RBP, S_PAYLOAD));
        a.test(R8, R8);
        a.jcc(E, lBoolFalse);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        x64JsonHstr(a, RSI, d.litTrue);
        a.call("h_rt_json__w_static");
        a.jmp(lDone);
        a.bind(lBoolFalse);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        x64JsonHstr(a, RSI, d.litFalse);
        a.call("h_rt_json__w_static");
        a.jmp(lDone);
        a.bind(lInt);
        a.mov(RDI, Mem::at(RBP, S_PAYLOAD));
        a.call("h_rt_i64_to_str");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__w_str");
        a.jmp(lDone);
        a.bind(lFloat);
        a.mov(RDI, Mem::at(RBP, S_PAYLOAD));
        a.call("h_rt_json__format_double");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.call("h_rt_json__w_str");
        a.jmp(lDone);
        a.bind(lString);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, Mem::at(RBP, S_PAYLOAD));
        a.call("h_rt_json__w_escaped");
        a.jmp(lDone);
        // ---- array ----
        a.bind(lArray);
        a.mov(R8, Mem::at(RBP, S_PAYLOAD));
        a.mov(R9, Mem::at(R8, 0));
        a.mov(Mem::at(RBP, S_N), R9);
        a.test(R9, R9);
        a.jcc(NE, lArrNonEmpty);
        wbyte(91);
        wbyte(93);
        a.jmp(lDone);
        a.bind(lArrNonEmpty);
        wbyte(91);
        a.movImm(R8, 0);
        a.mov(Mem::at(RBP, S_K), R8);
        a.bind(lArrLoop);
        a.mov(R8, Mem::at(RBP, S_K));
        a.mov(R9, Mem::at(RBP, S_N));
        a.cmp(R8, R9);
        a.jcc(GE, lArrAfter);
        a.test(R8, R8);
        a.jcc(E, lArrNoComma);
        wbyte(44);
        a.bind(lArrNoComma);
        a.mov(R8, Mem::at(RBP, S_INDENT));
        a.test(R8, R8);
        a.jcc(E, lArrNoIndent);
        wbyte(10);
        a.mov(R9, Mem::at(RBP, S_DEPTH));
        a.inc(R9);
        a.mov(R10, Mem::at(RBP, S_INDENT));
        a.imul(R9, R10);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, R9);
        a.call("h_rt_json__w_spaces");
        a.bind(lArrNoIndent);
        a.mov(R8, Mem::at(RBP, S_PAYLOAD));
        a.mov(R9, Mem::at(RBP, S_K));
        a.mov(RAX, Mem::indexed(R8, R9, 8, 16));
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, RAX);
        a.mov(RDX, Mem::at(RBP, S_INDENT));
        a.mov(RCX, Mem::at(RBP, S_DEPTH));
        a.inc(RCX);
        a.call("h_rt_json__w_value");
        a.mov(R8, Mem::at(RBP, S_K));
        a.inc(R8);
        a.mov(Mem::at(RBP, S_K), R8);
        a.jmp(lArrLoop);
        a.bind(lArrAfter);
        a.mov(R8, Mem::at(RBP, S_INDENT));
        a.test(R8, R8);
        a.jcc(E, lArrClose);
        wbyte(10);
        a.mov(R9, Mem::at(RBP, S_DEPTH));
        a.mov(R10, Mem::at(RBP, S_INDENT));
        a.imul(R9, R10);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, R9);
        a.call("h_rt_json__w_spaces");
        a.bind(lArrClose);
        wbyte(93);
        a.jmp(lDone);
        // ---- object ----
        a.bind(lObject);
        a.mov(R8, Mem::at(RBP, S_PAYLOAD));
        a.mov(R9, Mem::at(R8, 0));
        a.mov(Mem::at(RBP, S_N), R9);
        a.test(R9, R9);
        a.jcc(NE, lObjNonEmpty);
        wbyte(123);
        wbyte(125);
        a.jmp(lDone);
        a.bind(lObjNonEmpty);
        a.mov(RDI, Mem::at(RBP, S_PAYLOAD));
        a.xor_(RSI, RSI);
        a.call("h_rt_map_keys");
        a.mov(Mem::at(RBP, S_KEYS), RAX);
        a.mov(RDI, RAX);
        a.movAbs(RSI, "h_rt_str_cmp");
        a.call("h_rt_arr_sort");
        wbyte(123);
        a.movImm(R8, 0);
        a.mov(Mem::at(RBP, S_K), R8);
        a.bind(lObjLoop);
        a.mov(R8, Mem::at(RBP, S_K));
        a.mov(R9, Mem::at(RBP, S_N));
        a.cmp(R8, R9);
        a.jcc(GE, lObjAfter);
        a.test(R8, R8);
        a.jcc(E, lObjNoComma);
        wbyte(44);
        a.bind(lObjNoComma);
        a.mov(R8, Mem::at(RBP, S_INDENT));
        a.test(R8, R8);
        a.jcc(E, lObjNoIndent);
        wbyte(10);
        a.mov(R9, Mem::at(RBP, S_DEPTH));
        a.inc(R9);
        a.mov(R10, Mem::at(RBP, S_INDENT));
        a.imul(R9, R10);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, R9);
        a.call("h_rt_json__w_spaces");
        a.bind(lObjNoIndent);
        a.mov(R8, Mem::at(RBP, S_KEYS));
        a.mov(R9, Mem::at(RBP, S_K));
        a.mov(RAX, Mem::indexed(R8, R9, 8, 16));
        a.mov(Mem::at(RBP, S_KEY), RAX);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, RAX);
        a.call("h_rt_json__w_escaped");
        wbyte(58);
        a.mov(R8, Mem::at(RBP, S_INDENT));
        a.test(R8, R8);
        a.jcc(E, lObjNoSpace);
        wbyte(32);
        a.bind(lObjNoSpace);
        a.mov(RDI, Mem::at(RBP, S_PAYLOAD));
        a.mov(RSI, Mem::at(RBP, S_KEY));
        a.movAbs(RDX, "h_rt_str_eq");
        a.call("h_rt_map_get");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RDX, Mem::at(RBP, S_INDENT));
        a.mov(RCX, Mem::at(RBP, S_DEPTH));
        a.inc(RCX);
        a.call("h_rt_json__w_value");
        a.mov(R8, Mem::at(RBP, S_K));
        a.inc(R8);
        a.mov(Mem::at(RBP, S_K), R8);
        a.jmp(lObjLoop);
        a.bind(lObjAfter);
        a.mov(R8, Mem::at(RBP, S_INDENT));
        a.test(R8, R8);
        a.jcc(E, lObjClose);
        wbyte(10);
        a.mov(R9, Mem::at(RBP, S_DEPTH));
        a.mov(R10, Mem::at(RBP, S_INDENT));
        a.imul(R9, R10);
        a.mov(RDI, Mem::at(RBP, S_CTX));
        a.mov(RSI, R9);
        a.call("h_rt_json__w_spaces");
        a.bind(lObjClose);
        wbyte(125);
        a.bind(lDone);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json__finish(RDI=wctx) -> RAX = String (copies the buffer)
    a.bind("h_rt_json__finish");
    a.mov(RSI, Mem::at(RDI, 8));
    a.mov(RDI, Mem::at(RDI, 0));
    a.jmp("h_rt_str_from_buf");

    // h_rt_json__write_start(RDI=node, RSI=indent) -> RAX = String
    {
        a.bind("h_rt_json__write_start");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        a.mov(Mem::at(RBP, -8), RDI);
        a.mov(Mem::at(RBP, -16), RSI);
        a.movImm(RDI, 32);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, -24), RAX);
        a.movImm(RDI, 64);
        a.call("h_rt_alloc");
        a.mov(R8, Mem::at(RBP, -24));
        a.mov(Mem::at(R8, 0), RAX);
        a.movImm(R9, 0);
        a.mov(Mem::at(R8, 8), R9);
        a.movImm(R9, 64);
        a.mov(Mem::at(R8, 16), R9);
        a.movImm(R9, 0);
        a.mov(Mem::at(R8, 24), R9);
        a.mov(RDI, R8);
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RDX, Mem::at(RBP, -16));
        a.xor_(RCX, RCX);
        a.call("h_rt_json__w_value");
        a.mov(RDI, Mem::at(RBP, -24));
        a.call("h_rt_json__finish");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json_stringify / h_rt_json_to_string -> compact
    a.bind("h_rt_json_stringify");
    a.bind("h_rt_json_to_string");
    a.xor_(RSI, RSI);
    a.jmp("h_rt_json__write_start");
    // h_rt_json_stringify_pretty / h_rt_json_to_pretty -> 2-space indent
    a.bind("h_rt_json_stringify_pretty");
    a.bind("h_rt_json_to_pretty");
    a.movImm(RSI, 2);
    a.jmp("h_rt_json__write_start");
}

// Equality, predicates, accessors and length (mirrors emitEq / emitPredicates
// / emitAccessors in native_rt_json.cpp).
static void emitX64JsonEqAccessors(Asm& a) {
    using namespace x64;

    // h_rt_json__eq(RDI=a, RSI=b) -> RAX = 0/1
    {
        const int S_A = -8, S_B = -16, S_TA = -24, S_TB = -32, S_ARRA = -40,
                  S_ARRB = -48, S_LEN = -56, S_I = -64, S_MAPA = -72, S_MAPB = -80,
                  S_KEY = -88, S_VALA = -96;
        std::string lTrue = a.newLabel("jeq_true");
        std::string lFalse = a.newLabel("jeq_false");
        std::string lDone = a.newLabel("jeq_done");
        std::string lScalar = a.newLabel("jeq_scalar");
        std::string lFloat = a.newLabel("jeq_float");
        std::string lStr = a.newLabel("jeq_str");
        std::string lArr = a.newLabel("jeq_arr");
        std::string lObj = a.newLabel("jeq_obj");
        std::string lArrLoop = a.newLabel("jeq_arrloop");
        std::string lObjLoop = a.newLabel("jeq_objloop");
        a.bind("h_rt_json__eq");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 112);
        a.mov(Mem::at(RBP, S_A), RDI);
        a.mov(Mem::at(RBP, S_B), RSI);
        a.mov(R8, Mem::at(RDI, 0));
        a.mov(Mem::at(RBP, S_TA), R8);
        a.mov(R9, Mem::at(RSI, 0));
        a.mov(Mem::at(RBP, S_TB), R9);
        a.cmp(R8, R9);
        a.jcc(NE, lFalse);
        a.cmpImm(R8, 0);
        a.jcc(E, lTrue);
        a.cmpImm(R8, 1);
        a.jcc(E, lScalar);
        a.cmpImm(R8, 2);
        a.jcc(E, lScalar);
        a.cmpImm(R8, 3);
        a.jcc(E, lFloat);
        a.cmpImm(R8, 4);
        a.jcc(E, lStr);
        a.cmpImm(R8, 5);
        a.jcc(E, lArr);
        a.cmpImm(R8, 6);
        a.jcc(E, lObj);
        a.jmp(lFalse);
        a.bind(lScalar);
        a.mov(R8, Mem::at(RBP, S_A));
        a.mov(R8, Mem::at(R8, 8));
        a.mov(R9, Mem::at(RBP, S_B));
        a.mov(R9, Mem::at(R9, 8));
        a.cmp(R8, R9);
        a.jcc(E, lTrue);
        a.jmp(lFalse);
        a.bind(lFloat);
        a.mov(R8, Mem::at(RBP, S_A));
        a.mov(R8, Mem::at(R8, 8));
        a.mov(R9, Mem::at(RBP, S_B));
        a.mov(R9, Mem::at(R9, 8));
        a.movqToXmm(XMM0, R8);
        a.movqToXmm(XMM1, R9);
        a.ucomisd(XMM0, XMM1);
        a.setcc(E, RAX);
        a.movzx8(RAX, RAX);
        a.setcc(NP, R11);
        a.movzx8(R11, R11);
        a.and_(RAX, R11);
        a.jmp(lDone);
        a.bind(lStr);
        a.mov(RDI, Mem::at(RBP, S_A));
        a.mov(RDI, Mem::at(RDI, 8));
        a.mov(RSI, Mem::at(RBP, S_B));
        a.mov(RSI, Mem::at(RSI, 8));
        a.call("h_rt_str_eq");
        a.jmp(lDone);
        a.bind(lArr);
        a.mov(R8, Mem::at(RBP, S_A));
        a.mov(R8, Mem::at(R8, 8));
        a.mov(Mem::at(RBP, S_ARRA), R8);
        a.mov(R9, Mem::at(RBP, S_B));
        a.mov(R9, Mem::at(R9, 8));
        a.mov(Mem::at(RBP, S_ARRB), R9);
        a.mov(R10, Mem::at(R8, 0));
        a.mov(Mem::at(RBP, S_LEN), R10);
        a.mov(R11, Mem::at(R9, 0));
        a.cmp(R10, R11);
        a.jcc(NE, lFalse);
        a.movImm(R8, 0);
        a.mov(Mem::at(RBP, S_I), R8);
        a.bind(lArrLoop);
        a.mov(R8, Mem::at(RBP, S_I));
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.cmp(R8, R9);
        a.jcc(GE, lTrue);
        a.mov(R10, Mem::at(RBP, S_ARRA));
        a.mov(RDI, Mem::indexed(R10, R8, 8, 16));
        a.mov(R11, Mem::at(RBP, S_ARRB));
        a.mov(RSI, Mem::indexed(R11, R8, 8, 16));
        a.call("h_rt_json__eq");
        a.test(RAX, RAX);
        a.jcc(E, lFalse);
        a.mov(R8, Mem::at(RBP, S_I));
        a.inc(R8);
        a.mov(Mem::at(RBP, S_I), R8);
        a.jmp(lArrLoop);
        a.bind(lObj);
        a.mov(R8, Mem::at(RBP, S_A));
        a.mov(R8, Mem::at(R8, 8));
        a.mov(Mem::at(RBP, S_MAPA), R8);
        a.mov(R9, Mem::at(RBP, S_B));
        a.mov(R9, Mem::at(R9, 8));
        a.mov(Mem::at(RBP, S_MAPB), R9);
        a.mov(R10, Mem::at(R8, 0));
        a.mov(Mem::at(RBP, S_LEN), R10);
        a.mov(R11, Mem::at(R9, 0));
        a.cmp(R10, R11);
        a.jcc(NE, lFalse);
        a.movImm(R8, 0);
        a.mov(Mem::at(RBP, S_I), R8);
        a.bind(lObjLoop);
        a.mov(R8, Mem::at(RBP, S_I));
        a.mov(R9, Mem::at(RBP, S_LEN));
        a.cmp(R8, R9);
        a.jcc(GE, lTrue);
        a.mov(R10, Mem::at(RBP, S_MAPA));
        a.mov(R10, Mem::at(R10, 16));
        a.mov(R11, R8);
        a.shlImm(R11, 4);
        a.add(R10, R11);
        a.mov(RAX, Mem::at(R10, 0));
        a.mov(Mem::at(RBP, S_KEY), RAX);
        a.mov(RAX, Mem::at(R10, 8));
        a.mov(Mem::at(RBP, S_VALA), RAX);
        a.mov(RDI, Mem::at(RBP, S_MAPB));
        a.mov(RSI, Mem::at(RBP, S_KEY));
        a.movAbs(RDX, "h_rt_str_eq");
        a.call("h_rt_map_get");
        a.test(RDX, RDX);
        a.jcc(E, lFalse);
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, S_VALA));
        a.call("h_rt_json__eq");
        a.test(RAX, RAX);
        a.jcc(E, lFalse);
        a.mov(R8, Mem::at(RBP, S_I));
        a.inc(R8);
        a.mov(Mem::at(RBP, S_I), R8);
        a.jmp(lObjLoop);
        a.bind(lTrue);
        a.movImm(RAX, 1);
        a.jmp(lDone);
        a.bind(lFalse);
        a.xor_(RAX, RAX);
        a.bind(lDone);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind("h_rt_json_eq");
        a.jmp("h_rt_json__eq");
    }

    // Predicates: h_rt_json_is_null/bool/int/float/string/array/object
    {
        static const char* names[7] = {
            "h_rt_json_is_null",  "h_rt_json_is_bool",  "h_rt_json_is_int",
            "h_rt_json_is_float", "h_rt_json_is_string", "h_rt_json_is_array",
            "h_rt_json_is_object",
        };
        for (int tag = 0; tag < 7; ++tag) {
            a.bind(names[tag]);
            a.mov(R8, Mem::at(RDI, 0));
            a.cmpImm(R8, tag);
            a.setcc(E, RAX);
            a.movzx8(RAX, RAX);
            a.ret();
        }
    }

    // h_rt_json_as_bool(RDI=node) -> Option<Bool>
    {
        std::string lNone = a.newLabel("jasb_none");
        a.bind("h_rt_json_as_bool");
        a.mov(R8, Mem::at(RDI, 0));
        a.cmpImm(R8, 1);
        a.jcc(NE, lNone);
        a.mov(RDI, Mem::at(RDI, 8));
        a.jmp("h_rt_option_some");
        a.bind(lNone);
        a.jmp("h_rt_option_none");
    }

    // h_rt_json_as_int(RDI=node) -> Option<Int>
    {
        std::string lNone = a.newLabel("jasi_none");
        a.bind("h_rt_json_as_int");
        a.mov(R8, Mem::at(RDI, 0));
        a.cmpImm(R8, 2);
        a.jcc(NE, lNone);
        a.mov(RDI, Mem::at(RDI, 8));
        a.jmp("h_rt_option_some");
        a.bind(lNone);
        a.jmp("h_rt_option_none");
    }

    // h_rt_json_as_float(RDI=node) -> Option<Float> (Float or Int)
    {
        std::string lFloat = a.newLabel("jasf_float");
        std::string lInt = a.newLabel("jasf_int");
        a.bind("h_rt_json_as_float");
        a.mov(R8, Mem::at(RDI, 0));
        a.cmpImm(R8, 3);
        a.jcc(E, lFloat);
        a.cmpImm(R8, 2);
        a.jcc(E, lInt);
        a.jmp("h_rt_option_none");
        a.bind(lFloat);
        a.mov(RDI, Mem::at(RDI, 8));
        a.jmp("h_rt_option_some");
        a.bind(lInt);
        a.mov(R8, Mem::at(RDI, 8));
        a.cvtsi2sd(XMM0, R8);
        a.movqFromXmm(RDI, XMM0);
        a.jmp("h_rt_option_some");
    }

    // h_rt_json_as_string(RDI=node) -> Option<String>
    {
        std::string lNone = a.newLabel("jass_none");
        a.bind("h_rt_json_as_string");
        a.mov(R8, Mem::at(RDI, 0));
        a.cmpImm(R8, 4);
        a.jcc(NE, lNone);
        a.mov(RDI, Mem::at(RDI, 8));
        a.jmp("h_rt_option_some");
        a.bind(lNone);
        a.jmp("h_rt_option_none");
    }

    // h_rt_json_as_array(RDI=node) -> Option<Array<Json>> (copy)
    {
        std::string lNone = a.newLabel("jasa_none");
        a.bind("h_rt_json_as_array");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        a.mov(Mem::at(RBP, -8), RDI);
        a.mov(R8, Mem::at(RDI, 0));
        a.cmpImm(R8, 5);
        a.jcc(NE, lNone);
        a.mov(RDI, Mem::at(RBP, -8));
        a.mov(RDI, Mem::at(RDI, 8));
        a.call("h_rt_arr_clone");
        a.mov(RDI, RAX);
        a.call("h_rt_option_some");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lNone);
        a.call("h_rt_option_none");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json_as_object(RDI=node) -> Option<Map<String,Json>> (copy)
    {
        std::string lNone = a.newLabel("jaso_none");
        a.bind("h_rt_json_as_object");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        a.mov(Mem::at(RBP, -8), RDI);
        a.mov(R8, Mem::at(RDI, 0));
        a.cmpImm(R8, 6);
        a.jcc(NE, lNone);
        a.mov(RDI, Mem::at(RBP, -8));
        a.mov(RDI, Mem::at(RDI, 8));
        a.movAbs(RSI, "h_rt_str_eq");
        a.xor_(RDX, RDX);
        a.xor_(RCX, RCX);
        a.call("h_rt_map_clone");
        a.mov(RDI, RAX);
        a.call("h_rt_option_some");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lNone);
        a.call("h_rt_option_none");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json_get(RDI=node, RSI=key String) -> Option<Json>
    {
        std::string lNone = a.newLabel("jasg_none");
        a.bind("h_rt_json_get");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        a.mov(Mem::at(RBP, -8), RDI);
        a.mov(Mem::at(RBP, -16), RSI);
        a.mov(R8, Mem::at(RDI, 0));
        a.cmpImm(R8, 6);
        a.jcc(NE, lNone);
        a.mov(RDI, Mem::at(RBP, -8));
        a.mov(RDI, Mem::at(RDI, 8));
        a.mov(RSI, Mem::at(RBP, -16));
        a.movAbs(RDX, "h_rt_str_eq");
        a.call("h_rt_map_get");
        a.test(RDX, RDX);
        a.jcc(E, lNone);
        a.mov(RDI, RAX);
        a.call("h_rt_option_some");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lNone);
        a.call("h_rt_option_none");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_json_at(RDI=node, RSI=idx Int) -> Option<Json>
    {
        std::string lNone = a.newLabel("jasa2_none");
        a.bind("h_rt_json_at");
        a.mov(R8, Mem::at(RDI, 0));
        a.cmpImm(R8, 5);
        a.jcc(NE, lNone);
        a.cmpImm(RSI, 0);
        a.jcc(L, lNone);
        a.mov(R9, Mem::at(RDI, 8));
        a.mov(R10, Mem::at(R9, 0));
        a.cmp(RSI, R10);
        a.jcc(GE, lNone);
        a.mov(RDI, Mem::indexed(R9, RSI, 8, 16));
        a.jmp("h_rt_option_some");
        a.bind(lNone);
        a.jmp("h_rt_option_none");
    }

    // h_rt_json_len(RDI=node) -> Int
    {
        std::string lStr = a.newLabel("jlen_str");
        std::string lArr = a.newLabel("jlen_arr");
        std::string lObj = a.newLabel("jlen_obj");
        a.bind("h_rt_json_len");
        a.mov(R8, Mem::at(RDI, 0));
        a.cmpImm(R8, 4);
        a.jcc(E, lStr);
        a.cmpImm(R8, 5);
        a.jcc(E, lArr);
        a.cmpImm(R8, 6);
        a.jcc(E, lObj);
        a.xor_(RAX, RAX);
        a.ret();
        a.bind(lStr);
        a.mov(R8, Mem::at(RDI, 8));
        a.mov(RAX, Mem::at(R8, -8));
        a.ret();
        a.bind(lArr);
        a.mov(R8, Mem::at(RDI, 8));
        a.mov(RAX, Mem::at(R8, 0));
        a.ret();
        a.bind(lObj);
        a.mov(R8, Mem::at(RDI, 8));
        a.mov(RAX, Mem::at(R8, 0));
        a.ret();
    }
}

// Top-level JSON runtime emitter: all static strings/globals plus every
// h_rt_json_* label listed in the section comment above.
static void emitX64JsonRuntime(Asm& a) {
    X64JsonData d = emitX64JsonData(a);
    emitX64JsonNodeHelpers(a, d);
    emitX64JsonParser(a, d);
    emitX64JsonFormatDouble(a, d);
    emitX64JsonWriter(a, d);
    emitX64JsonEqAccessors(a);
}

// ---------------------------------------------------------------------------
// Thread / JoinHandle / Channel runtime (x86-64 Linux).
//
// Mirrors src/native_rt_thread.cpp and src/native_rt_thread.hpp (the AArch64
// reference implementation): the same ThreadState (64 bytes), Channel
// (56 bytes), queue node (16 bytes) and Option (16 bytes) layouts, the same
// queue/seq/wakeup protocol and the same panic messages.
//
// Syscalls (x86-64 Linux):
//   clone (56)   CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|CLONE_THREAD|
//                CLONE_SYSVSEM|CLONE_SETTLS|CLONE_PARENT_SETTID|
//                CLONE_CHILD_CLEARTID; stack = mmap'd 1 MiB region; tls =
//                ThreadState* (installed as the child's FS base).  x86-64
//                clone argument order differs from arm64: flags=RDI,
//                stack=RSI, parent_tidptr=RDX, child_tidptr=R10, tls=R8.
//   mmap (9)     thread stack: PROT_READ|PROT_WRITE, MAP_PRIVATE|ANONYMOUS.
//   exit (60)    ends only the calling thread (normal completion and worker
//                panic); exit_group is used only by the main-thread panic.
//   futex (202)  FUTEX_WAIT_PRIVATE / FUTEX_WAKE_PRIVATE on the join done
//                word and the channel seq word.
//   arch_prctl (158) ARCH_GET_FS reads the current thread's FS base, which
//                IS its ThreadState* for workers and 0 on the main thread
//                (emitX64Start clears FS with ARCH_SET_FS, 0). h_rt_panic
//                uses this to decide between the main-thread and worker
//                panic paths without relying on any GPR.
//   sched_yield (24)  spinlock contention backoff.
//
// Locking: the allocator spinlock and every channel spinlock are acquired
// with an atomic xchg (implicitly LOCKed on x86-64, full barrier) and
// released with a plain store (x86 TSO release store).  Every blocking wait
// snapshots the futex word under the lock, unlocks, then waits; the x86 TSO
// release store + xchg acquire pair makes the shared state visible.
//
// Calling convention: same H x64 ABI as the rest of the runtime (args in
// RDI, RSI, RDX, RCX, R8, R9, result in RAX; RBX/RBP/R12-R15 and RSP
// preserved).  Closure ABI for spawn: closure object [0]=code pointer,
// [8...]=captures; the child calls the code pointer with R10 = closure + 8
// and zero integer/SSE argument registers, exactly like a zero-argument
// closure call.
//
// Public labels:
//   h_rt_thread__lock(RDI=lock addr) / h_rt_thread__unlock(RDI=lock addr)
//   h_rt_thread__wake(RDI=futex addr) / h_rt_thread__wait(RDI=addr, RSI=val)
//   h_rt_thread_spawn(RDI=closure) -> RAX=handle (ThreadState*)
//   h_rt_thread_join(RDI=handle) -> RAX=0 (re-panics on worker error)
//   h_rt_thread_join_capture(RDI=handle) -> RAX=error msg ptr or 0
//   h_rt_channel_new() -> RAX=Channel*
//   h_rt_channel_new_cap(RDI=capacity) -> RAX=Channel*
//   h_rt_channel_send(RDI=ch, RSI=value, RDX=clone_fn_or_0)
//   h_rt_channel_try_send(RDI=ch, RSI=value, RDX=clone_fn_or_0) -> RAX=0/1
//   h_rt_channel_recv(RDI=ch) -> RAX=value
//   h_rt_channel_try_recv(RDI=ch) -> RAX=Option block
//   h_rt_channel_close(RDI=ch)
//   h_rt_channel_is_closed(RDI=ch) -> 0/1
//   h_rt_channel_is_empty(RDI=ch) -> 0/1
//   h_rt_channel_len(RDI=ch) -> RAX=count
//
// Synchronization primitives (same section, emitted for Linux with the
// thread runtime; mirror src/native_rt_thread.{hpp,cpp}, including the cell
// layouts, owner ids, futex protocols and panic texts):
//   h_rt_mutex_new(RDI=payload bits) -> RAX=Mutex* (32 bytes: lock word,
//       owner id, reserved, payload)
//   h_rt_mutex_lock(RDI=m) -> RAX=m (blocks; self-deadlock panics)
//   h_rt_mutex_trylock(RDI=m) -> RAX=1/0
//   h_rt_mutex_unlock(RDI=m) -> RAX=0 (panics if not held by this thread)
//   h_rt_rwlock_new(RDI=payload bits) -> RAX=RwLock* (24 bytes: state word,
//       writer owner, payload; writer bit = 1<<31)
//   h_rt_rwlock_read/try_read/read_unlock(RDI=rw) -> guard / 1/0 / 0
//   h_rt_rwlock_write/try_write/write_unlock(RDI=rw) -> guard / 1/0 / 0
//   h_rt_condvar_new() -> RAX=Condvar* (16 bytes: seq futex word)
//   h_rt_condvar_wait(RDI=cv, RSI=mutex) -> RAX=mutex
//   h_rt_condvar_notify_one/notify_all(RDI=cv) -> RAX=0
//   h_rt_once_new() -> RAX=Once* (16 bytes: state 0 fresh / 2 running / 1 done)
//   h_rt_once_is_done(RDI=once) -> RAX=0/1
//   h_rt_once_call_once(RDI=once, RSI=closure) -> RAX=0 (closure ABI: code
//       pointer at [closure], env R10=closure+8, zero arguments)
//   internal: h_rt_sync__owner_id() -> RAX=FS base+1 (main FS=0 -> 1, worker
//       ThreadState*+1), h_rt_sync__wake_one(RDI=futex word) (WAKE 1).
// ---------------------------------------------------------------------------
constexpr uint32_t X64_TS_CLOSURE = 0;
constexpr uint32_t X64_TS_STACK_BASE = 8;
constexpr uint32_t X64_TS_STACK_SIZE = 16;
constexpr uint32_t X64_TS_ERROR = 24;
constexpr uint32_t X64_TS_DONE = 32;
constexpr uint32_t X64_TS_TID = 40;
constexpr uint32_t X64_TS_SIZE = 64;

constexpr uint32_t X64_CH_LOCK = 0;
constexpr uint32_t X64_CH_HEAD = 8;
constexpr uint32_t X64_CH_TAIL = 16;
constexpr uint32_t X64_CH_CLOSED = 24;
constexpr uint32_t X64_CH_SEQ = 32;
constexpr uint32_t X64_CH_CAP = 40;
constexpr uint32_t X64_CH_COUNT = 48;
constexpr uint32_t X64_CH_SIZE = 56;

constexpr uint32_t X64_NODE_VALUE = 0;
constexpr uint32_t X64_NODE_NEXT = 8;
constexpr uint32_t X64_NODE_SIZE = 16;

constexpr uint32_t X64_OPTION_TAG = 0;
constexpr uint32_t X64_OPTION_PAYLOAD = 8;
constexpr uint32_t X64_OPTION_SIZE = 16;

constexpr uint32_t X64_MTX_LOCK = 0;
constexpr uint32_t X64_MTX_OWNER = 8;
constexpr uint32_t X64_MTX_RESERVED = 16;
constexpr uint32_t X64_MTX_VALUE = 24;
constexpr uint32_t X64_MTX_SIZE = 32;

constexpr uint32_t X64_RW_STATE = 0;
constexpr uint32_t X64_RW_OWNER = 8;
constexpr uint32_t X64_RW_VALUE = 16;
constexpr uint32_t X64_RW_SIZE = 24;
constexpr uint64_t X64_RW_WRITER_BIT = 1ULL << 31;

constexpr uint32_t X64_CV_SEQ = 0;
constexpr uint32_t X64_CV_SIZE = 16;

constexpr uint32_t X64_ONCE_STATE = 0;
constexpr uint32_t X64_ONCE_SIZE = 16;

constexpr uint64_t X64_THREAD_STACK_BYTES = 1ULL << 20;  // 1 MiB

// Windows W2 thread runtime: ThreadState keeps the thread HANDLE at offset 48
// (the Linux layout's tid field at 40 is unused on Windows; CreateThread gets
// lpThreadId = NULL).  Worker stacks mirror the Linux/ARM64 1 MiB thread
// stacks: CreateThread reserves 1 MiB (STACK_SIZE_PARAM_IS_A_RESERVATION) and
// commits on demand.  The PE main-thread stack keeps the 8 MiB reserve set by
// pe64::Options.
constexpr uint32_t X64_TS_HANDLE = 48;
constexpr uint64_t X64_WIN_THREAD_STACK_BYTES = 1ULL << 20;  // 1 MiB reserve
constexpr uint64_t X64_WIN_STACK_RESERVE = 0x00010000ULL;    // STACK_SIZE_PARAM_IS_A_RESERVATION
constexpr uint64_t X64_WIN_INFINITE = 0xFFFFFFFFULL;
constexpr uint64_t X64_TLS_OUT_OF_INDEXES = 0xFFFFFFFFULL;

constexpr uint64_t X64_CLONE_FLAGS =
    (1ULL << 8) |   // CLONE_VM
    (1ULL << 9) |   // CLONE_FS
    (1ULL << 10) |  // CLONE_FILES
    (1ULL << 11) |  // CLONE_SIGHAND
    (1ULL << 16) |  // CLONE_THREAD
    (1ULL << 18) |  // CLONE_SYSVSEM
    (1ULL << 19) |  // CLONE_SETTLS
    (1ULL << 20) |  // CLONE_PARENT_SETTID
    (1ULL << 21);   // CLONE_CHILD_CLEARTID

constexpr uint64_t X64_SYS_MMAP = 9;
constexpr uint64_t X64_SYS_SCHED_YIELD = 24;
constexpr uint64_t X64_SYS_CLONE = 56;
constexpr uint64_t X64_SYS_EXIT = 60;
constexpr uint64_t X64_SYS_ARCH_PRCTL = 158;
constexpr uint64_t X64_SYS_FUTEX = 202;
constexpr uint64_t X64_ARCH_SET_FS = 0x1002;
constexpr uint64_t X64_ARCH_GET_FS = 0x1003;
constexpr uint64_t X64_FUTEX_WAIT_PRIVATE = 128;
constexpr uint64_t X64_FUTEX_WAKE_PRIVATE = 129;
constexpr int32_t X64_INT_MAX = 0x7FFFFFFF;

void emitX64ThreadRuntime(Asm& a, X64RuntimeData& data) {
    std::string msgSendClosed = a.addString("send() on a closed channel");
    std::string msgRecvClosed = a.addString("recv() on a closed empty channel");
    std::string msgCap = a.addString("channel capacity must be positive");
    std::string msgCloneFail = a.addString("failed to create thread");

    // -----------------------------------------------------------------
    // Internal helpers: spinlock, futex wait/wake.  Only RAX/RCX/R11
    // (caller-saved) are clobbered so callers may keep live state in
    // RBX/R12-R15 and even in RDI/RSI/RDX/R8/R9/R10 across unlock/wait.
    // -----------------------------------------------------------------
    {
        // h_rt_thread__lock(RDI=lock address)
        a.bind("h_rt_thread__lock");
        std::string tryL = a.newLabel("lk_try");
        std::string busyL = a.newLabel("lk_busy");
        std::string acqL = a.newLabel("lk_acq");
        a.bind(tryL);
        a.movImm(RAX, 1);
        a.xchg(Mem::at(RDI, 0), RAX);  // atomically store 1, RAX = old
        a.test(RAX, RAX);
        a.jcc(E, acqL);
        a.bind(busyL);
        a.mov(RAX, Mem::at(RDI, 0));
        a.test(RAX, RAX);
        a.jcc(E, tryL);
        a.movImm(RAX, X64_SYS_SCHED_YIELD);
        a.syscall();
        a.jmp(busyL);
        a.bind(acqL);
        a.ret();
    }
    {
        // h_rt_thread__unlock(RDI=lock address): release store (TSO).
        a.bind("h_rt_thread__unlock");
        a.movImm(RAX, 0);
        a.mov(Mem::at(RDI, 0), RAX);
        a.ret();
    }
    {
        // h_rt_thread__wake(RDI=futex word address): FUTEX_WAKE_PRIVATE,
        // INT_MAX.
        a.bind("h_rt_thread__wake");
        a.movImm(RSI, X64_FUTEX_WAKE_PRIVATE);
        a.movImm(RDX, static_cast<uint64_t>(X64_INT_MAX));
        a.movImm(R10, 0);
        a.movImm(R8, 0);
        a.movImm(R9, 0);
        a.movImm(RAX, X64_SYS_FUTEX);
        a.syscall();
        a.ret();
    }
    {
        // h_rt_thread__wait(RDI=futex word address, RSI=expected):
        // FUTEX_WAIT_PRIVATE with a NULL timeout.  Returns 0 on wake or a
        // negative errno (-EAGAIN / -EINTR); callers re-check state.
        a.bind("h_rt_thread__wait");
        a.mov(RDX, RSI);
        a.movImm(RSI, X64_FUTEX_WAIT_PRIVATE);
        a.movImm(R10, 0);
        a.movImm(R8, 0);
        a.movImm(R9, 0);
        a.movImm(RAX, X64_SYS_FUTEX);
        a.syscall();
        a.ret();
    }

    // -----------------------------------------------------------------
    // Threads
    // -----------------------------------------------------------------

    // h_rt_thread_spawn(RDI=closure) -> RAX=handle (ThreadState*)
    {
        a.bind("h_rt_thread_spawn");
        std::string childL = a.newLabel("spawn_child");
        std::string childHalt = a.newLabel("spawn_childhalt");
        std::string cloneFail = a.newLabel("spawn_clonefail");
        std::string stackFail = a.newLabel("spawn_stackfail");

        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RBX);
        a.push(R12);
        a.push(R13);
        a.push(R14);
        // Entry RSP%16==8; after push rbp + 4 pushes RSP%16==0.
        a.mov(RBX, RDI);  // closure
        a.movImm(RDI, X64_TS_SIZE);
        a.call("h_rt_alloc");
        a.mov(R12, RAX);  // state
        a.movImm(RAX, 0);
        for (uint32_t off = 0; off < X64_TS_SIZE; off += 8) {
            a.mov(Mem::at(R12, off), RAX);
        }
        a.mov(Mem::at(R12, X64_TS_CLOSURE), RBX);

        // Dedicated 1 MiB stack: mmap(NULL, 1 MiB, RW, PRIVATE|ANON, -1, 0).
        a.movImm(RDI, 0);
        a.movImm(RSI, X64_THREAD_STACK_BYTES);
        a.movImm(RDX, 3);     // PROT_READ | PROT_WRITE
        a.movImm(R10, 0x22);  // MAP_PRIVATE | MAP_ANONYMOUS
        a.movImm(R8, 0xFFFFFFFFFFFFFFFFULL);
        a.movImm(R9, 0);
        a.movImm(RAX, X64_SYS_MMAP);
        a.syscall();
        a.movImm(RCX, kMmapErrorLimit);
        a.cmp(RAX, RCX);
        a.jcc(AE, stackFail);
        a.mov(R13, RAX);  // stack base
        a.mov(Mem::at(R12, X64_TS_STACK_BASE), R13);
        a.movImm(RCX, X64_THREAD_STACK_BYTES);
        a.mov(Mem::at(R12, X64_TS_STACK_SIZE), RCX);
        a.mov(R14, R13);
        a.add(R14, RCX);  // stack top (page aligned => 16-byte aligned)

        // Count the new worker before clone so the child inherits an
        // incremented count; a failed clone decrements it below.  GC only
        // runs when this count is 0 (see src/x64_gc.hpp).
        a.movImm(RAX, 1);
        a.xadd64(Mem::ripSym("h_gc_threads"), RAX);
        // clone(flags, stack_top, &state->tid, &state->tid, state).
        // The child resumes after the syscall with RAX==0 and RSP==stack_top;
        // CLONE_SETTLS installs state into the child's FS base.
        a.movImm(RDI, X64_CLONE_FLAGS);
        a.mov(RSI, R14);
        a.lea(RDX, Mem::at(R12, X64_TS_TID));
        a.lea(R10, Mem::at(R12, X64_TS_TID));
        a.mov(R8, R12);
        a.movImm(RAX, X64_SYS_CLONE);
        a.syscall();
        a.test(RAX, RAX);
        a.jcc(E, childL);
        a.movImm(RCX, kMmapErrorLimit);
        a.cmp(RAX, RCX);
        a.jcc(AE, cloneFail);
        a.mov(Mem::at(R12, X64_TS_TID), RAX);
        a.mov(RAX, R12);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();

        // ---- child branch: RSP is the new stack top --------------------
        a.bind(childL);
        // Recover state from the FS base installed by CLONE_SETTLS.
        a.subImm(RSP, 16);
        a.movImm(RDI, X64_ARCH_GET_FS);
        a.mov(RSI, RSP);
        a.movImm(RAX, X64_SYS_ARCH_PRCTL);
        a.syscall();
        a.mov(R12, Mem::at(RSP, 0));
        a.addImm(RSP, 16);
        // Invoke the closure: R10 = env (closure+8), code pointer via RAX,
        // zero argument registers.
        a.mov(RBX, Mem::at(R12, X64_TS_CLOSURE));
        a.lea(R10, Mem::at(RBX, 8));
        a.mov(RAX, Mem::at(RBX, 0));
        a.movImm(RDI, 0);
        a.movImm(RSI, 0);
        a.movImm(RDX, 0);
        a.movImm(RCX, 0);
        a.movImm(R8, 0);
        a.movImm(R9, 0);
        a.movImm(R11, 0);
        for (int x = 0; x < 8; ++x) a.movqToXmm(static_cast<int>(XMM0) + x, R11);
        a.callReg(RAX);
        // Normal completion: publish done = 1 (x86 TSO: earlier stores are
        // visible before this one), wake joiners, exit only this thread.
        a.movImm(RAX, 1);
        a.mov(Mem::at(R12, X64_TS_DONE), RAX);
        a.lea(RDI, Mem::at(R12, X64_TS_DONE));
        a.call("h_rt_thread__wake");
        // Worker done: drop the live-worker count before exiting.
        a.movImm(RAX, -1);
        a.xadd64(Mem::ripSym("h_gc_threads"), RAX);
        a.movImm(RDI, 0);
        a.movImm(RAX, X64_SYS_EXIT);
        a.syscall();
        a.bind(childHalt);
        a.ud2();

        // ---- failure paths (no lock held) ------------------------------
        a.bind(cloneFail);
        a.movImm(RAX, -1);
        a.xadd64(Mem::ripSym("h_gc_threads"), RAX);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        loadStrChars(a, RDI, msgCloneFail);
        a.jmp("h_rt_panic");
        a.bind(stackFail);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        loadStrChars(a, RDI, data.msgOom);
        a.jmp("h_rt_panic");
    }

    // h_rt_thread_join_capture(RDI=handle) -> RAX=error msg ptr or 0
    {
        a.bind("h_rt_thread_join_capture");
        std::string noneL = a.newLabel("jcap_none");
        std::string waitL = a.newLabel("jcap_wait");
        std::string doneL = a.newLabel("jcap_done");
        a.test(RDI, RDI);
        a.jcc(E, noneL);
        a.push(RBX);  // entry 8 -> 0
        a.mov(RBX, RDI);
        a.bind(waitL);
        a.mov(RAX, Mem::at(RBX, X64_TS_DONE));
        a.test(RAX, RAX);
        a.jcc(NE, doneL);
        a.lea(RDI, Mem::at(RBX, X64_TS_DONE));
        a.movImm(RSI, 0);
        a.call("h_rt_thread__wait");
        a.jmp(waitL);
        a.bind(doneL);
        // Atomically claim and clear the error field so exactly one joiner
        // observes a worker panic; repeated joins return 0.
        a.movImm(RAX, 0);
        a.xchg(Mem::at(RBX, X64_TS_ERROR), RAX);
        a.pop(RBX);
        a.ret();
        a.bind(noneL);
        a.movImm(RAX, 0);
        a.ret();
    }

    // h_rt_thread_join(RDI=handle) -> RAX=0, or re-panic on worker error.
    {
        a.bind("h_rt_thread_join");
        std::string okL = a.newLabel("join_ok");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.call("h_rt_thread_join_capture");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.test(RAX, RAX);
        a.jcc(E, okL);
        a.mov(RDI, RAX);
        a.jmp("h_rt_panic");  // RSP%16==8: same as a normal call entry
        a.bind(okL);
        a.movImm(RAX, 0);
        a.ret();
    }

    // -----------------------------------------------------------------
    // Channels
    // -----------------------------------------------------------------

    // h_rt_channel__alloc(RDI=cap) -> RAX=Channel*
    {
        a.bind("h_rt_channel__alloc");
        a.push(RBX);  // entry 8 -> 0
        a.mov(RBX, RDI);
        a.movImm(RDI, X64_CH_SIZE);
        a.call("h_rt_alloc");
        a.movImm(R8, 0);
        for (uint32_t off = 0; off < X64_CH_SIZE; off += 8) {
            a.mov(Mem::at(RAX, off), R8);
        }
        a.mov(Mem::at(RAX, X64_CH_CAP), RBX);
        a.pop(RBX);
        a.ret();
    }

    // h_rt_channel_new() -> RAX=Channel* (legacy/unbounded)
    {
        a.bind("h_rt_channel_new");
        a.movImm(RDI, 0);
        a.jmp("h_rt_channel__alloc");
    }

    // h_rt_channel_new_cap(RDI=capacity) -> RAX=Channel*
    {
        a.bind("h_rt_channel_new_cap");
        std::string okL = a.newLabel("chnew_ok");
        a.test(RDI, RDI);
        a.jcc(G, okL);
        loadStrChars(a, RDI, msgCap);
        a.jmp("h_rt_panic");
        a.bind(okL);
        a.jmp("h_rt_channel__alloc");
    }

    // h_rt_channel_send(RDI=ch, RSI=value, RDX=clone_fn)
    {
        a.bind("h_rt_channel_send");
        std::string noCloneL = a.newLabel("send_noclone");
        std::string loopL = a.newLabel("send_loop");
        std::string closedL = a.newLabel("send_closed");
        std::string hasTailL = a.newLabel("send_hastail");
        std::string setTailL = a.newLabel("send_settail");
        std::string notFullL = a.newLabel("send_notfull");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RBX);
        a.push(R12);
        a.push(R13);
        a.push(R14);
        a.mov(RBX, RDI);  // ch
        a.mov(R12, RSI);  // value
        a.mov(R13, RDX);  // clone_fn
        a.test(R13, R13);
        a.jcc(E, noCloneL);
        a.mov(RDI, R12);
        a.callReg(R13);
        a.mov(R12, RAX);
        a.bind(noCloneL);
        // Allocate the node before taking the channel lock (OOM-safe).
        a.movImm(RDI, X64_NODE_SIZE);
        a.call("h_rt_alloc");
        a.mov(R14, RAX);
        a.mov(Mem::at(R14, X64_NODE_VALUE), R12);
        a.movImm(RAX, 0);
        a.mov(Mem::at(R14, X64_NODE_NEXT), RAX);
        a.bind(loopL);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__lock");
        a.mov(RAX, Mem::at(RBX, X64_CH_CLOSED));
        a.test(RAX, RAX);
        a.jcc(NE, closedL);
        a.mov(RAX, Mem::at(RBX, X64_CH_CAP));
        a.test(RAX, RAX);
        a.jcc(E, notFullL);
        a.mov(R8, Mem::at(RBX, X64_CH_COUNT));
        a.cmp(R8, RAX);
        a.jcc(L, notFullL);
        // Bounded and full: snapshot seq under the lock, unlock, then wait
        // for a receiver/close to bump seq.
        a.mov(R13, Mem::at(RBX, X64_CH_SEQ));
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.lea(RDI, Mem::at(RBX, X64_CH_SEQ));
        a.mov(RSI, R13);
        a.call("h_rt_thread__wait");
        a.jmp(loopL);
        a.bind(notFullL);
        a.mov(R8, Mem::at(RBX, X64_CH_TAIL));
        a.test(R8, R8);
        a.jcc(NE, hasTailL);
        a.mov(Mem::at(RBX, X64_CH_HEAD), R14);
        a.jmp(setTailL);
        a.bind(hasTailL);
        a.mov(Mem::at(R8, X64_NODE_NEXT), R14);
        a.bind(setTailL);
        a.mov(Mem::at(RBX, X64_CH_TAIL), R14);
        a.mov(R8, Mem::at(RBX, X64_CH_COUNT));
        a.addImm(R8, 1);
        a.mov(Mem::at(RBX, X64_CH_COUNT), R8);
        a.mov(R8, Mem::at(RBX, X64_CH_SEQ));
        a.addImm(R8, 1);
        a.mov(Mem::at(RBX, X64_CH_SEQ), R8);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.lea(RDI, Mem::at(RBX, X64_CH_SEQ));
        a.call("h_rt_thread__wake");
        a.movImm(RAX, 0);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(closedL);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        loadStrChars(a, RDI, msgSendClosed);
        a.jmp("h_rt_panic");
    }

    // h_rt_channel_try_send(RDI=ch, RSI=value, RDX=clone_fn) -> RAX=0/1
    {
        a.bind("h_rt_channel_try_send");
        std::string noCloneL = a.newLabel("trysend_noclone");
        std::string closedL = a.newLabel("trysend_closed");
        std::string hasTailL = a.newLabel("trysend_hastail");
        std::string setTailL = a.newLabel("trysend_settail");
        std::string fullL = a.newLabel("trysend_full");
        std::string enqueueL = a.newLabel("trysend_enqueue");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RBX);
        a.push(R12);
        a.push(R13);
        a.push(R14);
        a.mov(RBX, RDI);
        a.mov(R12, RSI);
        a.mov(R13, RDX);
        a.test(R13, R13);
        a.jcc(E, noCloneL);
        a.mov(RDI, R12);
        a.callReg(R13);
        a.mov(R12, RAX);
        a.bind(noCloneL);
        a.movImm(RDI, X64_NODE_SIZE);
        a.call("h_rt_alloc");
        a.mov(R14, RAX);
        a.mov(Mem::at(R14, X64_NODE_VALUE), R12);
        a.movImm(RAX, 0);
        a.mov(Mem::at(R14, X64_NODE_NEXT), RAX);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__lock");
        a.mov(RAX, Mem::at(RBX, X64_CH_CLOSED));
        a.test(RAX, RAX);
        a.jcc(NE, closedL);
        a.mov(RAX, Mem::at(RBX, X64_CH_CAP));
        a.test(RAX, RAX);
        a.jcc(E, enqueueL);
        a.mov(R8, Mem::at(RBX, X64_CH_COUNT));
        a.cmp(R8, RAX);
        a.jcc(GE, fullL);
        a.bind(enqueueL);
        a.mov(R8, Mem::at(RBX, X64_CH_TAIL));
        a.test(R8, R8);
        a.jcc(NE, hasTailL);
        a.mov(Mem::at(RBX, X64_CH_HEAD), R14);
        a.jmp(setTailL);
        a.bind(hasTailL);
        a.mov(Mem::at(R8, X64_NODE_NEXT), R14);
        a.bind(setTailL);
        a.mov(Mem::at(RBX, X64_CH_TAIL), R14);
        a.mov(R8, Mem::at(RBX, X64_CH_COUNT));
        a.addImm(R8, 1);
        a.mov(Mem::at(RBX, X64_CH_COUNT), R8);
        a.mov(R8, Mem::at(RBX, X64_CH_SEQ));
        a.addImm(R8, 1);
        a.mov(Mem::at(RBX, X64_CH_SEQ), R8);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.lea(RDI, Mem::at(RBX, X64_CH_SEQ));
        a.call("h_rt_thread__wake");
        a.movImm(RAX, 1);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(fullL);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.movImm(RAX, 0);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(closedL);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        loadStrChars(a, RDI, msgSendClosed);
        a.jmp("h_rt_panic");
    }

    // h_rt_channel_recv(RDI=ch) -> RAX=value
    {
        a.bind("h_rt_channel_recv");
        std::string loopL = a.newLabel("recv_loop");
        std::string haveL = a.newLabel("recv_have");
        std::string closedL = a.newLabel("recv_closed");
        std::string nonemptyL = a.newLabel("recv_nonempty");
        std::string noWakeL = a.newLabel("recv_nowake");
        std::string noWakeDoneL = a.newLabel("recv_nowakedone");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RBX);
        a.push(R12);
        a.push(R13);
        a.push(R14);
        a.mov(RBX, RDI);
        a.bind(loopL);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__lock");
        a.mov(R8, Mem::at(RBX, X64_CH_HEAD));
        a.test(R8, R8);
        a.jcc(NE, haveL);
        a.mov(R9, Mem::at(RBX, X64_CH_CLOSED));
        a.test(R9, R9);
        a.jcc(NE, closedL);
        a.mov(R13, Mem::at(RBX, X64_CH_SEQ));
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.lea(RDI, Mem::at(RBX, X64_CH_SEQ));
        a.mov(RSI, R13);
        a.call("h_rt_thread__wait");
        a.jmp(loopL);
        a.bind(haveL);
        a.mov(R12, Mem::at(R8, X64_NODE_VALUE));
        a.mov(R9, Mem::at(R8, X64_NODE_NEXT));
        a.mov(Mem::at(RBX, X64_CH_HEAD), R9);
        a.test(R9, R9);
        a.jcc(NE, nonemptyL);
        a.movImm(R10, 0);
        a.mov(Mem::at(RBX, X64_CH_TAIL), R10);
        a.bind(nonemptyL);
        a.mov(R10, Mem::at(RBX, X64_CH_COUNT));
        a.subImm(R10, 1);
        a.mov(Mem::at(RBX, X64_CH_COUNT), R10);
        a.movImm(R13, 0);
        a.mov(R10, Mem::at(RBX, X64_CH_CAP));
        a.test(R10, R10);
        a.jcc(E, noWakeL);
        a.mov(R10, Mem::at(RBX, X64_CH_SEQ));
        a.addImm(R10, 1);
        a.mov(Mem::at(RBX, X64_CH_SEQ), R10);
        a.movImm(R13, 1);
        a.bind(noWakeL);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.test(R13, R13);
        a.jcc(E, noWakeDoneL);
        a.lea(RDI, Mem::at(RBX, X64_CH_SEQ));
        a.call("h_rt_thread__wake");
        a.bind(noWakeDoneL);
        a.mov(RAX, R12);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(closedL);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        loadStrChars(a, RDI, msgRecvClosed);
        a.jmp("h_rt_panic");
    }

    // h_rt_channel_try_recv(RDI=ch) -> RAX=Option block [tag,payload]
    {
        a.bind("h_rt_channel_try_recv");
        std::string noneL = a.newLabel("try_none");
        std::string nonemptyL = a.newLabel("try_nonempty");
        std::string noWakeL = a.newLabel("try_nowake");
        std::string noWakeDoneL = a.newLabel("try_nowakedone");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RBX);
        a.push(R12);
        a.push(R13);
        a.push(R14);
        a.mov(RBX, RDI);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__lock");
        a.mov(R8, Mem::at(RBX, X64_CH_HEAD));
        a.test(R8, R8);
        a.jcc(E, noneL);
        a.mov(R12, Mem::at(R8, X64_NODE_VALUE));
        a.mov(R9, Mem::at(R8, X64_NODE_NEXT));
        a.mov(Mem::at(RBX, X64_CH_HEAD), R9);
        a.test(R9, R9);
        a.jcc(NE, nonemptyL);
        a.movImm(R10, 0);
        a.mov(Mem::at(RBX, X64_CH_TAIL), R10);
        a.bind(nonemptyL);
        a.mov(R10, Mem::at(RBX, X64_CH_COUNT));
        a.subImm(R10, 1);
        a.mov(Mem::at(RBX, X64_CH_COUNT), R10);
        a.movImm(R13, 0);
        a.mov(R10, Mem::at(RBX, X64_CH_CAP));
        a.test(R10, R10);
        a.jcc(E, noWakeL);
        a.mov(R10, Mem::at(RBX, X64_CH_SEQ));
        a.addImm(R10, 1);
        a.mov(Mem::at(RBX, X64_CH_SEQ), R10);
        a.movImm(R13, 1);
        a.bind(noWakeL);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.test(R13, R13);
        a.jcc(E, noWakeDoneL);
        a.lea(RDI, Mem::at(RBX, X64_CH_SEQ));
        a.call("h_rt_thread__wake");
        a.bind(noWakeDoneL);
        // Build the Option block outside the lock (allocation may panic).
        a.movImm(RDI, X64_OPTION_SIZE);
        a.call("h_rt_alloc");
        a.movImm(R8, 0);  // tag: Some
        a.mov(Mem::at(RAX, X64_OPTION_TAG), R8);
        a.mov(Mem::at(RAX, X64_OPTION_PAYLOAD), R12);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(noneL);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.movImm(RDI, X64_OPTION_SIZE);
        a.call("h_rt_alloc");
        a.movImm(R8, 1);  // tag: None
        a.mov(Mem::at(RAX, X64_OPTION_TAG), R8);
        a.movImm(R8, 0);
        a.mov(Mem::at(RAX, X64_OPTION_PAYLOAD), R8);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_channel_close(RDI=ch)
    {
        a.bind("h_rt_channel_close");
        a.push(RBX);  // entry 8 -> 0
        a.mov(RBX, RDI);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__lock");
        a.movImm(RAX, 1);
        a.mov(Mem::at(RBX, X64_CH_CLOSED), RAX);
        a.mov(RAX, Mem::at(RBX, X64_CH_SEQ));
        a.addImm(RAX, 1);
        a.mov(Mem::at(RBX, X64_CH_SEQ), RAX);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.lea(RDI, Mem::at(RBX, X64_CH_SEQ));
        a.call("h_rt_thread__wake");
        a.movImm(RAX, 0);
        a.pop(RBX);
        a.ret();
    }

    // h_rt_channel_is_closed(RDI=ch) -> RAX=0/1
    {
        a.bind("h_rt_channel_is_closed");
        a.push(RBX);
        a.mov(RBX, RDI);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__lock");
        a.mov(R8, Mem::at(RBX, X64_CH_CLOSED));
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.test(R8, R8);
        a.setcc(NE, RAX);
        a.movzx8(RAX, RAX);
        a.pop(RBX);
        a.ret();
    }

    // h_rt_channel_is_empty(RDI=ch) -> RAX=0/1
    {
        a.bind("h_rt_channel_is_empty");
        a.push(RBX);
        a.mov(RBX, RDI);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__lock");
        a.mov(R8, Mem::at(RBX, X64_CH_HEAD));
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.test(R8, R8);
        a.setcc(E, RAX);
        a.movzx8(RAX, RAX);
        a.pop(RBX);
        a.ret();
    }

    // h_rt_channel_len(RDI=ch) -> RAX=count
    {
        a.bind("h_rt_channel_len");
        a.push(RBX);
        a.mov(RBX, RDI);
        a.mov(RDI, RBX);
        a.call("h_rt_thread__lock");
        a.mov(R8, Mem::at(RBX, X64_CH_COUNT));
        a.mov(RDI, RBX);
        a.call("h_rt_thread__unlock");
        a.mov(RAX, R8);
        a.pop(RBX);
        a.ret();
    }

    // =================================================================
    // Synchronization primitives (Mutex / RwLock / Condvar / Once)
    // =================================================================
    // Same cell layouts, futex protocols, owner ids and panic texts as the
    // ARM64 runtime (src/native_rt_thread.cpp). ARM64 ldaxr/stlxr loops are
    // mirrored with cmpxchg loops (or xchg where an exchange suffices); plain
    // loads/stores are acquire / TSO release on x86-64. The owner id is the
    // thread's FS base + 1: the main thread has FS base 0 so its id is 1 and
    // each worker's FS base is its ThreadState* (CLONE_SETTLS).
    {
        std::string msgMutexSelfDead =
            a.addString("cannot lock a Mutex already held by this thread");
        std::string msgMutexUnlockNotHeld =
            a.addString("cannot unlock a Mutex not held by this thread");
        std::string msgRwReadSelfDead =
            a.addString("cannot read-lock a RwLock while this thread holds its write lock");
        std::string msgRwWriteSelfDead =
            a.addString("cannot write-lock a RwLock already held by this thread");
        std::string msgRwReadUnlock =
            a.addString("cannot unlock a RwLock not held for reading");
        std::string msgRwWriteUnlock =
            a.addString("cannot unlock a RwLock not held for writing");

        // h_rt_sync__owner_id() -> RAX = thread FS base + 1.
        // Clobbers RAX/RCX/RDI/RSI/R11 only (caller-saved); RBX/R12-R15 and
        // R8/R9/R10 are preserved.
        {
            a.bind("h_rt_sync__owner_id");
            a.subImm(RSP, 16);
            a.movImm(RDI, X64_ARCH_GET_FS);
            a.mov(RSI, RSP);
            a.movImm(RAX, X64_SYS_ARCH_PRCTL);
            a.syscall();
            a.mov(RAX, Mem::at(RSP, 0));
            a.addImm(RSP, 16);
            a.inc(RAX);
            a.ret();
        }

        // h_rt_sync__wake_one(RDI = futex word address): FUTEX_WAKE_PRIVATE, 1.
        {
            a.bind("h_rt_sync__wake_one");
            a.movImm(RSI, X64_FUTEX_WAKE_PRIVATE);
            a.movImm(RDX, 1);
            a.movImm(R10, 0);
            a.movImm(R8, 0);
            a.movImm(R9, 0);
            a.movImm(RAX, X64_SYS_FUTEX);
            a.syscall();
            a.ret();
        }

        // h_rt_mutex_new(RDI = payload bits) -> RAX = Mutex cell
        {
            a.bind("h_rt_mutex_new");
            a.push(RBX);  // entry RSP%16==8 -> 0 (aligned before the call)
            a.mov(RBX, RDI);
            a.movImm(RDI, X64_MTX_SIZE);
            a.call("h_rt_alloc");
            a.xor_(R8, R8);
            a.mov(Mem::at(RAX, X64_MTX_LOCK), R8);
            a.mov(Mem::at(RAX, X64_MTX_OWNER), R8);
            a.mov(Mem::at(RAX, X64_MTX_RESERVED), R8);
            a.mov(Mem::at(RAX, X64_MTX_VALUE), RBX);
            a.pop(RBX);
            a.ret();
        }

        // h_rt_mutex_lock(RDI = m) -> RAX = m
        // Fast path: 0 -> 1 via cmpxchg. Slow path: mark waiters (1 -> 2) and
        // park in futex_wait(lock, 2), re-checking after every wake.
        {
            a.bind("h_rt_mutex_lock");
            std::string slow = a.newLabel("mtx_slow");
            std::string slowLoop = a.newLabel("mtx_slowloop");
            std::string tryClaim = a.newLabel("mtx_claim");
            std::string sleep = a.newLabel("mtx_sleep");
            std::string selfDead = a.newLabel("mtx_selfdead");
            a.push(RBX);
            a.push(R12);
            a.push(R13);  // 3 pushes keep RSP 16-byte aligned for the calls
            a.mov(RBX, RDI);
            a.call("h_rt_sync__owner_id");
            a.mov(R12, RAX);
            a.xor_(RAX, RAX);
            a.movImm(RCX, 1);
            a.cmpxchg(Mem::at(RBX, X64_MTX_LOCK), RCX);
            a.jcc(NE, slow);
            a.mov(Mem::at(RBX, X64_MTX_OWNER), R12);
            a.mov(RAX, RBX);
            a.pop(R13);
            a.pop(R12);
            a.pop(RBX);
            a.ret();

            a.bind(slow);
            // Self-deadlock: owner == this thread while the lock is held.
            a.mov(RAX, Mem::at(RBX, X64_MTX_OWNER));
            a.cmp(RAX, R12);
            a.jcc(E, selfDead);
            a.bind(slowLoop);
            a.mov(RAX, Mem::at(RBX, X64_MTX_LOCK));
            a.test(RAX, RAX);
            a.jcc(E, tryClaim);
            a.cmpImm(RAX, 1);
            a.jcc(NE, sleep);
            a.movImm(RCX, 2);
            a.cmpxchg(Mem::at(RBX, X64_MTX_LOCK), RCX);
            a.jcc(NE, slowLoop);
            a.bind(sleep);
            a.mov(RDI, RBX);
            a.movImm(RSI, 2);
            a.call("h_rt_thread__wait");
            a.jmp(slowLoop);
            a.bind(tryClaim);
            // RAX == 0 from the load above; claim 0 -> 1.
            a.movImm(RCX, 1);
            a.cmpxchg(Mem::at(RBX, X64_MTX_LOCK), RCX);
            a.jcc(NE, slowLoop);
            a.mov(Mem::at(RBX, X64_MTX_OWNER), R12);
            a.mov(RAX, RBX);
            a.pop(R13);
            a.pop(R12);
            a.pop(RBX);
            a.ret();

            a.bind(selfDead);
            a.pop(R13);
            a.pop(R12);
            a.pop(RBX);
            loadStrChars(a, RDI, msgMutexSelfDead);
            a.jmp("h_rt_panic");
        }

        // h_rt_mutex_trylock(RDI = m) -> RAX = 1 acquired / 0 held
        {
            a.bind("h_rt_mutex_trylock");
            std::string fail = a.newLabel("mtx_try_fail");
            a.push(RBX);
            a.mov(RBX, RDI);
            a.call("h_rt_sync__owner_id");
            a.mov(R8, RAX);
            a.xor_(RAX, RAX);
            a.movImm(RCX, 1);
            a.cmpxchg(Mem::at(RBX, X64_MTX_LOCK), RCX);
            a.jcc(NE, fail);
            a.mov(Mem::at(RBX, X64_MTX_OWNER), R8);
            a.movImm(RAX, 1);
            a.pop(RBX);
            a.ret();
            a.bind(fail);
            a.xor_(RAX, RAX);
            a.pop(RBX);
            a.ret();
        }

        // h_rt_mutex_unlock(RDI = m) -> RAX = 0
        // Verifies this thread owns the lock, clears the owner, atomically
        // releases the lock word, and wakes all waiters when the old word was 2.
        {
            a.bind("h_rt_mutex_unlock");
            std::string loop = a.newLabel("mtx_unlock_loop");
            std::string noWake = a.newLabel("mtx_unlock_nowake");
            std::string notHeld = a.newLabel("mtx_unlock_notheld");
            a.push(RBX);
            a.mov(RBX, RDI);
            a.call("h_rt_sync__owner_id");
            a.mov(RCX, Mem::at(RBX, X64_MTX_OWNER));
            a.cmp(RAX, RCX);
            a.jcc(NE, notHeld);
            a.xor_(RAX, RAX);
            a.mov(Mem::at(RBX, X64_MTX_OWNER), RAX);
            a.bind(loop);
            a.mov(RAX, Mem::at(RBX, X64_MTX_LOCK));
            a.test(RAX, RAX);
            a.jcc(E, notHeld);
            a.xor_(RCX, RCX);
            a.cmpxchg(Mem::at(RBX, X64_MTX_LOCK), RCX);
            a.jcc(NE, loop);
            a.cmpImm(RAX, 2);
            a.jcc(NE, noWake);
            a.mov(RDI, RBX);
            a.call("h_rt_thread__wake");
            a.bind(noWake);
            a.xor_(RAX, RAX);
            a.pop(RBX);
            a.ret();
            a.bind(notHeld);
            a.pop(RBX);
            loadStrChars(a, RDI, msgMutexUnlockNotHeld);
            a.jmp("h_rt_panic");
        }

        // h_rt_rwlock_new(RDI = payload bits) -> RAX = RwLock cell
        {
            a.bind("h_rt_rwlock_new");
            a.push(RBX);
            a.mov(RBX, RDI);
            a.movImm(RDI, X64_RW_SIZE);
            a.call("h_rt_alloc");
            a.xor_(R8, R8);
            a.mov(Mem::at(RAX, X64_RW_STATE), R8);
            a.mov(Mem::at(RAX, X64_RW_OWNER), R8);
            a.mov(Mem::at(RAX, X64_RW_VALUE), RBX);
            a.pop(RBX);
            a.ret();
        }

        // h_rt_rwlock_read(RDI = rw) -> RAX = rw (read guard)
        {
            a.bind("h_rt_rwlock_read");
            std::string loop = a.newLabel("rw_read_loop");
            std::string blocked = a.newLabel("rw_read_blocked");
            std::string selfDead = a.newLabel("rw_read_selfdead");
            a.push(RBX);
            a.push(R12);
            a.push(R13);
            a.mov(RBX, RDI);
            a.call("h_rt_sync__owner_id");
            a.mov(R12, RAX);
            a.bind(loop);
            a.mov(RAX, Mem::at(RBX, X64_RW_STATE));
            a.movImm(RCX, X64_RW_WRITER_BIT);
            a.test(RAX, RCX);
            a.jcc(NE, blocked);
            a.lea(RCX, RAX, 1);  // state + 1 reader
            a.cmpxchg(Mem::at(RBX, X64_RW_STATE), RCX);
            a.jcc(NE, loop);
            a.mov(RAX, RBX);
            a.pop(R13);
            a.pop(R12);
            a.pop(RBX);
            a.ret();
            a.bind(blocked);
            a.mov(R13, RAX);  // expected state (low 32 bits checked by futex)
            a.mov(RAX, Mem::at(RBX, X64_RW_OWNER));
            a.cmp(RAX, R12);
            a.jcc(E, selfDead);
            a.mov(RDI, RBX);
            a.mov(RSI, R13);
            a.call("h_rt_thread__wait");
            a.jmp(loop);
            a.bind(selfDead);
            a.pop(R13);
            a.pop(R12);
            a.pop(RBX);
            loadStrChars(a, RDI, msgRwReadSelfDead);
            a.jmp("h_rt_panic");
        }

        // h_rt_rwlock_try_read(RDI = rw) -> RAX = 1/0
        {
            a.bind("h_rt_rwlock_try_read");
            std::string loop = a.newLabel("rw_tryread_loop");
            std::string fail = a.newLabel("rw_tryread_fail");
            a.bind(loop);
            a.mov(RAX, Mem::at(RDI, X64_RW_STATE));
            a.movImm(RCX, X64_RW_WRITER_BIT);
            a.test(RAX, RCX);
            a.jcc(NE, fail);
            a.lea(RCX, RAX, 1);
            a.cmpxchg(Mem::at(RDI, X64_RW_STATE), RCX);
            a.jcc(NE, loop);
            a.movImm(RAX, 1);
            a.ret();
            a.bind(fail);
            a.xor_(RAX, RAX);
            a.ret();
        }

        // h_rt_rwlock_read_unlock(RDI = rw) -> RAX = 0
        {
            a.bind("h_rt_rwlock_read_unlock");
            std::string loop = a.newLabel("rw_runlock_loop");
            std::string bad = a.newLabel("rw_runlock_bad");
            std::string noWake = a.newLabel("rw_runlock_nowake");
            a.push(RBX);
            a.mov(RBX, RDI);
            a.bind(loop);
            a.mov(RAX, Mem::at(RBX, X64_RW_STATE));
            a.test(RAX, RAX);
            a.jcc(E, bad);
            a.movImm(R8, X64_RW_WRITER_BIT);
            a.test(RAX, R8);
            a.jcc(NE, bad);
            a.lea(RCX, RAX, -1);
            a.cmpxchg(Mem::at(RBX, X64_RW_STATE), RCX);
            a.jcc(NE, loop);
            a.test(RCX, RCX);
            a.jcc(NE, noWake);  // readers remain; a writer only needs waking at 0
            a.mov(RDI, RBX);
            a.call("h_rt_thread__wake");
            a.bind(noWake);
            a.xor_(RAX, RAX);
            a.pop(RBX);
            a.ret();
            a.bind(bad);
            a.pop(RBX);
            loadStrChars(a, RDI, msgRwReadUnlock);
            a.jmp("h_rt_panic");
        }

        // h_rt_rwlock_write(RDI = rw) -> RAX = rw (write guard)
        {
            a.bind("h_rt_rwlock_write");
            std::string loop = a.newLabel("rw_write_loop");
            std::string claim = a.newLabel("rw_write_claim");
            std::string selfDead = a.newLabel("rw_write_selfdead");
            a.push(RBX);
            a.push(R12);
            a.push(R13);
            a.mov(RBX, RDI);
            a.call("h_rt_sync__owner_id");
            a.mov(R12, RAX);
            a.bind(loop);
            a.mov(RAX, Mem::at(RBX, X64_RW_STATE));
            a.test(RAX, RAX);
            a.jcc(E, claim);
            a.mov(R13, RAX);
            a.mov(RAX, Mem::at(RBX, X64_RW_OWNER));
            a.cmp(RAX, R12);
            a.jcc(E, selfDead);
            a.mov(RDI, RBX);
            a.mov(RSI, R13);
            a.call("h_rt_thread__wait");
            a.jmp(loop);
            a.bind(claim);
            a.movImm(RCX, X64_RW_WRITER_BIT);
            a.cmpxchg(Mem::at(RBX, X64_RW_STATE), RCX);  // expected RAX == 0
            a.jcc(NE, loop);
            a.mov(Mem::at(RBX, X64_RW_OWNER), R12);
            a.mov(RAX, RBX);
            a.pop(R13);
            a.pop(R12);
            a.pop(RBX);
            a.ret();
            a.bind(selfDead);
            a.pop(R13);
            a.pop(R12);
            a.pop(RBX);
            loadStrChars(a, RDI, msgRwWriteSelfDead);
            a.jmp("h_rt_panic");
        }

        // h_rt_rwlock_try_write(RDI = rw) -> RAX = 1/0
        {
            a.bind("h_rt_rwlock_try_write");
            std::string fail = a.newLabel("rw_trywrite_fail");
            a.push(RBX);
            a.mov(RBX, RDI);
            a.call("h_rt_sync__owner_id");
            a.mov(R8, RAX);
            a.xor_(RAX, RAX);
            a.movImm(RCX, X64_RW_WRITER_BIT);
            a.cmpxchg(Mem::at(RBX, X64_RW_STATE), RCX);
            a.jcc(NE, fail);
            a.mov(Mem::at(RBX, X64_RW_OWNER), R8);
            a.movImm(RAX, 1);
            a.pop(RBX);
            a.ret();
            a.bind(fail);
            a.xor_(RAX, RAX);
            a.pop(RBX);
            a.ret();
        }

        // h_rt_rwlock_write_unlock(RDI = rw) -> RAX = 0
        {
            a.bind("h_rt_rwlock_write_unlock");
            std::string bad = a.newLabel("rw_wunlock_bad");
            std::string loop = a.newLabel("rw_wunlock_loop");
            a.push(RBX);
            a.mov(RBX, RDI);
            a.call("h_rt_sync__owner_id");
            a.mov(RCX, Mem::at(RBX, X64_RW_OWNER));
            a.cmp(RAX, RCX);
            a.jcc(NE, bad);
            a.xor_(RAX, RAX);
            a.mov(Mem::at(RBX, X64_RW_OWNER), RAX);
            a.movImm(R8, X64_RW_WRITER_BIT);
            a.bind(loop);
            a.mov(RAX, Mem::at(RBX, X64_RW_STATE));
            a.test(RAX, R8);
            a.jcc(E, bad);
            a.xor_(RCX, RCX);
            a.cmpxchg(Mem::at(RBX, X64_RW_STATE), RCX);
            a.jcc(NE, loop);
            a.mov(RDI, RBX);
            a.call("h_rt_thread__wake");
            a.xor_(RAX, RAX);
            a.pop(RBX);
            a.ret();
            a.bind(bad);
            a.pop(RBX);
            loadStrChars(a, RDI, msgRwWriteUnlock);
            a.jmp("h_rt_panic");
        }

        // h_rt_condvar_new() -> RAX = Condvar cell
        {
            a.bind("h_rt_condvar_new");
            a.push(RBX);  // keep RSP 16-byte aligned before the call
            a.movImm(RDI, X64_CV_SIZE);
            a.call("h_rt_alloc");
            a.xor_(R8, R8);
            a.mov(Mem::at(RAX, X64_CV_SEQ), R8);
            a.mov(Mem::at(RAX, 8), R8);
            a.pop(RBX);
            a.ret();
        }

        // h_rt_condvar_wait(RDI = cv, RSI = mutex) -> RAX = mutex
        {
            a.bind("h_rt_condvar_wait");
            a.push(RBX);
            a.push(R12);
            a.push(R13);
            a.mov(RBX, RDI);
            a.mov(R12, RSI);
            a.mov(R13, Mem::at(RBX, X64_CV_SEQ));  // snapshot under held mutex
            a.mov(RDI, R12);
            a.call("h_rt_mutex_unlock");
            a.mov(RDI, RBX);
            a.mov(RSI, R13);
            a.call("h_rt_thread__wait");
            a.mov(RDI, R12);
            a.call("h_rt_mutex_lock");
            a.mov(RAX, R12);
            a.pop(R13);
            a.pop(R12);
            a.pop(RBX);
            a.ret();
        }

        // h_rt_condvar_notify_one(RDI = cv) -> RAX = 0
        {
            a.bind("h_rt_condvar_notify_one");
            std::string loop = a.newLabel("cv_notify1_loop");
            a.push(RBX);
            a.mov(RBX, RDI);
            a.bind(loop);
            a.mov(RAX, Mem::at(RBX, X64_CV_SEQ));
            a.lea(RCX, RAX, 1);
            a.cmpxchg(Mem::at(RBX, X64_CV_SEQ), RCX);
            a.jcc(NE, loop);
            a.mov(RDI, RBX);
            a.call("h_rt_sync__wake_one");
            a.xor_(RAX, RAX);
            a.pop(RBX);
            a.ret();
        }

        // h_rt_condvar_notify_all(RDI = cv) -> RAX = 0
        {
            a.bind("h_rt_condvar_notify_all");
            std::string loop = a.newLabel("cv_notifyall_loop");
            a.push(RBX);
            a.mov(RBX, RDI);
            a.bind(loop);
            a.mov(RAX, Mem::at(RBX, X64_CV_SEQ));
            a.lea(RCX, RAX, 1);
            a.cmpxchg(Mem::at(RBX, X64_CV_SEQ), RCX);
            a.jcc(NE, loop);
            a.mov(RDI, RBX);
            a.call("h_rt_thread__wake");
            a.xor_(RAX, RAX);
            a.pop(RBX);
            a.ret();
        }

        // h_rt_once_new() -> RAX = Once cell
        {
            a.bind("h_rt_once_new");
            a.push(RBX);
            a.movImm(RDI, X64_ONCE_SIZE);
            a.call("h_rt_alloc");
            a.xor_(R8, R8);
            a.mov(Mem::at(RAX, X64_ONCE_STATE), R8);
            a.mov(Mem::at(RAX, 8), R8);
            a.pop(RBX);
            a.ret();
        }

        // h_rt_once_is_done(RDI = once) -> RAX = 0/1
        {
            a.bind("h_rt_once_is_done");
            a.mov(RAX, Mem::at(RDI, X64_ONCE_STATE));
            a.cmpImm(RAX, 1);
            a.setcc(E, RAX);
            a.movzx8(RAX, RAX);
            a.ret();
        }

        // h_rt_once_call_once(RDI = once, RSI = closure) -> RAX = 0
        // Closure ABI (x86-64): code pointer at [closure], env R10 = closure+8,
        // no arguments.
        {
            a.bind("h_rt_once_call_once");
            std::string loop = a.newLabel("once_loop");
            std::string claim = a.newLabel("once_claim");
            std::string done = a.newLabel("once_done");
            a.push(RBX);
            a.push(R12);
            a.push(R13);
            a.mov(RBX, RDI);
            a.mov(R12, RSI);
            a.bind(loop);
            a.mov(RAX, Mem::at(RBX, X64_ONCE_STATE));
            a.test(RAX, RAX);
            a.jcc(E, claim);
            a.cmpImm(RAX, 2);
            a.jcc(NE, done);  // state 1: already done
            a.mov(RDI, RBX);
            a.movImm(RSI, 2);
            a.call("h_rt_thread__wait");
            a.jmp(loop);
            a.bind(claim);
            a.movImm(RCX, 2);
            a.cmpxchg(Mem::at(RBX, X64_ONCE_STATE), RCX);  // expected RAX == 0
            a.jcc(NE, loop);
            // Run the initializer closure with zero arguments.
            a.mov(RAX, Mem::at(R12, 0));
            a.lea(R10, Mem::at(R12, 8));
            a.xor_(RDI, RDI);
            a.xor_(RSI, RSI);
            a.xor_(RDX, RDX);
            a.xor_(RCX, RCX);
            a.xor_(R8, R8);
            a.xor_(R9, R9);
            a.xor_(R11, R11);
            for (int x = 0; x < 8; ++x) a.movqToXmm(static_cast<int>(XMM0) + x, R11);
            a.callReg(RAX);
            // Publish done (release; x86 TSO store) and wake all waiters.
            a.movImm(RAX, 1);
            a.mov(Mem::at(RBX, X64_ONCE_STATE), RAX);
            a.mov(RDI, RBX);
            a.call("h_rt_thread__wake");
            a.xor_(RAX, RAX);
            a.pop(R13);
            a.pop(R12);
            a.pop(RBX);
            a.ret();
            a.bind(done);
            a.xor_(RAX, RAX);
            a.pop(R13);
            a.pop(R12);
            a.pop(RBX);
            a.ret();
        }
    }
}

// ---------------------------------------------------------------------------
// Windows W2 runtime: threads, TLS thread identity, JoinHandle and Channel
// (KERNEL32, Win64 ABI).
//
// Mirrors the Linux/ARM64 thread runtime above: the same ThreadState (64
// bytes; closure 0, stack_base 8, stack_size 16, error 24, done 32, tid 40,
// plus the Windows thread HANDLE at 48), Channel (56 bytes) and queue node
// (16 bytes) layouts, the same FIFO queue protocol, return values and panic
// messages.
//
// Differences from Linux (syscall -> Win32):
//   clone/mmap/exit  -> CreateThread(NULL, 1 MiB, h_win_thread_entry, state,
//                       STACK_SIZE_PARAM_IS_A_RESERVATION, NULL) /
//                       ExitThread(0).  Worker stacks mirror the Linux/ARM64
//                       1 MiB thread stacks (1 MiB reserved, committed on
//                       demand); the PE main stack stays 8 MiB reserved.
//   FS base (tls)    -> one process-wide TLS slot allocated lazily with
//                       TlsAlloc under the h_win_tls_lock SRW lock; each
//                       worker stores its ThreadState* with TlsSetValue in
//                       h_win_thread_entry, the main thread never sets it
//                       (TlsGetValue returns NULL), the exact analogue of the
//                       Linux main thread's FS base == 0.
//   futex wait/wake  -> SRW lock + CONDITION_VARIABLE.  The Channel's lock
//                       word (offset 0) is a zero-initialized SRWLOCK
//                       (SRWLOCK_INIT) and the seq word (offset 32) is a
//                       zero-initialized CONDITION_VARIABLE
//                       (CONDITION_VARIABLE_INIT); blocking send/recv use
//                       SleepConditionVariableSRW(INFINITE) and every
//                       enqueue/dequeue/close uses WakeAllConditionVariable,
//                       matching the Linux futex wake-all protocol.  The
//                       allocator's h_rt__alloc_lock is the same zeroed SRW
//                       lock.
//   spinlock         -> AcquireSRWLockExclusive/ReleaseSRWLockExclusive
//                       (h_rt_thread__lock/unlock); these are blocking and
//                       recursive acquisition is never done.
// Join: the joiner polls state->done; while 0 it waits on the worker HANDLE
// with WaitForSingleObject(handle, INFINITE).  The worker stores error, then
// done=1, then calls ExitThread(0); x86 TSO store order makes error visible
// to a joiner that observes done=1.  The error field is claimed with xchg so
// repeated joins return 0 (same as Linux).  The thread HANDLE is retained for
// the process lifetime (the Linux stacks/ThreadStates are never freed either).
//
// Public labels (same names and H ABI as Linux):
//   h_rt_thread__lock/unlock, h_rt_thread_spawn, h_rt_thread_join,
//   h_rt_thread_join_capture, h_rt_channel_new, h_rt_channel_new_cap,
//   h_rt_channel_send/try_send/recv/try_recv/close/is_closed/is_empty/len.
// Internal: h_win_thread_entry (Win64 thread proc), h_win_tls_index,
//   h_win_tls_lock.
// ---------------------------------------------------------------------------
void emitX64WinThreadRuntime(Asm& a) {
    using namespace x64;
    std::string msgSendClosed = a.addString("send() on a closed channel");
    std::string msgRecvClosed = a.addString("recv() on a closed empty channel");
    std::string msgCap = a.addString("channel capacity must be positive");
    std::string msgCloneFail = a.addString("failed to create thread");
    // TLS slot holding the current worker's ThreadState* (TLS_OUT_OF_INDEXES
    // until the first spawn allocates it) and the SRW lock that serializes
    // the lazy TlsAlloc.  A zeroed SRWLOCK equals SRWLOCK_INIT.
    a.addGlobal("h_win_tls_index", X64_TLS_OUT_OF_INDEXES);
    a.addGlobal("h_win_tls_lock", 0);

    // -----------------------------------------------------------------
    // Lock helpers.  SRW locks are zero-initialized (SRWLOCK_INIT); the H
    // ABI passes the lock address in RDI.  Both helpers clobber only
    // caller-saved registers (RAX/RCX/RDX/R8-R11), so callers may keep
    // live state in RBX/R12-R15.
    // -----------------------------------------------------------------
    {
        a.bind("h_rt_thread__lock");
        a.subImm(RSP, 0x28);  // entry RSP%16==8 -> 0, 32B shadow space
        a.mov(RCX, RDI);
        a.call("__imp_AcquireSRWLockExclusive");
        a.addImm(RSP, 0x28);
        a.ret();
    }
    {
        a.bind("h_rt_thread__unlock");
        a.subImm(RSP, 0x28);
        a.mov(RCX, RDI);
        a.call("__imp_ReleaseSRWLockExclusive");
        a.addImm(RSP, 0x28);
        a.ret();
    }

    // -----------------------------------------------------------------
    // Threads: CreateThread + TLS thread identity + JoinHandle
    // -----------------------------------------------------------------

    // h_rt_thread_spawn(RDI=closure) -> RAX=handle (ThreadState*)
    {
        a.bind("h_rt_thread_spawn");
        std::string tlsHave = a.newLabel("wsp_tlshave");
        std::string tlsFail = a.newLabel("wsp_tlsfail");
        std::string createFail = a.newLabel("wsp_createfail");
        auto epilogue = [&]() {
            a.lea(RSP, Mem::at(RBP, -32));  // r14, r13, r12, rbx, rbp, ret
            a.pop(R14);
            a.pop(R13);
            a.pop(R12);
            a.pop(RBX);
            a.pop(RBP);
            a.ret();
        };
        auto panicEpilogue = [&]() {
            // Restore the callee-saved registers and RSP (entry RSP%16==8)
            // without returning, then jump to h_rt_panic.
            a.lea(RSP, Mem::at(RBP, -32));
            a.pop(R14);
            a.pop(R13);
            a.pop(R12);
            a.pop(RBX);
            a.pop(RBP);
        };
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RBX);
        a.push(R12);
        a.push(R13);
        a.push(R14);
        a.subImm(RSP, 0x30);  // RSP%16==0; 32B shadow + 2 outgoing slots
        a.mov(RBX, RDI);
        a.movImm(RDI, X64_TS_SIZE);
        a.call("h_rt_alloc");
        a.mov(R12, RAX);
        a.movImm(RAX, 0);
        for (uint32_t off = 0; off < X64_TS_SIZE; off += 8) {
            a.mov(Mem::at(R12, off), RAX);
        }
        a.mov(Mem::at(R12, X64_TS_CLOSURE), RBX);
        // Lazy TlsAlloc under h_win_tls_lock.  TlsAlloc returns a DWORD index
        // (TLS_OUT_OF_INDEXES on failure), zero-extended into the global.
        a.leaSymbol(RDI, "h_win_tls_lock");
        a.call("h_rt_thread__lock");
        a.movSymbol(RAX, "h_win_tls_index");
        a.movImm(RCX, X64_TLS_OUT_OF_INDEXES);
        a.cmp(RAX, RCX);
        a.jcc(NE, tlsHave);
        a.call("__imp_TlsAlloc");
        a.mov32(RAX, RAX);
        a.movImm(RCX, X64_TLS_OUT_OF_INDEXES);
        a.cmp(RAX, RCX);
        a.jcc(E, tlsFail);
        a.movSymbolStore("h_win_tls_index", RAX);
        a.bind(tlsHave);
        a.leaSymbol(RDI, "h_win_tls_lock");
        a.call("h_rt_thread__unlock");
        // Count the new worker before CreateThread so h_gc_threads is
        // non-zero as soon as the thread can run; failure paths decrement.
        a.movImm(RAX, 1);
        a.xadd64(Mem::ripSym("h_gc_threads"), RAX);
        // CreateThread(NULL, 1 MiB reserved, h_win_thread_entry, state,
        //              STACK_SIZE_PARAM_IS_A_RESERVATION, NULL)
        a.movImm(RCX, 0);
        a.movImm(RDX, X64_WIN_THREAD_STACK_BYTES);
        a.leaSymbol(R8, "h_win_thread_entry");
        a.mov(R9, R12);
        a.movImm(RAX, X64_WIN_STACK_RESERVE);
        a.mov(Mem::at(RSP, 0x20), RAX);
        a.movImm(RAX, 0);
        a.mov(Mem::at(RSP, 0x28), RAX);
        a.call("__imp_CreateThread");
        a.test(RAX, RAX);
        a.jcc(E, createFail);
        a.mov(Mem::at(R12, X64_TS_HANDLE), RAX);
        a.mov(RAX, R12);
        epilogue();
        a.bind(createFail);
        a.movImm(RAX, -1);
        a.xadd64(Mem::ripSym("h_gc_threads"), RAX);
        panicEpilogue();
        loadStrChars(a, RDI, msgCloneFail);
        a.jmp("h_rt_panic");
        a.bind(tlsFail);
        a.leaSymbol(RDI, "h_win_tls_lock");
        a.call("h_rt_thread__unlock");
        panicEpilogue();
        loadStrChars(a, RDI, msgCloneFail);
        a.jmp("h_rt_panic");
    }

    // h_win_thread_entry: Win64 thread procedure (RCX = lpParameter = state).
    // Entry RSP%16==8 (the loader's thread-start thunk called it like a
    // normal Win64 function).  The closure runs with the H ABI and the worker
    // ends with ExitThread(0), so the non-volatile registers need not be
    // restored.
    {
        a.bind("h_win_thread_entry");
        a.push(RBX);  // 8 -> 0
        a.mov(RBX, RCX);
        a.subImm(RSP, 0x20);  // 32B shadow space; RSP%16==0
        // Record this worker's ThreadState* in the TLS slot (h_rt_panic reads
        // it to capture worker panics instead of exiting the process).
        a.movSymbol(RAX, "h_win_tls_index");
        a.mov32(RCX, RAX);
        a.mov(RDX, RBX);
        a.call("__imp_TlsSetValue");
        // Call the closure with the H ABI: R10 = closure+8, zero integer and
        // SSE argument registers, exactly like a zero-argument closure call.
        a.mov(R12, Mem::at(RBX, X64_TS_CLOSURE));
        a.mov(R13, Mem::at(R12, 0));
        a.lea(R10, Mem::at(R12, 8));
        a.movImm(RDI, 0);
        a.movImm(RSI, 0);
        a.movImm(RDX, 0);
        a.movImm(RCX, 0);
        a.movImm(R8, 0);
        a.movImm(R9, 0);
        a.movImm(R11, 0);
        for (int x = 0; x < 8; ++x) a.movqToXmm(static_cast<int>(XMM0) + x, R11);
        a.callReg(R13);
        // Normal completion: publish done=1, then end only this thread
        // (exit code 0, matching the Linux worker's exit(60) code 0).
        a.movImm(RAX, 1);
        a.mov(Mem::at(RBX, X64_TS_DONE), RAX);
        a.movImm(RAX, -1);
        a.xadd64(Mem::ripSym("h_gc_threads"), RAX);
        a.movImm(RCX, 0);
        a.call("__imp_ExitThread");
        a.ud2();
    }

    // h_rt_thread_join_capture(RDI=handle) -> RAX=error msg ptr or 0
    {
        a.bind("h_rt_thread_join_capture");
        std::string noneL = a.newLabel("wjc_none");
        std::string waitL = a.newLabel("wjc_wait");
        std::string doneL = a.newLabel("wjc_done");
        a.test(RDI, RDI);
        a.jcc(E, noneL);
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RBX);
        a.push(R12);
        a.subImm(RSP, 0x20);
        a.mov(RBX, RDI);
        a.bind(waitL);
        a.mov(RAX, Mem::at(RBX, X64_TS_DONE));
        a.test(RAX, RAX);
        a.jcc(NE, doneL);
        a.mov(RCX, Mem::at(RBX, X64_TS_HANDLE));
        a.movImm(RDX, X64_WIN_INFINITE);
        a.call("__imp_WaitForSingleObject");
        a.jmp(waitL);
        a.bind(doneL);
        // Claim and clear the error field so exactly one joiner observes a
        // worker panic; repeated joins return 0 (same as Linux).
        a.movImm(RAX, 0);
        a.xchg(Mem::at(RBX, X64_TS_ERROR), RAX);
        a.lea(RSP, Mem::at(RBP, -16));
        a.pop(R12);
        a.pop(RBX);
        a.pop(RBP);
        a.ret();
        a.bind(noneL);
        a.movImm(RAX, 0);
        a.ret();
    }

    // h_rt_thread_join(RDI=handle) -> RAX=0, or re-panic on worker error.
    {
        a.bind("h_rt_thread_join");
        std::string okL = a.newLabel("wjoin_ok");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.call("h_rt_thread_join_capture");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.test(RAX, RAX);
        a.jcc(E, okL);
        a.mov(RDI, RAX);
        a.jmp("h_rt_panic");  // RSP%16==8: same as a normal call entry
        a.bind(okL);
        a.movImm(RAX, 0);
        a.ret();
    }

    // -----------------------------------------------------------------
    // Channels (same layout/semantics as Linux; SRWLOCK + CONDITION_VARIABLE)
    // -----------------------------------------------------------------
    auto chanPrologue = [&]() {
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RBX);
        a.push(R12);
        a.push(R13);
        a.push(R14);
        a.subImm(RSP, 0x20);  // RSP%16==0; 32B shadow space for Win32 calls
    };
    auto chanEpilogue = [&]() {
        a.lea(RSP, Mem::at(RBP, -32));
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.pop(RBP);
        a.ret();
    };
    auto chanPanicEpilogue = [&]() {
        // Same stack restore as chanEpilogue but without `ret`: the caller
        // then loads the panic message and jumps to h_rt_panic with the
        // function-entry RSP%16==8, exactly like the Linux runtime.
        a.lea(RSP, Mem::at(RBP, -32));
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.pop(RBP);
    };
    auto chanLock = [&]() {
        a.lea(RDI, Mem::at(RBX, X64_CH_LOCK));
        a.call("h_rt_thread__lock");
    };
    auto chanUnlock = [&]() {
        a.lea(RDI, Mem::at(RBX, X64_CH_LOCK));
        a.call("h_rt_thread__unlock");
    };
    auto chanWake = [&]() {
        a.lea(RCX, Mem::at(RBX, X64_CH_SEQ));
        a.call("__imp_WakeAllConditionVariable");
    };
    auto chanSleep = [&]() {
        a.lea(RCX, Mem::at(RBX, X64_CH_SEQ));
        a.lea(RDX, Mem::at(RBX, X64_CH_LOCK));
        a.movImm(R8, X64_WIN_INFINITE);
        a.movImm(R9, 0);
        a.call("__imp_SleepConditionVariableSRW");
    };

    // h_rt_channel__alloc(RDI=cap) -> RAX=Channel*
    {
        a.bind("h_rt_channel__alloc");
        a.push(RBX);  // entry RSP%16==8 -> 0
        a.mov(RBX, RDI);
        a.movImm(RDI, X64_CH_SIZE);
        a.call("h_rt_alloc");
        a.movImm(R8, 0);
        for (uint32_t off = 0; off < X64_CH_SIZE; off += 8) {
            a.mov(Mem::at(RAX, off), R8);
        }
        a.mov(Mem::at(RAX, X64_CH_CAP), RBX);
        a.pop(RBX);
        a.ret();
    }

    // h_rt_channel_new() -> RAX=Channel* (legacy/unbounded)
    {
        a.bind("h_rt_channel_new");
        a.movImm(RDI, 0);
        a.jmp("h_rt_channel__alloc");
    }

    // h_rt_channel_new_cap(RDI=capacity) -> RAX=Channel*
    {
        a.bind("h_rt_channel_new_cap");
        std::string okL = a.newLabel("wchnew_ok");
        a.test(RDI, RDI);
        a.jcc(G, okL);
        loadStrChars(a, RDI, msgCap);
        a.jmp("h_rt_panic");
        a.bind(okL);
        a.jmp("h_rt_channel__alloc");
    }

    // h_rt_channel_send(RDI=ch, RSI=value, RDX=clone_fn)
    {
        a.bind("h_rt_channel_send");
        std::string noCloneL = a.newLabel("wsend_noclone");
        std::string loopL = a.newLabel("wsend_loop");
        std::string lockedL = a.newLabel("wsend_locked");
        std::string closedL = a.newLabel("wsend_closed");
        std::string hasTailL = a.newLabel("wsend_hastail");
        std::string setTailL = a.newLabel("wsend_settail");
        std::string notFullL = a.newLabel("wsend_notfull");
        chanPrologue();
        a.mov(RBX, RDI);  // ch
        a.mov(R12, RSI);  // value
        a.mov(R13, RDX);  // clone_fn
        a.test(R13, R13);
        a.jcc(E, noCloneL);
        a.mov(RDI, R12);
        a.callReg(R13);
        a.mov(R12, RAX);
        a.bind(noCloneL);
        // Allocate the node before taking the channel lock (OOM-safe).
        a.movImm(RDI, X64_NODE_SIZE);
        a.call("h_rt_alloc");
        a.mov(R14, RAX);
        a.mov(Mem::at(R14, X64_NODE_VALUE), R12);
        a.movImm(RAX, 0);
        a.mov(Mem::at(R14, X64_NODE_NEXT), RAX);
        a.bind(loopL);
        chanLock();
        a.bind(lockedL);
        a.mov(RAX, Mem::at(RBX, X64_CH_CLOSED));
        a.test(RAX, RAX);
        a.jcc(NE, closedL);
        a.mov(RAX, Mem::at(RBX, X64_CH_CAP));
        a.test(RAX, RAX);
        a.jcc(E, notFullL);
        a.mov(R8, Mem::at(RBX, X64_CH_COUNT));
        a.cmp(R8, RAX);
        a.jcc(L, notFullL);
        // Bounded and full: sleep on the condition variable, which releases
        // the lock while waiting and re-acquires it before returning.
        chanSleep();
        a.jmp(lockedL);
        a.bind(notFullL);
        a.mov(R8, Mem::at(RBX, X64_CH_TAIL));
        a.test(R8, R8);
        a.jcc(NE, hasTailL);
        a.mov(Mem::at(RBX, X64_CH_HEAD), R14);
        a.jmp(setTailL);
        a.bind(hasTailL);
        a.mov(Mem::at(R8, X64_NODE_NEXT), R14);
        a.bind(setTailL);
        a.mov(Mem::at(RBX, X64_CH_TAIL), R14);
        a.mov(R8, Mem::at(RBX, X64_CH_COUNT));
        a.addImm(R8, 1);
        a.mov(Mem::at(RBX, X64_CH_COUNT), R8);
        chanUnlock();
        chanWake();
        a.movImm(RAX, 0);
        chanEpilogue();
        a.bind(closedL);
        chanUnlock();
        chanPanicEpilogue();
        loadStrChars(a, RDI, msgSendClosed);
        a.jmp("h_rt_panic");
    }

    // h_rt_channel_try_send(RDI=ch, RSI=value, RDX=clone_fn) -> RAX=0/1
    {
        a.bind("h_rt_channel_try_send");
        std::string noCloneL = a.newLabel("wtry_noclone");
        std::string closedL = a.newLabel("wtry_closed");
        std::string hasTailL = a.newLabel("wtry_hastail");
        std::string setTailL = a.newLabel("wtry_settail");
        std::string fullL = a.newLabel("wtry_full");
        std::string enqueueL = a.newLabel("wtry_enqueue");
        chanPrologue();
        a.mov(RBX, RDI);
        a.mov(R12, RSI);
        a.mov(R13, RDX);
        a.test(R13, R13);
        a.jcc(E, noCloneL);
        a.mov(RDI, R12);
        a.callReg(R13);
        a.mov(R12, RAX);
        a.bind(noCloneL);
        a.movImm(RDI, X64_NODE_SIZE);
        a.call("h_rt_alloc");
        a.mov(R14, RAX);
        a.mov(Mem::at(R14, X64_NODE_VALUE), R12);
        a.movImm(RAX, 0);
        a.mov(Mem::at(R14, X64_NODE_NEXT), RAX);
        chanLock();
        a.mov(RAX, Mem::at(RBX, X64_CH_CLOSED));
        a.test(RAX, RAX);
        a.jcc(NE, closedL);
        a.mov(RAX, Mem::at(RBX, X64_CH_CAP));
        a.test(RAX, RAX);
        a.jcc(E, enqueueL);
        a.mov(R8, Mem::at(RBX, X64_CH_COUNT));
        a.cmp(R8, RAX);
        a.jcc(GE, fullL);
        a.bind(enqueueL);
        a.mov(R8, Mem::at(RBX, X64_CH_TAIL));
        a.test(R8, R8);
        a.jcc(NE, hasTailL);
        a.mov(Mem::at(RBX, X64_CH_HEAD), R14);
        a.jmp(setTailL);
        a.bind(hasTailL);
        a.mov(Mem::at(R8, X64_NODE_NEXT), R14);
        a.bind(setTailL);
        a.mov(Mem::at(RBX, X64_CH_TAIL), R14);
        a.mov(R8, Mem::at(RBX, X64_CH_COUNT));
        a.addImm(R8, 1);
        a.mov(Mem::at(RBX, X64_CH_COUNT), R8);
        chanUnlock();
        chanWake();
        a.movImm(RAX, 1);
        chanEpilogue();
        a.bind(fullL);
        chanUnlock();
        a.movImm(RAX, 0);
        chanEpilogue();
        a.bind(closedL);
        chanUnlock();
        chanPanicEpilogue();
        loadStrChars(a, RDI, msgSendClosed);
        a.jmp("h_rt_panic");
    }

    // h_rt_channel_recv(RDI=ch) -> RAX=value
    {
        a.bind("h_rt_channel_recv");
        std::string loopL = a.newLabel("wrecv_loop");
        std::string lockedL = a.newLabel("wrecv_locked");
        std::string haveL = a.newLabel("wrecv_have");
        std::string closedL = a.newLabel("wrecv_closed");
        std::string nonemptyL = a.newLabel("wrecv_nonempty");
        std::string noWakeL = a.newLabel("wrecv_nowake");
        std::string noWakeDoneL = a.newLabel("wrecv_nowakedone");
        chanPrologue();
        a.mov(RBX, RDI);
        a.bind(loopL);
        chanLock();
        a.bind(lockedL);
        a.mov(R8, Mem::at(RBX, X64_CH_HEAD));
        a.test(R8, R8);
        a.jcc(NE, haveL);
        a.mov(R9, Mem::at(RBX, X64_CH_CLOSED));
        a.test(R9, R9);
        a.jcc(NE, closedL);
        chanSleep();
        a.jmp(lockedL);
        a.bind(haveL);
        a.mov(R12, Mem::at(R8, X64_NODE_VALUE));
        a.mov(R9, Mem::at(R8, X64_NODE_NEXT));
        a.mov(Mem::at(RBX, X64_CH_HEAD), R9);
        a.test(R9, R9);
        a.jcc(NE, nonemptyL);
        a.movImm(R10, 0);
        a.mov(Mem::at(RBX, X64_CH_TAIL), R10);
        a.bind(nonemptyL);
        a.mov(R10, Mem::at(RBX, X64_CH_COUNT));
        a.subImm(R10, 1);
        a.mov(Mem::at(RBX, X64_CH_COUNT), R10);
        a.movImm(R13, 0);
        a.mov(R10, Mem::at(RBX, X64_CH_CAP));
        a.test(R10, R10);
        a.jcc(E, noWakeL);
        a.movImm(R13, 1);
        a.bind(noWakeL);
        chanUnlock();
        a.test(R13, R13);
        a.jcc(E, noWakeDoneL);
        chanWake();
        a.bind(noWakeDoneL);
        a.mov(RAX, R12);
        chanEpilogue();
        a.bind(closedL);
        chanUnlock();
        chanPanicEpilogue();
        loadStrChars(a, RDI, msgRecvClosed);
        a.jmp("h_rt_panic");
    }

    // h_rt_channel_try_recv(RDI=ch) -> RAX=Option block [tag,payload]
    {
        a.bind("h_rt_channel_try_recv");
        std::string noneL = a.newLabel("wtry_none");
        std::string nonemptyL = a.newLabel("wtry_nonempty");
        std::string noWakeL = a.newLabel("wtry_nowake");
        std::string noWakeDoneL = a.newLabel("wtry_nowakedone");
        chanPrologue();
        a.mov(RBX, RDI);
        chanLock();
        a.mov(R8, Mem::at(RBX, X64_CH_HEAD));
        a.test(R8, R8);
        a.jcc(E, noneL);
        a.mov(R12, Mem::at(R8, X64_NODE_VALUE));
        a.mov(R9, Mem::at(R8, X64_NODE_NEXT));
        a.mov(Mem::at(RBX, X64_CH_HEAD), R9);
        a.test(R9, R9);
        a.jcc(NE, nonemptyL);
        a.movImm(R10, 0);
        a.mov(Mem::at(RBX, X64_CH_TAIL), R10);
        a.bind(nonemptyL);
        a.mov(R10, Mem::at(RBX, X64_CH_COUNT));
        a.subImm(R10, 1);
        a.mov(Mem::at(RBX, X64_CH_COUNT), R10);
        a.movImm(R13, 0);
        a.mov(R10, Mem::at(RBX, X64_CH_CAP));
        a.test(R10, R10);
        a.jcc(E, noWakeL);
        a.movImm(R13, 1);
        a.bind(noWakeL);
        chanUnlock();
        a.test(R13, R13);
        a.jcc(E, noWakeDoneL);
        chanWake();
        a.bind(noWakeDoneL);
        // Build the Option block outside the lock (allocation may panic).
        a.movImm(RDI, X64_OPTION_SIZE);
        a.call("h_rt_alloc");
        a.movImm(R8, 0);  // tag: Some
        a.mov(Mem::at(RAX, X64_OPTION_TAG), R8);
        a.mov(Mem::at(RAX, X64_OPTION_PAYLOAD), R12);
        chanEpilogue();
        a.bind(noneL);
        chanUnlock();
        a.movImm(RDI, X64_OPTION_SIZE);
        a.call("h_rt_alloc");
        a.movImm(R8, 1);  // tag: None
        a.mov(Mem::at(RAX, X64_OPTION_TAG), R8);
        a.movImm(R8, 0);
        a.mov(Mem::at(RAX, X64_OPTION_PAYLOAD), R8);
        chanEpilogue();
    }

    // h_rt_channel_close(RDI=ch)
    {
        a.bind("h_rt_channel_close");
        a.push(RBX);  // 8 -> 0
        a.subImm(RSP, 0x20);  // shadow for WakeAllConditionVariable
        a.mov(RBX, RDI);
        chanLock();
        a.movImm(RAX, 1);
        a.mov(Mem::at(RBX, X64_CH_CLOSED), RAX);
        chanUnlock();
        chanWake();
        a.movImm(RAX, 0);
        a.addImm(RSP, 0x20);
        a.pop(RBX);
        a.ret();
    }

    // h_rt_channel_is_closed(RDI=ch) -> RAX=0/1
    {
        a.bind("h_rt_channel_is_closed");
        a.push(RBX);
        a.push(R12);
        a.push(R13);  // three pushes keep RSP%16==0 for the calls
        a.mov(RBX, RDI);
        chanLock();
        a.mov(R12, Mem::at(RBX, X64_CH_CLOSED));
        chanUnlock();
        a.test(R12, R12);
        a.setcc(NE, RAX);
        a.movzx8(RAX, RAX);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.ret();
    }

    // h_rt_channel_is_empty(RDI=ch) -> RAX=0/1
    {
        a.bind("h_rt_channel_is_empty");
        a.push(RBX);
        a.push(R12);
        a.push(R13);
        a.mov(RBX, RDI);
        chanLock();
        a.mov(R12, Mem::at(RBX, X64_CH_HEAD));
        chanUnlock();
        a.test(R12, R12);
        a.setcc(E, RAX);
        a.movzx8(RAX, RAX);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.ret();
    }

    // h_rt_channel_len(RDI=ch) -> RAX=count
    {
        a.bind("h_rt_channel_len");
        a.push(RBX);
        a.push(R12);
        a.push(R13);
        a.mov(RBX, RDI);
        chanLock();
        a.mov(R12, Mem::at(RBX, X64_CH_COUNT));
        chanUnlock();
        a.mov(RAX, R12);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.ret();
    }
}


// ---------------------------------------------------------------------------
// TCP / DNS / IPv6 networking runtime (Linux syscalls only; no libc).
//
// Port of the ARM64 module in src/native_rt_net.cpp; see
// src/native_rt_net.hpp for the full contract, error texts, resolver policy
// and limitations.  Only Linux x86-64 syscalls and the shared core helpers
// h_rt_alloc / h_rt_str_concat / h_rt_i64_to_str are used.  Calling
// convention: H args in RDI, RSI, RDX, RCX, R8, R9; result in RAX, second
// integer result in RDX; RBX/RBP/R12-R15 and RSP preserved.  All syscalls use
// the x86-64 numbers and argument registers (RDI, RSI, RDX, R10, R8, R9).
//
// Labels: h_rt_tcp_* (public/helpers, same names and ABI as ARM64) and
// h_net_* (read-only data), mirroring src/native_rt_net.cpp.
// ---------------------------------------------------------------------------
struct NetErrnoText {
    int err;
    const char* name;
    const char* text;
};

constexpr NetErrnoText kNetErrnoTexts[] = {
    {1, "eperm", "Operation not permitted"},
    {2, "enoent", "No such file or directory"},
    {4, "eintr", "Interrupted system call"},
    {5, "eio", "Input/output error"},
    {9, "ebadf", "Bad file descriptor"},
    {11, "eagain", "Resource temporarily unavailable"},
    {12, "enomem", "Cannot allocate memory"},
    {13, "eacces", "Permission denied"},
    {14, "efault", "Bad address"},
    {16, "ebusy", "Device or resource busy"},
    {17, "eexist", "File exists"},
    {20, "enotdir", "Not a directory"},
    {21, "eisdir", "Is a directory"},
    {22, "einval", "Invalid argument"},
    {23, "enfile", "Too many open files in system"},
    {24, "emfile", "Too many open files"},
    {27, "efbig", "File too large"},
    {28, "enospc", "No space left on device"},
    {30, "erofs", "Read-only file system"},
    {32, "epipe", "Broken pipe"},
    {36, "enametoolong", "File name too long"},
    {40, "eloop", "Too many levels of symbolic links"},
    {88, "enotsock", "Socket operation on non-socket"},
    {89, "edestaddrreq", "Destination address required"},
    {90, "emsgsize", "Message too long"},
    {91, "eprototype", "Protocol wrong type for socket"},
    {92, "enoprotoopt", "Protocol not available"},
    {93, "eprotonosupport", "Protocol not supported"},
    {94, "esocktnosupport", "Socket type not supported"},
    {95, "eopnotsupp", "Operation not supported"},
    {96, "epfnosupport", "Protocol family not supported"},
    {97, "eafnosupport", "Address family not supported by protocol"},
    {98, "eaddrinuse", "Address already in use"},
    {99, "eaddrnotavail", "Cannot assign requested address"},
    {100, "enetdown", "Network is down"},
    {101, "enetunreach", "Network is unreachable"},
    {102, "enetreset", "Network dropped connection on reset"},
    {103, "econnaborted", "Software caused connection abort"},
    {104, "econnreset", "Connection reset by peer"},
    {105, "enobufs", "No buffer space available"},
    {106, "eisconn", "Transport endpoint is already connected"},
    {107, "enotconn", "Transport endpoint is not connected"},
    {108, "eshutdown", "Cannot send after transport endpoint shutdown"},
    {110, "etimedout", "Connection timed out"},
    {111, "econnrefused", "Connection refused"},
    {112, "ehostdown", "Host is down"},
    {113, "ehostunreach", "No route to host"},
    {114, "ealready", "Operation already in progress"},
    {115, "einprogress", "Operation now in progress"},
    {125, "ecanceled", "Operation canceled"},
};

// Linux x86-64 syscall numbers used by the networking runtime.
constexpr uint64_t kX64SysRead = 0;
constexpr uint64_t kX64SysClose = 3;
constexpr uint64_t kX64SysGetpid = 39;
constexpr uint64_t kX64SysSocket = 41;
constexpr uint64_t kX64SysConnect = 42;
constexpr uint64_t kX64SysAccept = 43;
constexpr uint64_t kX64SysSendto = 44;
constexpr uint64_t kX64SysRecvfrom = 45;
constexpr uint64_t kX64SysBind = 49;
constexpr uint64_t kX64SysListen = 50;
constexpr uint64_t kX64SysSetsockopt = 54;
constexpr uint64_t kX64SysClockGettime = 228;
constexpr uint64_t kX64SysOpenat = 257;
constexpr uint64_t kX64SysPpoll = 271;
constexpr uint64_t kX64SysGetrandom = 318;

// Resolver workspace layout (inside h_rt_tcp_connect's 7168-byte frame),
// identical to the ARM64 module.
constexpr int32_t kNetOffServers = 0;      // 4 * 24: u64 family, 16-byte addr
constexpr int32_t kNetOffSrvCnt = 96;      // u64
constexpr int32_t kNetOffDnsPort = 104;    // u64
constexpr int32_t kNetOffHost = 368;       // 256 bytes (normalized lowercase)
constexpr int32_t kNetOffHostLen = 624;    // u64
constexpr int32_t kNetOffKind = 632;       // u64: 1=v4, 2=v6, 3=localhost, 4=hostname
constexpr int32_t kNetOffLitAddr = 640;    // 16 bytes
constexpr int32_t kNetOffQuery = 656;      // 512 bytes
constexpr int32_t kNetOffResp = 1168;      // 4096 bytes
constexpr int32_t kNetOffCurName = 5264;   // 256 bytes
constexpr int32_t kNetOffCname = 5520;     // 256 bytes
constexpr int32_t kNetOffScratch = 5776;   // 256 bytes
constexpr int32_t kNetOffCands = 6544;     // u64 count + 16 * 24 candidates
constexpr uint64_t kNetMaxCands = 16;
constexpr uint64_t kNetDnsAttempts = 2;
constexpr uint64_t kNetMaxCnameChain = 8;
constexpr uint64_t kNetMsgNoSignal = 0x4000;
constexpr uint64_t kNetMaxRead = 1u << 20;
constexpr uint64_t kNetAtFdcwd = static_cast<uint64_t>(-100);

// Emits a read-only H String (u64 length header + bytes + trailing NUL)
// under an explicit data label.
std::string addNetString(Asm& a, const std::string& label, const std::string& s) {
    a.dataAlign(8);
    a.dataBind(label);
    uint64_t len = s.size();
    a.dataDword(static_cast<uint32_t>(len & 0xFFFFFFFFu));
    a.dataDword(static_cast<uint32_t>(len >> 32));
    for (unsigned char c : s) a.data.push_back(c);
    a.data.push_back(0);
    return label;
}

struct X64NetData {
    // Platform-independent networking strings (error prefixes / messages).
    std::string sEmpty;
    std::string sLocalhost;
    std::string sInvalidPort;
    std::string sConnInvalidPort;
    std::string sCannotResolve;
    std::string sSocketPrefix;
    std::string sBindPrefix;
    std::string sListenPrefix;
    std::string sAcceptPrefix;
    std::string sReadPrefix;
    std::string sWritePrefix;
    std::string sClosePrefix;
    std::string sConnectPrefix;
    std::string sUnknownError;
    // Linux-only resolver path strings (/etc/hosts, /etc/resolv.conf and the
    // H_RESOLV_CONF / H_DNS_PORT hook names).  The Windows runtime resolves
    // hostnames through Winsock getaddrinfo instead.
    std::string sEtcHosts;
    std::string sResolvConf;
    std::string sProcEnviron;
    std::string sEnvResolvConf;
    std::string sEnvDnsPort;
    std::string sKeywordNameserver;
    std::vector<std::pair<int, std::string>> errnoLabels;
};

// Platform-independent networking strings shared by the Linux and Windows
// runtimes (H String header + bytes, labels h_net_*).
static void emitX64NetCommonData(Asm& a, X64NetData& d) {
    using namespace x64;
    d.sEmpty = addNetString(a, "h_net_empty_str", "");
    d.sLocalhost = addNetString(a, "h_net_localhost", "localhost");
    d.sInvalidPort = addNetString(a, "h_net_msg_invalid_port", "invalid port");
    d.sConnInvalidPort = addNetString(a, "h_net_msg_connect_invalid_port", "connect: invalid port");
    d.sCannotResolve = addNetString(a, "h_net_prefix_cannot_resolve", "connect: cannot resolve host ");
    d.sSocketPrefix = addNetString(a, "h_net_prefix_socket", "socket: ");
    d.sBindPrefix = addNetString(a, "h_net_prefix_bind", "bind: ");
    d.sListenPrefix = addNetString(a, "h_net_prefix_listen", "listen: ");
    d.sAcceptPrefix = addNetString(a, "h_net_prefix_accept", "accept: ");
    d.sReadPrefix = addNetString(a, "h_net_prefix_read", "read: ");
    d.sWritePrefix = addNetString(a, "h_net_prefix_write", "write: ");
    d.sClosePrefix = addNetString(a, "h_net_prefix_close", "close: ");
    d.sConnectPrefix = addNetString(a, "h_net_prefix_connect", "connect: ");
    d.sUnknownError = addNetString(a, "h_net_msg_unknown_error", "Unknown error ");
}

// Linux-only resolver path strings (emitted only by emitX64NetRuntime).
static void emitX64NetResolverData(Asm& a, X64NetData& d) {
    using namespace x64;
    d.sEtcHosts = addNetString(a, "h_net_path_etc_hosts", "/etc/hosts");
    d.sResolvConf = addNetString(a, "h_net_path_resolv_conf", "/etc/resolv.conf");
    d.sProcEnviron = addNetString(a, "h_net_path_proc_environ", "/proc/self/environ");
    d.sEnvResolvConf = addNetString(a, "h_net_env_resolv_conf", "H_RESOLV_CONF");
    d.sEnvDnsPort = addNetString(a, "h_net_env_dns_port", "H_DNS_PORT");
    d.sKeywordNameserver = addNetString(a, "h_net_keyword_nameserver", "nameserver");
}

// Loopback address constants and the Linux errno text table (shared: the
// Windows runtime maps Winsock WSA errors onto the same Linux errno numbers
// and error texts).
static void emitX64NetTailData(Asm& a, X64NetData& d) {
    using namespace x64;
    // Loopback addresses (16 bytes, zero padded) for the "localhost" alias.
    a.dataAlign(8);
    a.dataBind("h_net_addr_v4_loopback");
    for (unsigned char c : {127, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0})
        a.data.push_back(c);
    a.dataAlign(8);
    a.dataBind("h_net_addr_v6_loopback");
    for (int i = 0; i < 15; ++i) a.data.push_back(0);
    a.data.push_back(1);

        d.errnoLabels.reserve(std::size(kNetErrnoTexts));
    for (const NetErrnoText& e : kNetErrnoTexts) {
        std::string label = std::string("h_net_errmsg_") + e.name;
        addNetString(a, label, e.text);
        d.errnoLabels.emplace_back(e.err, std::move(label));
    }
}

// Portable Result-block / error-text / buffer-copy helpers (only call
// h_rt_alloc / h_rt_i64_to_str / h_rt_str_concat; same H ABI on both targets).
static void emitX64NetCoreHelpers(Asm& a, const X64NetData& d) {
    using namespace x64;
    auto hstr = [&](int reg, const std::string& header) {
        a.leaSymbol(reg, header);
        a.addImm(reg, 8);
    };
    auto M = [&](int off) { return Mem::at(RBP, off); };

    // h_rt_tcp_make_block(RDI=tag, RSI=payload) -> RAX = 16-byte Result block
    {
        a.bind("h_rt_tcp_make_block");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.movImm(RDI, 16);
        a.call("h_rt_alloc");
        a.mov(R8, M(-8));
        a.mov(Mem::at(RAX, 0), R8);
        a.mov(R9, M(-16));
        a.mov(Mem::at(RAX, 8), R9);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_make_err1(RDI=message String) -> RAX = Result Err(message)
    {
        a.bind("h_rt_tcp_make_err1");
        a.mov(RSI, RDI);
        a.movImm(RDI, 1);
        a.jmp("h_rt_tcp_make_block");
    }

    // h_rt_tcp_errno_msg(RDI=positive errno) -> RAX = H String (strerror text)
    {
        a.bind("h_rt_tcp_errno_msg");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        a.mov(M(-8), RDI);
        std::string fallback = a.newLabel("em_fallback");
        std::string ret = a.newLabel("em_ret");
        std::vector<std::string> targets;
        targets.reserve(d.errnoLabels.size());
        for (const auto& entry : d.errnoLabels) {
            std::string t = a.newLabel("em_e" + std::to_string(entry.first));
            a.cmpImm(RDI, entry.first);
            a.jcc(E, t);
            targets.push_back(std::move(t));
        }
        a.jmp(fallback);
        for (size_t i = 0; i < d.errnoLabels.size(); ++i) {
            a.bind(targets[i]);
            hstr(RAX, d.errnoLabels[i].second);
            a.jmp(ret);
        }
        a.bind(fallback);
        // "Unknown error " + decimal(errno)
        a.mov(RDI, M(-8));
        a.call("h_rt_i64_to_str");
        a.mov(M(-16), RAX);
        hstr(RDI, d.sUnknownError);
        a.mov(RSI, M(-16));
        a.call("h_rt_str_concat");
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_make_errno(RDI=prefix String, RSI=negative errno)
    //     -> RAX = Result Err(prefix + strerror(-errno))
    {
        a.bind("h_rt_tcp_make_errno");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        a.mov(M(-8), RDI);
        a.mov(RAX, RSI);
        a.neg(RAX);
        a.mov(RDI, RAX);
        a.call("h_rt_tcp_errno_msg");
        a.mov(RSI, RAX);
        a.mov(RDI, M(-8));
        a.call("h_rt_str_concat");
        a.mov(RSI, RAX);
        a.movImm(RDI, 1);
        a.call("h_rt_tcp_make_block");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_str_from_buf(RDI=src, RSI=len) -> RAX = copied H String
    {
        a.bind("h_rt_tcp_str_from_buf");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.mov(RDI, RSI);
        a.addImm(RDI, 8);
        a.call("h_rt_alloc");
        a.mov(M(-24), RAX);
        a.mov(RCX, M(-16));
        a.mov(Mem::at(RAX, 0), RCX);
        a.mov(RDI, RAX);
        a.addImm(RDI, 8);
        a.mov(RSI, M(-8));
        a.mov(RCX, M(-16));
        emitCopyBytes(a, RSI, RDI, RCX, RDX);
        a.mov(RAX, M(-24));
        a.addImm(RAX, 8);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }
}

// Portable byte-compare helper used by the host preparation code.
static void emitX64NetMemeq(Asm& a) {
    using namespace x64;
    // h_rt_tcp_memeq(RDI=a, RSI=b, RDX=len) -> RAX = 1 equal / 0 different
    {
        a.bind("h_rt_tcp_memeq");
        std::string loop = a.newLabel("meq_loop");
        std::string diff = a.newLabel("meq_diff");
        std::string done = a.newLabel("meq_done");
        a.xor_(R8, R8);
        a.bind(loop);
        a.cmp(R8, RDX);
        a.jcc(GE, done);
        a.ldrb(R9, Mem::indexed(RDI, R8, 1, 0));
        a.ldrb(R10, Mem::indexed(RSI, R8, 1, 0));
        a.cmp(R9, R10);
        a.jcc(NE, diff);
        a.inc(R8);
        a.jmp(loop);
        a.bind(done);
        a.movImm(RAX, 1);
        a.ret();
        a.bind(diff);
        a.xor_(RAX, RAX);
        a.ret();
    }
}

// Portable literal parsers, candidate list and host normalization
// (strict dotted-quad IPv4, inet_pton-style IPv6, localhost alias, hostname
// validation; identical classification on Linux and Windows).
static void emitX64NetAddrHelpers(Asm& a, const X64NetData& d) {
    using namespace x64;
    auto hstr = [&](int reg, const std::string& header) {
        a.leaSymbol(reg, header);
        a.addImm(reg, 8);
    };
    auto M = [&](int off) { return Mem::at(RBP, off); };

    // h_rt_tcp_parse_ipv4(RDI=ptr, RSI=len, RDX=out4) -> RAX = 1 ok / 0 fail
    // Strict dotted-quad, exactly four decimal octets 0..255 (1-3 digits,
    // leading zeros decimal), no trailing dot, length 1..15; network order.
    {
        a.bind("h_rt_tcp_parse_ipv4");
        std::string outer = a.newLabel("pi4_outer");
        std::string digits = a.newLabel("pi4_digits");
        std::string octEnd = a.newLabel("pi4_octend");
        std::string atDot = a.newLabel("pi4_atdot");
        std::string fail = a.newLabel("pi4_fail");
        std::string ok = a.newLabel("pi4_ok");
        std::string ret = a.newLabel("pi4_ret");
        // RDI ptr, RSI len, RDX out; R8 i, R9 octet idx, R10 digit count,
        // R11 octet value, RAX byte, RCX temp.
        a.test(RSI, RSI);
        a.jcc(E, fail);
        a.cmpImm(RSI, 15);
        a.jcc(G, fail);
        a.xor_(R8, R8);
        a.xor_(R9, R9);
        a.bind(outer);
        a.xor_(R10, R10);
        a.xor_(R11, R11);
        a.bind(digits);
        a.cmp(R8, RSI);
        a.jcc(GE, octEnd);
        a.ldrb(RAX, Mem::indexed(RDI, R8, 1, 0));
        a.cmpImm(RAX, 46);
        a.jcc(E, octEnd);
        a.cmpImm(RAX, 48);
        a.jcc(L, fail);
        a.cmpImm(RAX, 57);
        a.jcc(G, fail);
        a.cmpImm(R10, 3);
        a.jcc(GE, fail);
        a.imulImm(R11, 10);
        a.subImm(RAX, 48);
        a.add(R11, RAX);
        a.cmpImm(R11, 255);
        a.jcc(G, fail);
        a.inc(R10);
        a.inc(R8);
        a.jmp(digits);
        a.bind(octEnd);
        a.test(R10, R10);
        a.jcc(E, fail);
        a.cmpImm(R9, 4);
        a.jcc(GE, fail);
        a.mov(RCX, RDX);
        a.add(RCX, R9);
        a.strb(R11, Mem::at(RCX, 0));
        a.inc(R9);
        a.cmp(R8, RSI);
        a.jcc(NE, atDot);
        a.cmpImm(R9, 4);
        a.jcc(NE, fail);
        a.jmp(ok);
        a.bind(atDot);
        a.inc(R8);
        a.cmp(R8, RSI);
        a.jcc(L, outer);
        a.jmp(fail);
        a.bind(ok);
        a.movImm(RAX, 1);
        a.jmp(ret);
        a.bind(fail);
        a.xor_(RAX, RAX);
        a.bind(ret);
        a.ret();
    }

    // h_rt_tcp_hexval(RDI=byte) -> RAX = 0..15 or -1
    {
        a.bind("h_rt_tcp_hexval");
        std::string alpha = a.newLabel("hv_alpha");
        std::string lower = a.newLabel("hv_lower");
        std::string fail = a.newLabel("hv_fail");
        a.cmpImm(RDI, 48);
        a.jcc(L, fail);
        a.cmpImm(RDI, 57);
        a.jcc(G, alpha);
        a.mov(RAX, RDI);
        a.subImm(RAX, 48);
        a.ret();
        a.bind(alpha);
        a.cmpImm(RDI, 65);
        a.jcc(L, fail);
        a.cmpImm(RDI, 70);
        a.jcc(G, lower);
        a.mov(RAX, RDI);
        a.subImm(RAX, 55);
        a.ret();
        a.bind(lower);
        a.cmpImm(RDI, 97);
        a.jcc(L, fail);
        a.cmpImm(RDI, 102);
        a.jcc(G, fail);
        a.mov(RAX, RDI);
        a.subImm(RAX, 87);
        a.ret();
        a.bind(fail);
        a.movImm(RAX, static_cast<uint64_t>(-1));
        a.ret();
    }

    // h_rt_tcp_parse_ipv6(RDI=ptr, RSI=len, RDX=out16) -> RAX = 1 ok / 0 fail
    // inet_pton-style: up to 8 groups, at most one "::", optional embedded
    // dotted-quad tail, upper/lowercase hex; no scope/zone suffixes.
    {
        a.bind("h_rt_tcp_parse_ipv6");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 176);
        // slots: -8 ptr, -16 len, -24 out, -32 i, -40 n, -48 seenDouble,
        // -56 dpos, -64 scan, -72 val, -80 nDigits, -88 zeroCount.
        // groups[8] at RBP-176 (64 bytes), v4 temp at RBP-112 (4 bytes).
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.mov(M(-24), RDX);
        std::string fail = a.newLabel("pi6_fail");
        std::string loop = a.newLabel("pi6_loop");
        std::string scan = a.newLabel("pi6_scan");
        std::string scanEnd = a.newLabel("pi6_scanend");
        std::string isV4 = a.newLabel("pi6_isv4");
        std::string hexLoop = a.newLabel("pi6_hexloop");
        std::string hexEnd = a.newLabel("pi6_hexend");
        std::string groupStore = a.newLabel("pi6_groupstore");
        std::string loopDone = a.newLabel("pi6_loopdone");
        std::string singleColon = a.newLabel("pi6_singlecolon");
        std::string seenDoubleL = a.newLabel("pi6_seendouble");
        std::string expand = a.newLabel("pi6_expand");
        std::string gLoop = a.newLabel("pi6_gloop");
        std::string gDone = a.newLabel("pi6_gdone");
        std::string noShift = a.newLabel("pi6_noshift");
        std::string ok = a.newLabel("pi6_ok");
        std::string ret = a.newLabel("pi6_ret");
        std::string startCheck = a.newLabel("pi6_start");
        a.xor_(RAX, RAX);
        a.mov(M(-112), RAX);
        a.mov(M(-104), RAX);
        a.mov(M(-32), RAX);  // i
        a.mov(M(-40), RAX);  // n
        a.mov(M(-48), RAX);  // seenDouble
        a.mov(M(-56), RAX);  // dpos
        a.mov(RSI, M(-16));
        a.cmpImm(RSI, 2);
        a.jcc(L, fail);
        a.mov(RDI, M(-8));
        a.ldrb(RAX, Mem::at(RDI, 0));
        a.cmpImm(RAX, 58);
        a.jcc(NE, startCheck);
        a.ldrb(RAX, Mem::at(RDI, 1));
        a.cmpImm(RAX, 58);
        a.jcc(NE, fail);
        a.movImm(RAX, 1);
        a.mov(M(-48), RAX);  // seenDouble = 1
        a.xor_(RAX, RAX);
        a.mov(M(-56), RAX);  // dpos = 0
        a.movImm(RAX, 2);
        a.mov(M(-32), RAX);  // i = 2
        a.cmp(RAX, RSI);
        a.jcc(E, loopDone);
        a.jmp(loop);
        a.bind(startCheck);
        a.cmpImm(RAX, 58);
        a.jcc(E, fail);
        a.bind(loop);
        a.mov(RAX, M(-32));
        a.mov(M(-64), RAX);  // scan = i
        a.bind(scan);
        a.mov(RCX, M(-64));
        a.mov(RSI, M(-16));
        a.cmp(RCX, RSI);
        a.jcc(GE, scanEnd);
        a.mov(RDI, M(-8));
        a.ldrb(RAX, Mem::indexed(RDI, RCX, 1, 0));
        a.cmpImm(RAX, 58);
        a.jcc(E, scanEnd);
        a.cmpImm(RAX, 46);
        a.jcc(E, isV4);
        a.inc(RCX);
        a.mov(M(-64), RCX);
        a.jmp(scan);
        a.bind(scanEnd);
        a.xor_(RAX, RAX);
        a.mov(M(-72), RAX);  // val = 0
        a.mov(M(-80), RAX);  // nDigits = 0
        a.bind(hexLoop);
        a.mov(RCX, M(-32));
        a.mov(RSI, M(-16));
        a.cmp(RCX, RSI);
        a.jcc(GE, hexEnd);
        a.mov(RDI, M(-8));
        a.ldrb(RDI, Mem::indexed(RDI, RCX, 1, 0));
        a.call("h_rt_tcp_hexval");
        a.cmpImm(RAX, 0);
        a.jcc(L, hexEnd);
        a.mov(RCX, M(-80));
        a.cmpImm(RCX, 4);
        a.jcc(GE, fail);
        a.mov(R8, M(-72));
        a.shlImm(R8, 4);
        a.or_(R8, RAX);
        a.mov(M(-72), R8);
        a.inc(RCX);
        a.mov(M(-80), RCX);
        a.mov(R8, M(-32));
        a.inc(R8);
        a.mov(M(-32), R8);
        a.jmp(hexLoop);
        a.bind(hexEnd);
        a.mov(RCX, M(-80));
        a.test(RCX, RCX);
        a.jcc(E, fail);
        a.mov(RCX, M(-32));
        a.mov(RSI, M(-16));
        a.cmp(RCX, RSI);
        a.jcc(E, groupStore);
        a.mov(RDI, M(-8));
        a.ldrb(RAX, Mem::indexed(RDI, RCX, 1, 0));
        a.cmpImm(RAX, 58);
        a.jcc(NE, fail);
        a.bind(groupStore);
        a.mov(R8, M(-40));
        a.cmpImm(R8, 8);
        a.jcc(GE, fail);
        a.mov(RDX, R8);
        a.shlImm(RDX, 3);
        a.lea(R9, RBP, -176);
        a.add(R9, RDX);
        a.mov(RAX, M(-72));
        a.mov(Mem::at(R9, 0), RAX);
        a.inc(R8);
        a.mov(M(-40), R8);  // n
        a.mov(RCX, M(-32));
        a.mov(RSI, M(-16));
        a.cmp(RCX, RSI);
        a.jcc(E, loopDone);
        a.mov(RDX, RCX);
        a.inc(RDX);
        a.cmp(RDX, RSI);
        a.jcc(GE, fail);
        a.mov(RDI, M(-8));
        a.ldrb(RAX, Mem::indexed(RDI, RDX, 1, 0));
        a.cmpImm(RAX, 58);
        a.jcc(NE, singleColon);
        a.mov(RAX, M(-48));
        a.test(RAX, RAX);
        a.jcc(NE, fail);
        a.movImm(RAX, 1);
        a.mov(M(-48), RAX);  // seenDouble = 1
        a.mov(M(-56), R8);   // dpos = n
        a.addImm(RCX, 2);
        a.mov(M(-32), RCX);
        a.cmp(RCX, RSI);
        a.jcc(E, loopDone);
        a.jmp(loop);
        a.bind(singleColon);
        a.inc(RCX);
        a.mov(M(-32), RCX);
        a.jmp(loop);
        a.bind(isV4);
        a.mov(R8, M(-40));
        a.cmpImm(R8, 6);
        a.jcc(G, fail);
        a.mov(RDI, M(-8));
        a.mov(RCX, M(-32));
        a.add(RDI, RCX);
        a.mov(RSI, M(-16));
        a.sub(RSI, RCX);
        a.lea(RDX, RBP, -112);
        a.call("h_rt_tcp_parse_ipv4");
        a.test(RAX, RAX);
        a.jcc(E, fail);
        a.ldrb(RAX, M(-112));
        a.shlImm(RAX, 8);
        a.ldrb(RCX, M(-111));
        a.or_(RAX, RCX);
        a.ldrb(RDX, M(-110));
        a.shlImm(RDX, 8);
        a.ldrb(RCX, M(-109));
        a.or_(RDX, RCX);
        a.mov(R8, M(-40));
        a.mov(RCX, R8);
        a.shlImm(RCX, 3);
        a.lea(R9, RBP, -176);
        a.add(R9, RCX);
        a.mov(Mem::at(R9, 0), RAX);
        a.mov(Mem::at(R9, 8), RDX);
        a.addImm(R8, 2);
        a.mov(M(-40), R8);
        a.jmp(loopDone);
        a.bind(loopDone);
        a.mov(RAX, M(-48));
        a.test(RAX, RAX);
        a.jcc(NE, seenDoubleL);
        a.mov(RAX, M(-40));
        a.cmpImm(RAX, 8);
        a.jcc(NE, fail);
        a.xor_(RAX, RAX);
        a.mov(M(-88), RAX);  // zeroCount = 0
        a.jmp(expand);
        a.bind(seenDoubleL);
        a.mov(RAX, M(-40));
        a.cmpImm(RAX, 8);
        a.jcc(GE, fail);
        a.movImm(RCX, 8);
        a.sub(RCX, RAX);
        a.mov(M(-88), RCX);  // zeroCount = 8 - n
        a.bind(expand);
        a.mov(R9, M(-24));
        a.xor_(RAX, RAX);
        a.mov(Mem::at(R9, 0), RAX);
        a.mov(Mem::at(R9, 8), RAX);
        a.xor_(R10, R10);  // idx
        a.bind(gLoop);
        a.mov(R11, M(-40));
        a.cmp(R10, R11);
        a.jcc(GE, gDone);
        a.mov(R8, R10);  // srcGroup
        a.mov(RAX, M(-48));
        a.test(RAX, RAX);
        a.jcc(E, noShift);
        a.mov(RCX, M(-56));
        a.cmp(R10, RCX);
        a.jcc(L, noShift);
        a.mov(RCX, M(-88));
        a.add(R8, RCX);
        a.bind(noShift);
        a.mov(R9, R8);
        a.shlImm(R9, 1);
        a.mov(RDX, M(-24));
        a.add(R9, RDX);
        a.mov(RCX, R10);
        a.shlImm(RCX, 3);
        a.lea(R11, RBP, -176);
        a.add(R11, RCX);
        a.mov(R11, Mem::at(R11, 0));
        a.mov(RAX, R11);
        a.shrImm(RAX, 8);
        a.strb(RAX, Mem::at(R9, 0));
        a.strb(R11, Mem::at(R9, 1));
        a.inc(R10);
        a.jmp(gLoop);
        a.bind(gDone);
        a.movImm(RAX, 1);
        a.jmp(ret);
        a.bind(fail);
        a.xor_(RAX, RAX);
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_add_cand(RDI=ws, RSI=family, RDX=addrPtr)
    // Appends a 24-byte candidate {u64 family; 16-byte addr} after the u64
    // count at ws+kNetOffCands (IPv4 zero padded); silent once 16 exist.
    {
        a.bind("h_rt_tcp_add_cand");
        std::string done = a.newLabel("ac_done");
        std::string copy16 = a.newLabel("ac_copy16");
        std::string afterCopy = a.newLabel("ac_after");
        a.mov(RAX, Mem::at(RDI, kNetOffCands));
        a.cmpImm(RAX, static_cast<int32_t>(kNetMaxCands));
        a.jcc(GE, done);
        a.imulImm(RAX, 24);
        a.lea(R8, RDI, kNetOffCands + 8);
        a.add(R8, RAX);
        a.mov(Mem::at(R8, 0), RSI);
        a.lea(R9, R8, 8);
        a.cmpImm(RSI, 4);
        a.jcc(NE, copy16);
        a.xor_(R10, R10);
        a.mov(Mem::at(R9, 0), R10);
        a.mov(Mem::at(R9, 8), R10);
        for (int k = 0; k < 4; ++k) {
            a.ldrb(R10, Mem::at(RDX, k));
            a.strb(R10, Mem::at(R9, k));
        }
        a.jmp(afterCopy);
        a.bind(copy16);
        a.mov(R10, Mem::at(RDX, 0));
        a.mov(R11, Mem::at(RDX, 8));
        a.mov(Mem::at(R9, 0), R10);
        a.mov(Mem::at(R9, 8), R11);
        a.bind(afterCopy);
        a.mov(R10, Mem::at(RDI, kNetOffCands));
        a.inc(R10);
        a.mov(Mem::at(RDI, kNetOffCands), R10);
        a.bind(done);
        a.ret();
    }

    // h_rt_tcp_prepare_host(RDI=ws, RSI=hostPtr, RDX=hostLen) -> RAX=1 ok/0 fail
    // Normalizes the host into ws+kNetOffHost (lowercase, optional trailing
    // dot and [brackets] stripped) and classifies it at ws+kNetOffKind.
    {
        a.bind("h_rt_tcp_prepare_host");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        // slots: -8 ws, -16 hostPtr, -24 hostLen, -32 start, -40 len,
        // -48 idx, -56 bracket, -64 labelLen.
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.mov(M(-24), RDX);
        std::string fail = a.newLabel("ph2_fail");
        std::string ok = a.newLabel("ph2_ok");
        std::string ret = a.newLabel("ph2_ret");
        std::string noBracket = a.newLabel("ph2_nobracket");
        std::string copyDone = a.newLabel("ph2_copydone");
        std::string noUp = a.newLabel("ph2_noup");
        std::string noStrip = a.newLabel("ph2_nostrip");
        std::string bracketPath = a.newLabel("ph2_bracket");
        std::string scanColon = a.newLabel("ph2_scancolon");
        std::string noColon = a.newLabel("ph2_nocolon");
        std::string hasColon = a.newLabel("ph2_hascolon");
        std::string notV4 = a.newLabel("ph2_notv4");
        std::string notLocal = a.newLabel("ph2_notlocal");
        std::string numCheck = a.newLabel("ph2_numcheck");
        std::string numDot = a.newLabel("ph2_numdot");
        std::string numBreak = a.newLabel("ph2_numbreak");
        std::string validLoop = a.newLabel("ph2_validloop");
        std::string validChar = a.newLabel("ph2_validchar");
        std::string validOther = a.newLabel("ph2_validother");
        std::string validPunct = a.newLabel("ph2_validpunct");
        std::string validAccept = a.newLabel("ph2_validaccept");
        std::string validEnd = a.newLabel("ph2_validend");
        a.mov(RSI, M(-24));
        a.test(RSI, RSI);
        a.jcc(E, fail);
        a.cmpImm(RSI, 255);
        a.jcc(G, fail);
        a.xor_(RAX, RAX);
        a.mov(M(-32), RAX);  // start
        a.mov(M(-40), RSI);  // len
        a.mov(M(-56), RAX);  // bracket
        a.mov(RDI, M(-16));
        a.ldrb(RAX, Mem::at(RDI, 0));
        a.cmpImm(RAX, 91);  // '['
        a.jcc(NE, noBracket);
        a.cmpImm(RSI, 3);
        a.jcc(L, fail);
        a.mov(R8, RDI);
        a.add(R8, RSI);
        a.dec(R8);
        a.ldrb(RAX, Mem::at(R8, 0));
        a.cmpImm(RAX, 93);  // ']'
        a.jcc(NE, fail);
        a.movImm(RAX, 1);
        a.mov(M(-56), RAX);
        a.mov(M(-32), RAX);  // start = 1
        a.subImm(RSI, 2);
        a.mov(M(-40), RSI);  // len = hostLen - 2
        a.bind(noBracket);
        a.xor_(RAX, RAX);
        a.mov(M(-48), RAX);  // idx = 0
        std::string copyLoop = a.newLabel("ph2_copy");
        a.bind(copyLoop);
        a.mov(R8, M(-48));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, copyDone);
        a.mov(R10, M(-32));
        a.add(R10, R8);
        a.mov(R11, M(-16));
        a.add(R11, R10);
        a.ldrb(RAX, Mem::at(R11, 0));
        a.cmpImm(RAX, 65);
        a.jcc(L, noUp);
        a.cmpImm(RAX, 90);
        a.jcc(G, noUp);
        a.addImm(RAX, 32);
        a.bind(noUp);
        a.cmpImm(RAX, 32);
        a.jcc(LE, fail);
        a.cmpImm(RAX, 126);
        a.jcc(G, fail);
        a.mov(R11, M(-8));
        a.add(R11, R8);
        a.strb(RAX, Mem::at(R11, kNetOffHost));
        a.inc(R8);
        a.mov(M(-48), R8);
        a.jmp(copyLoop);
        a.bind(copyDone);
        a.mov(R9, M(-40));
        a.test(R9, R9);
        a.jcc(E, fail);
        a.mov(R10, M(-8));
        a.add(R10, R9);
        a.dec(R10);
        a.ldrb(RAX, Mem::at(R10, kNetOffHost));
        a.cmpImm(RAX, 46);  // '.'
        a.jcc(NE, noStrip);
        a.dec(R9);
        a.mov(M(-40), R9);
        a.test(R9, R9);
        a.jcc(E, fail);
        a.bind(noStrip);
        a.mov(R10, M(-8));
        a.mov(Mem::at(R10, kNetOffHostLen), R9);
        a.mov(RAX, M(-56));
        a.test(RAX, RAX);
        a.jcc(NE, bracketPath);
        a.jmp(scanColon);
        a.bind(bracketPath);
        a.mov(RDI, M(-8));
        a.addImm(RDI, kNetOffHost);
        a.mov(RDX, M(-8));
        a.addImm(RDX, kNetOffLitAddr);
        a.call("h_rt_tcp_parse_ipv6");
        a.test(RAX, RAX);
        a.jcc(E, fail);
        a.mov(R9, M(-8));
        a.movImm(RAX, 2);
        a.mov(Mem::at(R9, kNetOffKind), RAX);
        a.jmp(ok);
        a.bind(scanColon);
        a.xor_(RAX, RAX);
        a.mov(M(-48), RAX);
        std::string scanLoop = a.newLabel("ph2_scanloop");
        a.bind(scanLoop);
        a.mov(R8, M(-48));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, noColon);
        a.mov(R10, M(-8));
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, kNetOffHost));
        a.cmpImm(RAX, 58);
        a.jcc(E, hasColon);
        a.inc(R8);
        a.mov(M(-48), R8);
        a.jmp(scanLoop);
        a.bind(hasColon);
        a.mov(RDI, M(-8));
        a.addImm(RDI, kNetOffHost);
        a.mov(RSI, M(-40));
        a.mov(RDX, M(-8));
        a.addImm(RDX, kNetOffLitAddr);
        a.call("h_rt_tcp_parse_ipv6");
        a.test(RAX, RAX);
        a.jcc(E, fail);
        a.mov(R9, M(-8));
        a.movImm(RAX, 2);
        a.mov(Mem::at(R9, kNetOffKind), RAX);
        a.jmp(ok);
        a.bind(noColon);
        a.mov(RDI, M(-8));
        a.addImm(RDI, kNetOffHost);
        a.mov(RSI, M(-40));
        a.mov(RDX, M(-8));
        a.addImm(RDX, kNetOffLitAddr);
        a.call("h_rt_tcp_parse_ipv4");
        a.test(RAX, RAX);
        a.jcc(E, notV4);
        a.mov(R9, M(-8));
        a.movImm(RAX, 1);
        a.mov(Mem::at(R9, kNetOffKind), RAX);
        a.jmp(ok);
        a.bind(notV4);
        a.mov(R9, M(-40));
        a.cmpImm(R9, 9);
        a.jcc(NE, notLocal);
        a.mov(RDI, M(-8));
        a.addImm(RDI, kNetOffHost);
        hstr(RSI, d.sLocalhost);
        a.movImm(RDX, 9);
        a.call("h_rt_tcp_memeq");
        a.test(RAX, RAX);
        a.jcc(E, notLocal);
        a.mov(R9, M(-8));
        a.movImm(RAX, 3);
        a.mov(Mem::at(R9, kNetOffKind), RAX);
        a.jmp(ok);
        a.bind(notLocal);
        a.xor_(RAX, RAX);
        a.mov(M(-48), RAX);
        a.bind(numCheck);
        a.mov(R8, M(-48));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, fail);
        a.mov(R10, M(-8));
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, kNetOffHost));
        a.cmpImm(RAX, 48);
        a.jcc(L, numBreak);
        a.cmpImm(RAX, 57);
        a.jcc(G, numDot);
        a.inc(R8);
        a.mov(M(-48), R8);
        a.jmp(numCheck);
        a.bind(numDot);
        a.cmpImm(RAX, 46);
        a.jcc(NE, numBreak);
        a.inc(R8);
        a.mov(M(-48), R8);
        a.jmp(numCheck);
        a.bind(numBreak);
        a.cmpImm(R9, 253);
        a.jcc(G, fail);
        a.xor_(RAX, RAX);
        a.mov(M(-48), RAX);  // idx
        a.mov(M(-64), RAX);  // labelLen
        a.bind(validLoop);
        a.mov(R8, M(-48));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, validEnd);
        a.mov(R10, M(-8));
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, kNetOffHost));
        a.cmpImm(RAX, 46);
        a.jcc(NE, validChar);
        a.mov(R11, M(-64));
        a.test(R11, R11);
        a.jcc(E, fail);
        a.xor_(R11, R11);
        a.mov(M(-64), R11);
        a.inc(R8);
        a.mov(M(-48), R8);
        a.jmp(validLoop);
        a.bind(validChar);
        a.cmpImm(RAX, 97);
        a.jcc(L, validOther);
        a.cmpImm(RAX, 122);
        a.jcc(LE, validAccept);
        a.bind(validOther);
        a.cmpImm(RAX, 48);
        a.jcc(L, validPunct);
        a.cmpImm(RAX, 57);
        a.jcc(LE, validAccept);
        a.bind(validPunct);
        a.cmpImm(RAX, 45);
        a.jcc(E, validAccept);
        a.cmpImm(RAX, 95);
        a.jcc(NE, fail);
        a.bind(validAccept);
        a.mov(R11, M(-64));
        a.inc(R11);
        a.mov(M(-64), R11);
        a.cmpImm(R11, 63);
        a.jcc(G, fail);
        a.inc(R8);
        a.mov(M(-48), R8);
        a.jmp(validLoop);
        a.bind(validEnd);
        a.mov(R11, M(-64));
        a.test(R11, R11);
        a.jcc(E, fail);
        a.mov(R9, M(-8));
        a.movImm(RAX, 4);
        a.mov(Mem::at(R9, kNetOffKind), RAX);
        a.bind(ok);
        a.movImm(RAX, 1);
        a.jmp(ret);
        a.bind(fail);
        a.xor_(RAX, RAX);
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }
}

static void emitX64NetRuntime(Asm& a) {
    using namespace x64;

    // -----------------------------------------------------------------------
    // Static data (all labels prefixed h_net_.) and shared portable helpers.
    // -----------------------------------------------------------------------
    X64NetData d;
    emitX64NetCommonData(a, d);
    emitX64NetResolverData(a, d);
    emitX64NetTailData(a, d);
    const std::string& sEmpty = d.sEmpty;
    const std::string& sLocalhost = d.sLocalhost;
    const std::string& sInvalidPort = d.sInvalidPort;
    const std::string& sConnInvalidPort = d.sConnInvalidPort;
    const std::string& sCannotResolve = d.sCannotResolve;
    const std::string& sSocketPrefix = d.sSocketPrefix;
    const std::string& sBindPrefix = d.sBindPrefix;
    const std::string& sListenPrefix = d.sListenPrefix;
    const std::string& sAcceptPrefix = d.sAcceptPrefix;
    const std::string& sReadPrefix = d.sReadPrefix;
    const std::string& sWritePrefix = d.sWritePrefix;
    const std::string& sClosePrefix = d.sClosePrefix;
    const std::string& sConnectPrefix = d.sConnectPrefix;
    const std::string& sEtcHosts = d.sEtcHosts;
    const std::string& sResolvConf = d.sResolvConf;
    const std::string& sProcEnviron = d.sProcEnviron;
    const std::string& sEnvResolvConf = d.sEnvResolvConf;
    const std::string& sEnvDnsPort = d.sEnvDnsPort;
    const std::string& sKeywordNameserver = d.sKeywordNameserver;

    auto hstr = [&](int reg, const std::string& header) {
        a.leaSymbol(reg, header);
        a.addImm(reg, 8);
    };
    // Raw Linux x86-64 syscall: syscall number in RAX, result in RAX.
    auto sys = [&](uint64_t nr) {
        a.movImm(RAX, nr);
        a.syscall();
    };
    // Frame-relative locals for the current function (RBP frame pointer).
    auto M = [&](int off) { return Mem::at(RBP, off); };

    // =======================================================================
    // Internal helpers
    // =======================================================================
    emitX64NetCoreHelpers(a, d);

    // h_rt_tcp_parse_host(RDI=host String) -> RAX=packed IPv4, RDX=ok(0/1)
    // Legacy helper: accepts exact "localhost" and strict dotted-quad IPv4.
    {
        a.bind("h_rt_tcp_parse_host");
        std::string notLocal = a.newLabel("ph_notlocal");
        std::string localOk = a.newLabel("ph_localok");
        std::string lhLoop = a.newLabel("ph_lh_loop");
        std::string octOuter = a.newLabel("ph_oct_outer");
        std::string octDigits = a.newLabel("ph_oct_digits");
        std::string octEnd = a.newLabel("ph_oct_end");
        std::string atDot = a.newLabel("ph_at_dot");
        std::string fail = a.newLabel("ph_fail");
        std::string ret = a.newLabel("ph_ret");
        // RDI = host bytes, RSI = host length
        a.mov(RSI, Mem::at(RDI, -8));
        // "localhost" (exact, 9 bytes) -> 127.0.0.1
        a.cmpImm(RSI, 9);
        a.jcc(NE, notLocal);
        hstr(RDX, sLocalhost);
        a.xor_(R8, R8);
        a.bind(lhLoop);
        a.cmpImm(R8, 9);
        a.jcc(GE, localOk);
        a.mov(RAX, RDI);
        a.add(RAX, R8);
        a.ldrb(RAX, Mem::at(RAX, 0));
        a.mov(RCX, RDX);
        a.add(RCX, R8);
        a.ldrb(RCX, Mem::at(RCX, 0));
        a.cmp(RAX, RCX);
        a.jcc(NE, notLocal);
        a.inc(R8);
        a.jmp(lhLoop);
        a.bind(localOk);
        a.movImm(RAX, 0x0100007FULL);
        a.movImm(RDX, 1);
        a.jmp(ret);

        a.bind(notLocal);
        a.xor_(R8, R8);    // i
        a.xor_(R9, R9);    // packed address
        a.xor_(R10, R10);  // octet index
        a.bind(octOuter);
        a.xor_(R11, R11);  // digit count
        a.xor_(RAX, RAX);  // octet value
        a.bind(octDigits);
        a.cmp(R8, RSI);
        a.jcc(GE, octEnd);
        a.mov(RCX, RDI);
        a.add(RCX, R8);
        a.ldrb(RCX, Mem::at(RCX, 0));
        a.cmpImm(RCX, 46);  // '.'
        a.jcc(E, octEnd);
        a.cmpImm(RCX, 48);
        a.jcc(L, fail);
        a.cmpImm(RCX, 57);
        a.jcc(G, fail);
        a.cmpImm(R11, 3);
        a.jcc(GE, fail);
        a.imulImm(RAX, 10);
        a.subImm(RCX, 48);
        a.add(RAX, RCX);
        a.cmpImm(RAX, 255);
        a.jcc(G, fail);
        a.inc(R11);
        a.inc(R8);
        a.jmp(octDigits);
        a.bind(octEnd);
        a.test(R11, R11);
        a.jcc(E, fail);  // empty octet
        a.mov(RCX, R10);
        a.shlImm(RCX, 3);  // CL = 8 * octet index
        a.mov(RDX, RAX);
        a.shlCl(RDX);
        a.or_(R9, RDX);
        a.inc(R10);
        a.cmp(R8, RSI);
        a.jcc(NE, atDot);
        a.cmpImm(R10, 4);
        a.jcc(NE, fail);
        a.mov(RAX, R9);
        a.movImm(RDX, 1);
        a.jmp(ret);
        a.bind(atDot);
        a.cmpImm(R10, 4);
        a.jcc(GE, fail);
        a.inc(R8);
        a.jmp(octOuter);
        a.bind(fail);
        a.xor_(RAX, RAX);
        a.xor_(RDX, RDX);
        a.bind(ret);
        a.ret();
    }

    emitX64NetMemeq(a);
    // h_rt_tcp_memeq_ci(RDI=a, RSI=b, RDX=len) -> RAX = 1 equal / 0 different
    {
        a.bind("h_rt_tcp_memeq_ci");
        std::string loop = a.newLabel("meqi_loop");
        std::string diff = a.newLabel("meqi_diff");
        std::string done = a.newLabel("meqi_done");
        std::string noUpA = a.newLabel("meqi_noupa");
        std::string noUpB = a.newLabel("meqi_noupb");
        a.xor_(R8, R8);
        a.bind(loop);
        a.cmp(R8, RDX);
        a.jcc(GE, done);
        a.ldrb(R9, Mem::indexed(RDI, R8, 1, 0));
        a.ldrb(R10, Mem::indexed(RSI, R8, 1, 0));
        a.cmpImm(R9, 65);
        a.jcc(L, noUpA);
        a.cmpImm(R9, 90);
        a.jcc(G, noUpA);
        a.addImm(R9, 32);
        a.bind(noUpA);
        a.cmpImm(R10, 65);
        a.jcc(L, noUpB);
        a.cmpImm(R10, 90);
        a.jcc(G, noUpB);
        a.addImm(R10, 32);
        a.bind(noUpB);
        a.cmp(R9, R10);
        a.jcc(NE, diff);
        a.inc(R8);
        a.jmp(loop);
        a.bind(done);
        a.movImm(RAX, 1);
        a.ret();
        a.bind(diff);
        a.xor_(RAX, RAX);
        a.ret();
    }

    // h_rt_tcp_memcpy(RDI=dst, RSI=src, RDX=len) -> RAX = dst
    {
        a.bind("h_rt_tcp_memcpy");
        a.mov(R8, RDI);
        emitCopyBytes(a, RSI, RDI, RDX, RCX);
        a.mov(RAX, R8);
        a.ret();
    }

    // h_rt_tcp_memzero(RDI=dst, RSI=len)
    {
        a.bind("h_rt_tcp_memzero");
        std::string loop = a.newLabel("mz_loop");
        std::string done = a.newLabel("mz_done");
        a.xor_(R8, R8);
        a.xor_(RAX, RAX);
        a.bind(loop);
        a.cmp(R8, RSI);
        a.jcc(GE, done);
        a.strb(RAX, Mem::indexed(RDI, R8, 1, 0));
        a.inc(R8);
        a.jmp(loop);
        a.bind(done);
        a.ret();
    }

    emitX64NetAddrHelpers(a, d);

    // h_rt_tcp_connect_candidates(RDI=ws, RSI=port) -> RAX=fd or -1, RDX=errno
    // Tries every candidate in order (IPv4 first, then IPv6) until connect()
    // succeeds; failed sockets are closed.  socket() errors are recorded only
    // when no earlier connect error exists.
    {
        a.bind("h_rt_tcp_connect_candidates");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 128);
        // slots: -8 ws, -16 port, -24 count, -32 i, -40 errno, -48 fd,
        // -56 candPtr, -64 addrlen, -72 family.  sockaddr at RBP-128.
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.mov(RAX, Mem::at(RDI, kNetOffCands));
        a.mov(M(-24), RAX);
        a.xor_(RAX, RAX);
        a.mov(M(-32), RAX);
        a.mov(M(-40), RAX);
        std::string iLoop = a.newLabel("cc_loop");
        std::string iNext = a.newLabel("cc_next");
        std::string allFailed = a.newLabel("cc_allfail");
        std::string success = a.newLabel("cc_success");
        std::string isV6 = a.newLabel("cc_isv6");
        std::string doSocket = a.newLabel("cc_socket");
        std::string socketFail = a.newLabel("cc_sockfail");
        std::string haveErr = a.newLabel("cc_haveerr");
        std::string ret = a.newLabel("cc_ret");
        a.bind(iLoop);
        a.mov(R8, M(-32));
        a.mov(R9, M(-24));
        a.cmp(R8, R9);
        a.jcc(GE, allFailed);
        a.mov(RAX, R8);
        a.imulImm(RAX, 24);
        a.mov(R10, M(-8));
        a.lea(R10, R10, kNetOffCands + 8);
        a.add(R10, RAX);
        a.mov(M(-56), R10);  // candPtr
        a.mov(R11, Mem::at(R10, 0));
        a.mov(M(-72), R11);  // family
        // zero sockaddr (32 bytes at RBP-128)
        a.xor_(RAX, RAX);
        a.mov(M(-128), RAX);
        a.mov(M(-120), RAX);
        a.mov(M(-112), RAX);
        a.mov(M(-104), RAX);
        a.cmpImm(R11, 4);
        a.jcc(NE, isV6);
        a.movImm(RAX, 2);
        a.strb(RAX, M(-128));
        a.movImm(RAX, 16);
        a.mov(M(-64), RAX);  // addrlen
        a.mov(RAX, M(-16));
        a.shrImm(RAX, 8);
        a.strb(RAX, M(-126));
        a.mov(RAX, M(-16));
        a.andImm(RAX, 255);
        a.strb(RAX, M(-125));
        for (int k = 0; k < 4; ++k) {
            a.mov(R8, M(-56));
            a.ldrb(RAX, Mem::at(R8, 8 + k));
            a.strb(RAX, M(-124 + k));
        }
        a.movImm(RAX, 2);
        a.mov(M(-72), RAX);
        a.jmp(doSocket);
        a.bind(isV6);
        a.movImm(RAX, 10);
        a.strb(RAX, M(-128));
        a.movImm(RAX, 28);
        a.mov(M(-64), RAX);
        a.mov(RAX, M(-16));
        a.shrImm(RAX, 8);
        a.strb(RAX, M(-126));
        a.mov(RAX, M(-16));
        a.andImm(RAX, 255);
        a.strb(RAX, M(-125));
        a.mov(R8, M(-56));
        a.mov(R11, Mem::at(R8, 8));
        a.mov(M(-120), R11);
        a.mov(R11, Mem::at(R8, 16));
        a.mov(M(-112), R11);
        a.movImm(RAX, 10);
        a.mov(M(-72), RAX);
        a.bind(doSocket);
        // socket(family, SOCK_STREAM=1, 0)
        a.mov(RDI, M(-72));
        a.movImm(RSI, 1);
        a.xor_(RDX, RDX);
        sys(kX64SysSocket);
        a.test(RAX, RAX);
        a.jcc(S, socketFail);
        a.mov(M(-48), RAX);  // fd
        // connect(fd, sockaddr, addrlen)
        a.mov(RDI, RAX);
        a.lea(RSI, RBP, -128);
        a.mov(RDX, M(-64));
        sys(kX64SysConnect);
        a.test(RAX, RAX);
        a.jcc(NS, success);
        a.neg(RAX);
        a.mov(M(-40), RAX);  // errno
        a.mov(RDI, M(-48));
        sys(kX64SysClose);
        a.jmp(iNext);
        a.bind(socketFail);
        a.neg(RAX);
        a.mov(R8, RAX);
        a.mov(R9, M(-40));
        a.test(R9, R9);
        a.jcc(NE, iNext);
        a.mov(M(-40), R8);
        a.bind(iNext);
        a.mov(R8, M(-32));
        a.inc(R8);
        a.mov(M(-32), R8);
        a.jmp(iLoop);
        a.bind(success);
        a.mov(RAX, M(-48));
        a.xor_(RDX, RDX);
        a.jmp(ret);
        a.bind(allFailed);
        a.mov(RDX, M(-40));
        a.test(RDX, RDX);
        a.jcc(NE, haveErr);
        a.movImm(RDX, 111);
        a.bind(haveErr);
        a.movImm(RAX, static_cast<uint64_t>(-1));
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_read_file(RDI=pathPtr, RSI=pathLen, RDX=destBuf, RCX=cap)
    //     -> RAX = bytes read, or -1 on any failure
    {
        a.bind("h_rt_tcp_read_file");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 560);
        // slots: -8 pathPtr, -16 pathLen, -24 dest, -32 cap, -40 fd,
        // -48 total.  Path buffer (512 bytes) at RBP-560.
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.mov(M(-24), RDX);
        a.mov(M(-32), RCX);
        std::string fail = a.newLabel("rf_fail");
        std::string copy = a.newLabel("rf_copy");
        std::string copyDone = a.newLabel("rf_copydone");
        std::string readLoop = a.newLabel("rf_readloop");
        std::string readDone = a.newLabel("rf_readdone");
        std::string readErr = a.newLabel("rf_readerr");
        std::string readAdvance = a.newLabel("rf_readadv");
        std::string ret = a.newLabel("rf_ret");
        a.cmpImm(RSI, 500);
        a.jcc(G, fail);
        a.xor_(R8, R8);
        a.bind(copy);
        a.mov(R9, M(-16));
        a.cmp(R8, R9);
        a.jcc(GE, copyDone);
        a.mov(R10, M(-8));
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        a.lea(R11, RBP, -560);
        a.add(R11, R8);
        a.strb(RAX, Mem::at(R11, 0));
        a.inc(R8);
        a.jmp(copy);
        a.bind(copyDone);
        a.lea(R11, RBP, -560);
        a.add(R11, R9);
        a.xor_(RAX, RAX);
        a.strb(RAX, Mem::at(R11, 0));
        // openat(AT_FDCWD, path, O_RDONLY, 0)
        a.movImm(RDI, kNetAtFdcwd);
        a.lea(RSI, RBP, -560);
        a.xor_(RDX, RDX);
        a.xor_(R10, R10);
        sys(kX64SysOpenat);
        a.test(RAX, RAX);
        a.jcc(S, fail);
        a.mov(M(-40), RAX);  // fd
        a.xor_(RAX, RAX);
        a.mov(M(-48), RAX);  // total
        a.bind(readLoop);
        a.mov(R8, M(-48));
        a.mov(R9, M(-32));
        a.cmp(R8, R9);
        a.jcc(GE, readDone);
        a.mov(RDI, M(-40));
        a.mov(RSI, M(-24));
        a.add(RSI, R8);
        a.mov(RDX, R9);
        a.sub(RDX, R8);
        sys(kX64SysRead);
        a.test(RAX, RAX);
        a.jcc(G, readAdvance);
        a.jcc(E, readDone);
        a.neg(RAX);
        a.cmpImm(RAX, 4);
        a.jcc(E, readLoop);
        a.jmp(readErr);
        a.bind(readAdvance);
        a.mov(R8, M(-48));
        a.add(R8, RAX);
        a.mov(M(-48), R8);
        a.jmp(readLoop);
        a.bind(readDone);
        a.mov(RDI, M(-40));
        sys(kX64SysClose);
        a.mov(RAX, M(-48));
        a.jmp(ret);
        a.bind(readErr);
        a.mov(RDI, M(-40));
        sys(kX64SysClose);
        a.bind(fail);
        a.movImm(RAX, static_cast<uint64_t>(-1));
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_getenv(RDI=namePtr, RSI=nameLen, RDX=dest, RCX=cap)
    //     -> RAX = value length (>=0), or -1 if unset / unreadable / too big
    // Reads /proc/self/environ (process environment snapshot).
    {
        a.bind("h_rt_tcp_getenv");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16464);
        // slots: -8 namePtr, -16 nameLen, -24 dest, -32 cap, -40 fileLen,
        // -48 entryStart, -56 scan, -64 segLen, -72 valueStart, -80 valueLen.
        // Environment buffer (16384 bytes) at RBP-16464.
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.mov(M(-24), RDX);
        a.mov(M(-32), RCX);
        std::string fail = a.newLabel("ge_fail");
        std::string ret = a.newLabel("ge_ret");
        std::string entryLoop = a.newLabel("ge_entryloop");
        std::string entryEnd = a.newLabel("ge_entryend");
        std::string findNul = a.newLabel("ge_findnul");
        std::string nextEntry = a.newLabel("ge_next");
        std::string cmpLoop = a.newLabel("ge_cmploop");
        std::string nameOk = a.newLabel("ge_nameok");
        std::string copyLoop = a.newLabel("ge_copyloop");
        std::string valueOk = a.newLabel("ge_valueok");
        hstr(RDI, sProcEnviron);
        a.movImm(RSI, 18);
        a.lea(RDX, RBP, -16464);
        a.movImm(RCX, 16384);
        a.call("h_rt_tcp_read_file");
        a.test(RAX, RAX);
        a.jcc(S, fail);
        a.mov(M(-40), RAX);
        a.xor_(RAX, RAX);
        a.mov(M(-48), RAX);
        a.bind(entryLoop);
        a.mov(R8, M(-48));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, fail);
        a.mov(R10, R8);  // scan
        a.bind(findNul);
        a.cmp(R10, R9);
        a.jcc(GE, entryEnd);
        a.lea(R11, RBP, -16464);
        a.add(R11, R10);
        a.ldrb(RAX, Mem::at(R11, 0));
        a.test(RAX, RAX);
        a.jcc(E, entryEnd);
        a.inc(R10);
        a.jmp(findNul);
        a.bind(entryEnd);
        a.mov(M(-56), R10);  // scan
        a.mov(R11, R10);
        a.sub(R11, R8);
        a.mov(M(-64), R11);  // segLen
        a.mov(RCX, M(-16));
        a.cmp(R11, RCX);
        a.jcc(LE, nextEntry);
        // envbuf[entryStart + nameLen] == '='
        a.lea(R11, RBP, -16464);
        a.add(R11, R8);
        a.add(R11, RCX);
        a.ldrb(RAX, Mem::at(R11, 0));
        a.cmpImm(RAX, 61);
        a.jcc(NE, nextEntry);
        a.xor_(R10, R10);
        a.bind(cmpLoop);
        a.cmp(R10, RCX);
        a.jcc(GE, nameOk);
        a.lea(R11, RBP, -16464);
        a.add(R11, R8);
        a.add(R11, R10);
        a.ldrb(RAX, Mem::at(R11, 0));
        a.mov(RDX, M(-8));
        a.add(RDX, R10);
        a.ldrb(RDX, Mem::at(RDX, 0));
        a.cmp(RAX, RDX);
        a.jcc(NE, nextEntry);
        a.inc(R10);
        a.jmp(cmpLoop);
        a.bind(nameOk);
        a.mov(R10, R8);
        a.add(R10, RCX);
        a.inc(R10);
        a.mov(M(-72), R10);  // valueStart
        a.mov(R11, M(-64));
        a.sub(R11, RCX);
        a.dec(R11);  // valueLen
        a.mov(RDX, M(-32));
        a.cmp(R11, RDX);
        a.jcc(G, fail);
        a.mov(M(-80), R11);
        a.xor_(R10, R10);
        a.bind(copyLoop);
        a.mov(R11, M(-80));
        a.cmp(R10, R11);
        a.jcc(GE, valueOk);
        a.mov(RDX, M(-72));
        a.add(RDX, R10);
        a.lea(RAX, RBP, -16464);
        a.add(RAX, RDX);
        a.ldrb(RAX, Mem::at(RAX, 0));
        a.mov(RDX, M(-24));
        a.add(RDX, R10);
        a.strb(RAX, Mem::at(RDX, 0));
        a.inc(R10);
        a.jmp(copyLoop);
        a.bind(valueOk);
        a.mov(RAX, M(-80));
        a.jmp(ret);
        a.bind(nextEntry);
        a.mov(R8, M(-56));
        a.inc(R8);
        a.mov(M(-48), R8);
        a.jmp(entryLoop);
        a.bind(fail);
        a.movImm(RAX, static_cast<uint64_t>(-1));
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_dns_config(RDI=ws): parse resolv.conf and H_DNS_PORT into ws.
    // Nameserver entries (up to 4) are stored as {family, 16-byte addr};
    // H_RESOLV_CONF is authoritative when set, otherwise a missing/empty
    // /etc/resolv.conf falls back to 127.0.0.1 and 8.8.8.8.
    {
        a.bind("h_rt_tcp_dns_config");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 2704);
        // slots: -8 ws, -16 envSet, -24 pathLen, -32 pathPtr, -40 fileLen,
        // -48 srvcnt, -56 pos, -64 kwStart, -72 kwLen, -80 tokenStart,
        // -88 tokenLen, -96 dnsPort, -104 srvPtr.
        // ENV path buffer (512) at RBP-616, resolv.conf (2048) at RBP-2664,
        // H_DNS_PORT value buffer (32) at RBP-2696.
        a.mov(M(-8), RDI);
        std::string useDefault = a.newLabel("dc_usedefault");
        std::string pathReady = a.newLabel("dc_pathready");
        std::string parseDone = a.newLabel("dc_parsedone");
        std::string lineLoop = a.newLabel("dc_lineloop");
        std::string skipChar = a.newLabel("dc_skipchar");
        std::string skipLine = a.newLabel("dc_skipline");
        std::string keyword = a.newLabel("dc_keyword");
        std::string kwLoop = a.newLabel("dc_kwloop");
        std::string kwEnd = a.newLabel("dc_kwend");
        std::string wsSkip = a.newLabel("dc_wsskip");
        std::string wsAdv = a.newLabel("dc_wsadv");
        std::string tokenStart = a.newLabel("dc_tokenstart");
        std::string tokLoop = a.newLabel("dc_tokloop");
        std::string tokEnd = a.newLabel("dc_tokend");
        std::string nextLine = a.newLabel("dc_nextline");
        std::string srvV4 = a.newLabel("dc_srvv4");
        std::string tryV6 = a.newLabel("dc_tryv6");
        std::string srvAdded = a.newLabel("dc_srvadded");
        std::string nlFound = a.newLabel("dc_nlfound");
        std::string haveServers = a.newLabel("dc_haveservers");
        std::string portLoop = a.newLabel("dc_portloop");
        std::string portOk = a.newLabel("dc_portok");
        std::string storePort = a.newLabel("dc_storeport");
        // H_RESOLV_CONF
        a.xor_(RAX, RAX);
        a.mov(M(-16), RAX);  // envSet = 0
        hstr(RDI, sEnvResolvConf);
        a.movImm(RSI, 13);
        a.lea(RDX, RBP, -616);
        a.movImm(RCX, 512);
        a.call("h_rt_tcp_getenv");
        a.test(RAX, RAX);
        a.jcc(LE, useDefault);
        a.movImm(R8, 1);
        a.mov(M(-16), R8);  // envSet = 1
        a.mov(M(-24), RAX); // pathLen
        a.lea(R8, RBP, -616);
        a.mov(M(-32), R8);  // pathPtr = ENV buffer
        a.jmp(pathReady);
        a.bind(useDefault);
        a.movImm(R8, 17);
        a.mov(M(-24), R8);
        hstr(R8, sResolvConf);
        a.mov(M(-32), R8);
        a.bind(pathReady);
        a.mov(RDI, M(-32));
        a.mov(RSI, M(-24));
        a.lea(RDX, RBP, -2664);
        a.movImm(RCX, 2048);
        a.call("h_rt_tcp_read_file");
        a.mov(M(-40), RAX);  // fileLen
        a.xor_(R8, R8);
        a.mov(M(-48), R8);   // srvcnt = 0
        a.mov(M(-56), R8);   // pos = 0
        a.test(RAX, RAX);
        a.jcc(S, parseDone);
        a.bind(lineLoop);
        a.mov(R8, M(-56));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, parseDone);
        a.lea(R10, RBP, -2664);
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        a.cmpImm(RAX, 32);
        a.jcc(E, skipChar);
        a.cmpImm(RAX, 9);
        a.jcc(E, skipChar);
        a.cmpImm(RAX, 13);
        a.jcc(E, skipChar);
        a.cmpImm(RAX, 10);
        a.jcc(E, skipChar);
        a.cmpImm(RAX, 35);
        a.jcc(E, skipLine);
        a.cmpImm(RAX, 59);
        a.jcc(E, skipLine);
        a.jmp(keyword);
        a.bind(skipChar);
        a.inc(R8);
        a.mov(M(-56), R8);
        a.jmp(lineLoop);
        a.bind(skipLine);
        a.inc(R8);
        a.mov(M(-56), R8);
        a.cmp(R8, R9);
        a.jcc(GE, lineLoop);
        a.lea(R10, RBP, -2664);
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        a.cmpImm(RAX, 10);
        a.jcc(NE, skipLine);
        a.inc(R8);
        a.mov(M(-56), R8);
        a.jmp(lineLoop);
        a.bind(keyword);
        a.mov(R8, M(-56));
        a.mov(M(-64), R8);  // kwStart
        a.bind(kwLoop);
        a.mov(R8, M(-56));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, kwEnd);
        a.lea(R10, RBP, -2664);
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        a.cmpImm(RAX, 32);
        a.jcc(E, kwEnd);
        a.cmpImm(RAX, 9);
        a.jcc(E, kwEnd);
        a.cmpImm(RAX, 10);
        a.jcc(E, kwEnd);
        a.cmpImm(RAX, 13);
        a.jcc(E, kwEnd);
        a.inc(R8);
        a.mov(M(-56), R8);
        a.jmp(kwLoop);
        a.bind(kwEnd);
        a.mov(R8, M(-56));
        a.mov(R9, M(-64));
        a.sub(R8, R9);
        a.mov(M(-72), R8);  // kwLen
        a.bind(wsSkip);
        a.mov(R8, M(-56));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, tokenStart);
        a.lea(R10, RBP, -2664);
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        a.cmpImm(RAX, 32);
        a.jcc(E, wsAdv);
        a.cmpImm(RAX, 9);
        a.jcc(E, wsAdv);
        a.jmp(tokenStart);
        a.bind(wsAdv);
        a.inc(R8);
        a.mov(M(-56), R8);
        a.jmp(wsSkip);
        a.bind(tokenStart);
        a.mov(R8, M(-56));
        a.mov(M(-80), R8);  // tokenStart
        a.bind(tokLoop);
        a.mov(R8, M(-56));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, tokEnd);
        a.lea(R10, RBP, -2664);
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        a.cmpImm(RAX, 32);
        a.jcc(E, tokEnd);
        a.cmpImm(RAX, 9);
        a.jcc(E, tokEnd);
        a.cmpImm(RAX, 10);
        a.jcc(E, tokEnd);
        a.cmpImm(RAX, 13);
        a.jcc(E, tokEnd);
        a.cmpImm(RAX, 35);
        a.jcc(E, tokEnd);
        a.cmpImm(RAX, 59);
        a.jcc(E, tokEnd);
        a.inc(R8);
        a.mov(M(-56), R8);
        a.jmp(tokLoop);
        a.bind(tokEnd);
        a.mov(R8, M(-56));
        a.mov(R9, M(-80));
        a.sub(R8, R9);
        a.mov(M(-88), R8);  // tokenLen
        a.mov(R8, M(-72));
        a.cmpImm(R8, 10);
        a.jcc(NE, nextLine);
        a.mov(R8, M(-88));
        a.test(R8, R8);
        a.jcc(LE, nextLine);
        a.mov(R8, M(-48));
        a.cmpImm(R8, 4);
        a.jcc(GE, nextLine);
        a.lea(RDI, RBP, -2664);
        a.mov(RAX, M(-64));
        a.add(RDI, RAX);
        hstr(RSI, sKeywordNameserver);
        a.movImm(RDX, 10);
        a.call("h_rt_tcp_memeq");
        a.test(RAX, RAX);
        a.jcc(E, nextLine);
        a.mov(RAX, M(-48));
        a.imulImm(RAX, 24);
        a.mov(R8, M(-8));
        a.addImm(R8, kNetOffServers);
        a.add(R8, RAX);
        a.mov(M(-104), R8);  // srvPtr
        a.xor_(RAX, RAX);
        a.mov(Mem::at(R8, 8), RAX);
        a.mov(Mem::at(R8, 16), RAX);
        a.lea(RDI, RBP, -2664);
        a.mov(RAX, M(-80));
        a.add(RDI, RAX);
        a.mov(RSI, M(-88));
        a.mov(RDX, M(-104));
        a.addImm(RDX, 8);
        a.call("h_rt_tcp_parse_ipv4");
        a.test(RAX, RAX);
        a.jcc(NE, srvV4);
        a.lea(RDI, RBP, -2664);
        a.mov(RAX, M(-80));
        a.add(RDI, RAX);
        a.mov(RSI, M(-88));
        a.ldrb(RAX, Mem::at(RDI, 0));
        a.cmpImm(RAX, 91);
        a.jcc(NE, tryV6);
        a.mov(R9, RDI);
        a.add(R9, RSI);
        a.dec(R9);
        a.ldrb(RAX, Mem::at(R9, 0));
        a.cmpImm(RAX, 93);
        a.jcc(NE, nextLine);
        a.inc(RDI);
        a.subImm(RSI, 2);
        a.bind(tryV6);
        a.mov(RDX, M(-104));
        a.addImm(RDX, 8);
        a.call("h_rt_tcp_parse_ipv6");
        a.test(RAX, RAX);
        a.jcc(E, nextLine);
        a.mov(R8, M(-104));
        a.movImm(RAX, 6);
        a.mov(Mem::at(R8, 0), RAX);
        a.jmp(srvAdded);
        a.bind(srvV4);
        a.mov(R8, M(-104));
        a.movImm(RAX, 4);
        a.mov(Mem::at(R8, 0), RAX);
        a.bind(srvAdded);
        a.mov(R8, M(-48));
        a.inc(R8);
        a.mov(M(-48), R8);
        a.bind(nextLine);
        a.mov(R8, M(-56));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, lineLoop);
        a.lea(R10, RBP, -2664);
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        a.cmpImm(RAX, 10);
        a.jcc(E, nlFound);
        a.inc(R8);
        a.mov(M(-56), R8);
        a.jmp(nextLine);
        a.bind(nlFound);
        a.inc(R8);
        a.mov(M(-56), R8);
        a.jmp(lineLoop);
        a.bind(parseDone);
        a.mov(R8, M(-48));
        a.test(R8, R8);
        a.jcc(NE, haveServers);
        a.mov(R8, M(-16));
        a.test(R8, R8);
        a.jcc(NE, haveServers);
        // Fallback 1: 127.0.0.1
        a.mov(R8, M(-8));
        a.movImm(R9, 4);
        a.mov(Mem::at(R8, kNetOffServers), R9);
        a.xor_(R9, R9);
        a.mov(Mem::at(R8, kNetOffServers + 8), R9);
        a.mov(Mem::at(R8, kNetOffServers + 16), R9);
        a.movImm(R9, 127);
        a.strb(R9, Mem::at(R8, kNetOffServers + 8));
        a.movImm(R9, 1);
        a.strb(R9, Mem::at(R8, kNetOffServers + 11));
        // Fallback 2: 8.8.8.8
        a.movImm(R9, 4);
        a.mov(Mem::at(R8, kNetOffServers + 24), R9);
        a.xor_(R9, R9);
        a.mov(Mem::at(R8, kNetOffServers + 32), R9);
        a.mov(Mem::at(R8, kNetOffServers + 40), R9);
        a.movImm(R9, 8);
        a.strb(R9, Mem::at(R8, kNetOffServers + 32));
        a.strb(R9, Mem::at(R8, kNetOffServers + 33));
        a.strb(R9, Mem::at(R8, kNetOffServers + 34));
        a.strb(R9, Mem::at(R8, kNetOffServers + 35));
        a.movImm(R9, 2);
        a.mov(M(-48), R9);
        a.bind(haveServers);
        a.mov(R8, M(-8));
        a.mov(R9, M(-48));
        a.mov(Mem::at(R8, kNetOffSrvCnt), R9);
        // H_DNS_PORT (default 53)
        a.movImm(RAX, 53);
        a.mov(M(-96), RAX);
        hstr(RDI, sEnvDnsPort);
        a.movImm(RSI, 10);
        a.lea(RDX, RBP, -2696);
        a.movImm(RCX, 32);
        a.call("h_rt_tcp_getenv");
        a.test(RAX, RAX);
        a.jcc(LE, storePort);
        a.mov(R10, RAX);  // len
        a.xor_(R8, R8);   // idx
        a.xor_(R9, R9);   // acc
        a.bind(portLoop);
        a.cmp(R8, R10);
        a.jcc(GE, portOk);
        a.lea(R11, RBP, -2696);
        a.add(R11, R8);
        a.ldrb(RAX, Mem::at(R11, 0));
        a.cmpImm(RAX, 48);
        a.jcc(L, storePort);
        a.cmpImm(RAX, 57);
        a.jcc(G, storePort);
        a.subImm(RAX, 48);
        a.imulImm(R9, 10);
        a.add(R9, RAX);
        a.cmpImm(R9, 65535);
        a.jcc(G, storePort);
        a.inc(R8);
        a.jmp(portLoop);
        a.bind(portOk);
        a.mov(M(-96), R9);
        a.bind(storePort);
        a.mov(R8, M(-8));
        a.mov(R9, M(-96));
        a.mov(Mem::at(R8, kNetOffDnsPort), R9);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_hosts_lookup(RDI=ws): scan /etc/hosts for the normalized ws
    // host (kind 4) and append matching A/AAAA entries to the candidate list
    // in file order, ASCII case-insensitively.
    {
        a.bind("h_rt_tcp_hosts_lookup");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16480);
        // slots: -8 ws, -16 hostPtr, -24 hostLen, -32 pos, -40 fileLen,
        // -48 addrStart, -56 addrLen, -64 family, -72 nameStart, -80 nameLen.
        // hosts buffer (16384) at RBP-16464; temp address (16) at RBP-16480.
        a.mov(M(-8), RDI);
        a.mov(RAX, RDI);
        a.addImm(RAX, kNetOffHost);
        a.mov(M(-16), RAX);
        a.mov(RDX, Mem::at(RDI, kNetOffHostLen));
        a.mov(M(-24), RDX);
        std::string hlDone = a.newLabel("hl_done");
        std::string lineLoop = a.newLabel("hl_lineloop");
        std::string skipWs = a.newLabel("hl_skipws");
        std::string skipEol = a.newLabel("hl_skipeol");
        std::string skipComment = a.newLabel("hl_skipcomment");
        std::string skipCommentNl = a.newLabel("hl_skipcommentnl");
        std::string addrToken = a.newLabel("hl_addrtoken");
        std::string addrScan = a.newLabel("hl_addrscan");
        std::string addrEnd = a.newLabel("hl_addrend");
        std::string addrV4 = a.newLabel("hl_addrv4");
        std::string namesCheck = a.newLabel("hl_namescheck");
        std::string namesLoop = a.newLabel("hl_namesloop");
        std::string nameWs = a.newLabel("hl_namews");
        std::string nameCheck = a.newLabel("hl_namecheck");
        std::string nameScan = a.newLabel("hl_namescan");
        std::string nameEnd = a.newLabel("hl_nameend");
        hstr(RDI, sEtcHosts);
        a.movImm(RSI, 10);
        a.lea(RDX, RBP, -16464);
        a.movImm(RCX, 16384);
        a.call("h_rt_tcp_read_file");
        a.test(RAX, RAX);
        a.jcc(S, hlDone);
        a.mov(M(-40), RAX);
        a.xor_(RAX, RAX);
        a.mov(M(-32), RAX);
        a.bind(lineLoop);
        a.mov(R8, M(-32));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, hlDone);
        a.lea(R10, RBP, -16464);
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        a.cmpImm(RAX, 32);
        a.jcc(E, skipWs);
        a.cmpImm(RAX, 9);
        a.jcc(E, skipWs);
        a.cmpImm(RAX, 13);
        a.jcc(E, skipWs);
        a.cmpImm(RAX, 10);
        a.jcc(E, skipEol);
        a.cmpImm(RAX, 35);
        a.jcc(E, skipComment);
        a.jmp(addrToken);
        a.bind(skipWs);
        a.inc(R8);
        a.mov(M(-32), R8);
        a.jmp(lineLoop);
        a.bind(skipEol);
        a.inc(R8);
        a.mov(M(-32), R8);
        a.jmp(lineLoop);
        a.bind(skipComment);
        a.mov(R8, M(-32));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, hlDone);
        a.lea(R10, RBP, -16464);
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        a.cmpImm(RAX, 10);
        a.jcc(E, skipCommentNl);
        a.inc(R8);
        a.mov(M(-32), R8);
        a.jmp(skipComment);
        a.bind(skipCommentNl);
        a.inc(R8);
        a.mov(M(-32), R8);
        a.jmp(lineLoop);
        a.bind(addrToken);
        a.mov(R8, M(-32));
        a.mov(M(-48), R8);  // addrStart
        a.bind(addrScan);
        a.mov(R8, M(-32));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, addrEnd);
        a.lea(R10, RBP, -16464);
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        a.cmpImm(RAX, 32);
        a.jcc(E, addrEnd);
        a.cmpImm(RAX, 9);
        a.jcc(E, addrEnd);
        a.cmpImm(RAX, 13);
        a.jcc(E, addrEnd);
        a.cmpImm(RAX, 10);
        a.jcc(E, addrEnd);
        a.cmpImm(RAX, 35);
        a.jcc(E, addrEnd);
        a.inc(R8);
        a.mov(M(-32), R8);
        a.jmp(addrScan);
        a.bind(addrEnd);
        a.mov(R8, M(-32));
        a.mov(R9, M(-48));
        a.sub(R8, R9);
        a.mov(M(-56), R8);  // addrLen
        a.xor_(RAX, RAX);
        a.mov(M(-16480), RAX);
        a.mov(M(-16472), RAX);
        a.mov(M(-64), RAX);  // family = 0
        a.lea(RDI, RBP, -16464);
        a.mov(RAX, M(-48));
        a.add(RDI, RAX);
        a.mov(RSI, M(-56));
        a.lea(RDX, RBP, -16480);
        a.call("h_rt_tcp_parse_ipv4");
        a.test(RAX, RAX);
        a.jcc(NE, addrV4);
        a.lea(RDI, RBP, -16464);
        a.mov(RAX, M(-48));
        a.add(RDI, RAX);
        a.mov(RSI, M(-56));
        a.lea(RDX, RBP, -16480);
        a.call("h_rt_tcp_parse_ipv6");
        a.test(RAX, RAX);
        a.jcc(E, namesCheck);
        a.movImm(RAX, 6);
        a.mov(M(-64), RAX);
        a.jmp(namesCheck);
        a.bind(addrV4);
        a.movImm(RAX, 4);
        a.mov(M(-64), RAX);
        a.bind(namesCheck);
        a.bind(namesLoop);
        a.mov(R8, M(-32));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, hlDone);
        a.lea(R10, RBP, -16464);
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        a.cmpImm(RAX, 32);
        a.jcc(E, nameWs);
        a.cmpImm(RAX, 9);
        a.jcc(E, nameWs);
        a.cmpImm(RAX, 13);
        a.jcc(E, nameWs);
        a.jmp(nameCheck);
        a.bind(nameWs);
        a.inc(R8);
        a.mov(M(-32), R8);
        a.jmp(namesLoop);
        a.bind(nameCheck);
        a.cmpImm(RAX, 10);
        a.jcc(E, skipEol);
        a.cmpImm(RAX, 35);
        a.jcc(E, skipComment);
        a.mov(R8, M(-32));
        a.mov(M(-72), R8);  // nameStart
        a.bind(nameScan);
        a.mov(R8, M(-32));
        a.mov(R9, M(-40));
        a.cmp(R8, R9);
        a.jcc(GE, nameEnd);
        a.lea(R10, RBP, -16464);
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        a.cmpImm(RAX, 32);
        a.jcc(E, nameEnd);
        a.cmpImm(RAX, 9);
        a.jcc(E, nameEnd);
        a.cmpImm(RAX, 13);
        a.jcc(E, nameEnd);
        a.cmpImm(RAX, 10);
        a.jcc(E, nameEnd);
        a.cmpImm(RAX, 35);
        a.jcc(E, nameEnd);
        a.inc(R8);
        a.mov(M(-32), R8);
        a.jmp(nameScan);
        a.bind(nameEnd);
        a.mov(R8, M(-32));
        a.mov(R9, M(-72));
        a.sub(R8, R9);
        a.mov(M(-80), R8);  // nameLen
        a.mov(RAX, M(-64));
        a.test(RAX, RAX);
        a.jcc(E, namesLoop);
        a.mov(RAX, M(-80));
        a.mov(RCX, M(-24));
        a.cmp(RAX, RCX);
        a.jcc(NE, namesLoop);
        a.lea(RDI, RBP, -16464);
        a.mov(RAX, M(-72));
        a.add(RDI, RAX);
        a.mov(RSI, M(-16));
        a.mov(RDX, M(-80));
        a.call("h_rt_tcp_memeq_ci");
        a.test(RAX, RAX);
        a.jcc(E, namesLoop);
        a.mov(RDI, M(-8));
        a.mov(RSI, M(-64));
        a.lea(RDX, RBP, -16480);
        a.call("h_rt_tcp_add_cand");
        a.jmp(namesLoop);
        a.bind(hlDone);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_dns_build_query(RDI=qbuf, RSI=hostPtr, RDX=hostLen,
    //     RCX=qtype, R8=qid) -> RAX = query length, or -1 on error
    // Recursive (RD=1) single-question query for a normalized lowercase host.
    {
        a.bind("h_rt_tcp_dns_build_query");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        // slots: -8 qbuf, -16 hostPtr, -24 hostLen, -32 qtype, -40 qid.
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.mov(M(-24), RDX);
        a.mov(M(-32), RCX);
        a.mov(M(-40), R8);
        std::string qLoop = a.newLabel("bq_loop");
        std::string lblScan = a.newLabel("bq_lblscan");
        std::string lblEnd = a.newLabel("bq_lblend");
        std::string cpLoop = a.newLabel("bq_cploop");
        std::string cpDone = a.newLabel("bq_cpdone");
        std::string moreLabels = a.newLabel("bq_more");
        std::string labelsDone = a.newLabel("bq_done");
        std::string qFail = a.newLabel("bq_fail");
        std::string qRet = a.newLabel("bq_ret");
        // header: ID, flags RD=1, QDCOUNT=1, AN/NS/AR=0
        a.mov(RDI, M(-8));
        a.mov(RAX, M(-40));  // qid
        a.mov(RCX, RAX);
        a.shrImm(RCX, 8);
        a.strb(RCX, Mem::at(RDI, 0));
        a.strb(RAX, Mem::at(RDI, 1));
        a.movImm(RAX, 1);
        a.strb(RAX, Mem::at(RDI, 2));
        a.xor_(RAX, RAX);
        a.strb(RAX, Mem::at(RDI, 3));
        a.mov(Mem::at(RDI, 4), RAX);
        a.movImm(RAX, 1);
        a.strb(RAX, Mem::at(RDI, 5));
        a.movImm(R8, 12);  // off
        a.xor_(R9, R9);    // labelStart
        a.bind(qLoop);
        a.mov(R10, R9);  // scan
        a.bind(lblScan);
        a.mov(RDX, M(-24));
        a.cmp(R10, RDX);
        a.jcc(GE, lblEnd);
        a.mov(RSI, M(-16));
        a.ldrb(RAX, Mem::indexed(RSI, R10, 1, 0));
        a.cmpImm(RAX, 46);
        a.jcc(E, lblEnd);
        a.inc(R10);
        a.jmp(lblScan);
        a.bind(lblEnd);
        a.mov(R11, R10);
        a.sub(R11, R9);  // labelLen
        a.test(R11, R11);
        a.jcc(E, qFail);
        a.cmpImm(R11, 63);
        a.jcc(G, qFail);
        // (off - 12) + labelLen + 2 > 255 -> fail
        a.mov(RAX, R8);
        a.subImm(RAX, 12);
        a.add(RAX, R11);
        a.addImm(RAX, 2);
        a.cmpImm(RAX, 255);
        a.jcc(G, qFail);
        a.mov(RDI, M(-8));
        a.mov(RCX, R8);
        a.add(RCX, RDI);
        a.strb(R11, Mem::at(RCX, 0));
        a.inc(R8);
        a.xor_(RCX, RCX);
        a.bind(cpLoop);
        a.cmp(RCX, R11);
        a.jcc(GE, cpDone);
        a.mov(RSI, M(-16));
        a.mov(RAX, R9);
        a.add(RAX, RCX);
        a.ldrb(RAX, Mem::indexed(RSI, RAX, 1, 0));
        a.mov(RDI, M(-8));
        a.mov(RDX, R8);
        a.add(RDX, RDI);
        a.strb(RAX, Mem::at(RDX, 0));
        a.inc(R8);
        a.inc(RCX);
        a.jmp(cpLoop);
        a.bind(cpDone);
        a.mov(RSI, M(-24));
        a.cmp(R10, RSI);
        a.jcc(NE, moreLabels);
        a.jmp(labelsDone);
        a.bind(moreLabels);
        a.mov(R9, R10);
        a.inc(R9);
        a.cmp(R9, RSI);
        a.jcc(GE, qFail);
        a.jmp(qLoop);
        a.bind(labelsDone);
        a.mov(RDI, M(-8));
        a.mov(RCX, R8);
        a.add(RCX, RDI);
        a.xor_(RAX, RAX);
        a.strb(RAX, Mem::at(RCX, 0));
        a.inc(R8);
        a.mov(RDI, M(-8));
        a.mov(RCX, R8);
        a.add(RCX, RDI);
        a.mov(RAX, M(-32));  // qtype
        a.mov(RDX, RAX);
        a.shrImm(RDX, 8);
        a.strb(RDX, Mem::at(RCX, 0));
        a.strb(RAX, Mem::at(RCX, 1));
        a.xor_(RAX, RAX);
        a.strb(RAX, Mem::at(RCX, 2));
        a.movImm(RAX, 1);
        a.strb(RAX, Mem::at(RCX, 3));
        a.addImm(R8, 4);
        a.cmpImm(R8, 512);
        a.jcc(G, qFail);
        a.mov(RAX, R8);
        a.jmp(qRet);
        a.bind(qFail);
        a.movImm(RAX, static_cast<uint64_t>(-1));
        a.bind(qRet);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_dns_name(RDI=msg, RSI=msgLen, RDX=off, RCX=out, R8=cap)
    //     -> RAX = offset just past the name (or -1), RDX = lowercase dotted
    //        name length (or -1).  Compression pointers: 16 jumps, 255 bytes.
    {
        a.bind("h_rt_tcp_dns_name");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 80);
        // slots: -8 msg, -16 msgLen, -24 off, -32 out, -40 cap, -48 outLen,
        // -56 jumps, -64 total, -72 nextOff, -80 haveNext.
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.mov(M(-24), RDX);
        a.mov(M(-32), RCX);
        a.mov(M(-40), R8);
        a.xor_(RAX, RAX);
        a.mov(M(-48), RAX);
        a.mov(M(-56), RAX);
        a.mov(M(-64), RAX);
        a.mov(M(-72), RAX);
        a.mov(M(-80), RAX);
        std::string nameLoop = a.newLabel("dn_loop");
        std::string nameZero = a.newLabel("dn_zero");
        std::string isPtr = a.newLabel("dn_ptr");
        std::string ptrNext = a.newLabel("dn_ptrnext");
        std::string noSep = a.newLabel("dn_nosep");
        std::string labLoop = a.newLabel("dn_labloop");
        std::string labNoUp = a.newLabel("dn_labnoup");
        std::string labDone = a.newLabel("dn_labdone");
        std::string zeroHaveNext = a.newLabel("dn_zerohavenext");
        std::string nameFail = a.newLabel("dn_fail");
        std::string nameRet = a.newLabel("dn_ret");
        a.bind(nameLoop);
        a.mov(R8, M(-24));   // off
        a.mov(R9, M(-16));   // msgLen
        a.cmp(R8, R9);
        a.jcc(GE, nameFail);
        a.mov(R10, M(-8));   // msg
        a.ldrb(RAX, Mem::indexed(R10, R8, 1, 0));
        a.test(RAX, RAX);
        a.jcc(E, nameZero);
        a.mov(RCX, RAX);
        a.andImm(RCX, 0xC0);
        a.cmpImm(RCX, 0xC0);
        a.jcc(E, isPtr);
        a.test(RCX, RCX);
        a.jcc(NE, nameFail);
        a.cmpImm(RAX, 63);
        a.jcc(G, nameFail);
        a.mov(RDX, R8);
        a.add(RDX, RAX);
        a.inc(RDX);
        a.cmp(RDX, R9);
        a.jcc(G, nameFail);
        a.mov(RDX, M(-64));
        a.add(RDX, RAX);
        a.inc(RDX);
        a.cmpImm(RDX, 255);
        a.jcc(G, nameFail);
        a.mov(M(-64), RDX);
        a.mov(RDX, M(-48));  // outLen
        a.test(RDX, RDX);
        a.jcc(E, noSep);
        a.mov(RCX, RDX);
        a.inc(RCX);
        a.mov(RSI, M(-40));
        a.cmp(RCX, RSI);
        a.jcc(G, nameFail);
        a.mov(R11, M(-32));
        a.add(R11, RDX);
        a.movImm(RCX, 46);
        a.strb(RCX, Mem::at(R11, 0));
        a.inc(RDX);
        a.mov(M(-48), RDX);
        a.bind(noSep);
        a.mov(RDX, M(-48));
        a.add(RDX, RAX);
        a.mov(RSI, M(-40));
        a.cmp(RDX, RSI);
        a.jcc(G, nameFail);
        a.xor_(R11, R11);
        a.bind(labLoop);
        a.cmp(R11, RAX);
        a.jcc(GE, labDone);
        a.mov(RCX, R8);
        a.add(RCX, R11);
        a.inc(RCX);
        a.add(RCX, R10);
        a.ldrb(RCX, Mem::at(RCX, 0));
        a.cmpImm(RCX, 65);
        a.jcc(L, labNoUp);
        a.cmpImm(RCX, 90);
        a.jcc(G, labNoUp);
        a.addImm(RCX, 32);
        a.bind(labNoUp);
        a.mov(RDX, M(-48));
        a.add(RDX, R11);
        a.mov(RSI, M(-32));
        a.add(RSI, RDX);
        a.strb(RCX, Mem::at(RSI, 0));
        a.inc(R11);
        a.jmp(labLoop);
        a.bind(labDone);
        a.mov(RDX, M(-48));
        a.add(RDX, RAX);
        a.mov(M(-48), RDX);
        a.mov(RDX, R8);
        a.add(RDX, RAX);
        a.inc(RDX);
        a.mov(M(-24), RDX);
        a.mov(RCX, M(-80));
        a.test(RCX, RCX);
        a.jcc(NE, nameLoop);
        a.mov(M(-72), RDX);
        a.jmp(nameLoop);
        a.bind(isPtr);
        a.mov(RDX, R8);
        a.inc(RDX);
        a.cmp(RDX, R9);
        a.jcc(GE, nameFail);
        a.mov(RCX, M(-80));
        a.test(RCX, RCX);
        a.jcc(NE, ptrNext);
        a.mov(RDX, R8);
        a.addImm(RDX, 2);
        a.mov(M(-72), RDX);
        a.movImm(RCX, 1);
        a.mov(M(-80), RCX);
        a.bind(ptrNext);
        a.mov(RCX, M(-56));
        a.inc(RCX);
        a.cmpImm(RCX, 16);
        a.jcc(G, nameFail);
        a.mov(M(-56), RCX);
        a.mov(RCX, RAX);
        a.andImm(RCX, 0x3F);
        a.shlImm(RCX, 8);
        a.mov(RDX, R8);
        a.inc(RDX);
        a.ldrb(RDX, Mem::indexed(R10, RDX, 1, 0));
        a.or_(RCX, RDX);
        a.cmp(RCX, R9);
        a.jcc(GE, nameFail);
        a.mov(M(-24), RCX);
        a.jmp(nameLoop);
        a.bind(nameZero);
        a.mov(RCX, M(-80));
        a.test(RCX, RCX);
        a.jcc(NE, zeroHaveNext);
        a.mov(RDX, R8);
        a.inc(RDX);
        a.mov(M(-72), RDX);
        a.bind(zeroHaveNext);
        a.mov(RAX, M(-72));
        a.mov(RDX, M(-48));
        a.jmp(nameRet);
        a.bind(nameFail);
        a.movImm(RAX, static_cast<uint64_t>(-1));
        a.movImm(RDX, static_cast<uint64_t>(-1));
        a.bind(nameRet);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_dns_exchange_tcp(RDI=ws, RSI=serverIdx, RDX=queryLen)
    //     -> RAX = response length, or -1.  DNS-over-TCP fallback (2-byte
    // length framing, SO_RCVTIMEO 1 s, response clamped to 4096 bytes).
    {
        a.bind("h_rt_tcp_dns_exchange_tcp");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 672);
        // slots: -8 ws, -16 idx, -24 qlen, -32 srvPtr, -40 addrlen,
        // -48 family, -56 port, -64 fd, -72 sendTotal, -80 pos, -88 respLen.
        // sndbuf (528) at RBP-608; sockaddr (32) at RBP-640;
        // timeval (16) at RBP-656; 2-byte length header at RBP-664.
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.mov(M(-24), RDX);
        std::string tcpV6 = a.newLabel("dt_tcpv6");
        std::string tcpSocket = a.newLabel("dt_socket");
        std::string tcpConnected = a.newLabel("dt_connected");
        std::string sendLoop = a.newLabel("dt_sendloop");
        std::string sendAdvance = a.newLabel("dt_sendadv");
        std::string sendDone = a.newLabel("dt_senddone");
        std::string readHdr = a.newLabel("dt_readhdr");
        std::string hdrAdv = a.newLabel("dt_hdradv");
        std::string hdrDone = a.newLabel("dt_hdrdone");
        std::string bodyLoop = a.newLabel("dt_bodyloop");
        std::string bodyAdv = a.newLabel("dt_bodyadv");
        std::string bodyDone = a.newLabel("dt_bodydone");
        std::string tcpCloseFail = a.newLabel("dt_closefail");
        std::string tcpFail = a.newLabel("dt_fail");
        std::string tcpRet = a.newLabel("dt_ret");
        a.mov(RAX, M(-16));
        a.imulImm(RAX, 24);
        a.mov(R8, M(-8));
        a.addImm(R8, kNetOffServers);
        a.add(R8, RAX);
        a.mov(M(-32), R8);  // srvPtr
        a.mov(RCX, Mem::at(R8, 0));
        a.mov(M(-48), RCX);  // family
        a.mov(RDX, M(-8));
        a.mov(RDX, Mem::at(RDX, kNetOffDnsPort));
        a.mov(M(-56), RDX);  // port
        a.xor_(RAX, RAX);
        a.mov(M(-640), RAX);
        a.mov(M(-632), RAX);
        a.mov(M(-624), RAX);
        a.mov(M(-616), RAX);
        a.cmpImm(RCX, 4);
        a.jcc(NE, tcpV6);
        a.movImm(RAX, 2);
        a.strb(RAX, M(-640));
        a.movImm(RAX, 16);
        a.mov(M(-40), RAX);
        a.mov(RAX, M(-56));
        a.shrImm(RAX, 8);
        a.strb(RAX, M(-638));
        a.mov(RAX, M(-56));
        a.andImm(RAX, 255);
        a.strb(RAX, M(-637));
        for (int k = 0; k < 4; ++k) {
            a.mov(R8, M(-32));
            a.ldrb(RAX, Mem::at(R8, 8 + k));
            a.strb(RAX, M(-636 + k));
        }
        a.movImm(RAX, 2);
        a.mov(M(-48), RAX);
        a.jmp(tcpSocket);
        a.bind(tcpV6);
        a.movImm(RAX, 10);
        a.strb(RAX, M(-640));
        a.movImm(RAX, 28);
        a.mov(M(-40), RAX);
        a.mov(RAX, M(-56));
        a.shrImm(RAX, 8);
        a.strb(RAX, M(-638));
        a.mov(RAX, M(-56));
        a.andImm(RAX, 255);
        a.strb(RAX, M(-637));
        a.mov(R8, M(-32));
        a.mov(RCX, Mem::at(R8, 8));
        a.mov(M(-632), RCX);
        a.mov(RCX, Mem::at(R8, 16));
        a.mov(M(-624), RCX);
        a.movImm(RAX, 10);
        a.mov(M(-48), RAX);
        a.bind(tcpSocket);
        // socket(family, SOCK_STREAM=1, 0)
        a.mov(RDI, M(-48));
        a.movImm(RSI, 1);
        a.xor_(RDX, RDX);
        sys(kX64SysSocket);
        a.test(RAX, RAX);
        a.jcc(S, tcpFail);
        a.mov(M(-64), RAX);  // fd
        // SO_RCVTIMEO = 1 s
        a.movImm(RAX, 1);
        a.mov(M(-656), RAX);
        a.xor_(RAX, RAX);
        a.mov(M(-648), RAX);
        a.mov(RDI, M(-64));
        a.movImm(RSI, 1);
        a.movImm(RDX, 20);
        a.lea(R10, RBP, -656);
        a.movImm(R8, 16);
        sys(kX64SysSetsockopt);
        // connect(fd, sockaddr, addrlen)
        a.mov(RDI, M(-64));
        a.lea(RSI, RBP, -640);
        a.mov(RDX, M(-40));
        sys(kX64SysConnect);
        a.test(RAX, RAX);
        a.jcc(NS, tcpConnected);
        a.mov(RDI, M(-64));
        sys(kX64SysClose);
        a.jmp(tcpFail);
        a.bind(tcpConnected);
        // [u16 qlen][query] into sndbuf
        a.mov(RAX, M(-24));
        a.mov(RCX, RAX);
        a.shrImm(RCX, 8);
        a.strb(RCX, M(-608));
        a.strb(RAX, M(-607));
        a.lea(RDI, RBP, -606);
        a.mov(RSI, M(-8));
        a.addImm(RSI, kNetOffQuery);
        a.mov(RDX, M(-24));
        a.call("h_rt_tcp_memcpy");
        a.mov(RAX, M(-24));
        a.addImm(RAX, 2);
        a.mov(M(-72), RAX);  // sendTotal
        a.xor_(RAX, RAX);
        a.mov(M(-80), RAX);  // pos
        a.bind(sendLoop);
        a.mov(R8, M(-80));
        a.mov(R9, M(-72));
        a.cmp(R8, R9);
        a.jcc(GE, sendDone);
        a.mov(RDI, M(-64));
        a.lea(RSI, RBP, -608);
        a.add(RSI, R8);
        a.mov(RDX, R9);
        a.sub(RDX, R8);
        a.movImm(R10, kNetMsgNoSignal);
        a.xor_(R8, R8);
        a.xor_(R9, R9);
        sys(kX64SysSendto);
        a.test(RAX, RAX);
        a.jcc(G, sendAdvance);
        a.jcc(E, tcpCloseFail);
        a.neg(RAX);
        a.cmpImm(RAX, 4);
        a.jcc(E, sendLoop);
        a.jmp(tcpCloseFail);
        a.bind(sendAdvance);
        a.mov(R8, M(-80));
        a.add(R8, RAX);
        a.mov(M(-80), R8);
        a.jmp(sendLoop);
        a.bind(sendDone);
        a.xor_(RAX, RAX);
        a.mov(M(-80), RAX);  // pos
        a.bind(readHdr);
        a.mov(R8, M(-80));
        a.cmpImm(R8, 2);
        a.jcc(GE, hdrDone);
        a.mov(RDI, M(-64));
        a.lea(RSI, RBP, -664);
        a.add(RSI, R8);
        a.movImm(RDX, 2);
        a.sub(RDX, R8);
        a.xor_(R10, R10);
        a.xor_(R8, R8);
        a.xor_(R9, R9);
        sys(kX64SysRecvfrom);
        a.test(RAX, RAX);
        a.jcc(G, hdrAdv);
        a.jcc(E, tcpCloseFail);
        a.neg(RAX);
        a.cmpImm(RAX, 4);
        a.jcc(E, readHdr);
        a.jmp(tcpCloseFail);
        a.bind(hdrAdv);
        a.mov(R8, M(-80));
        a.add(R8, RAX);
        a.mov(M(-80), R8);
        a.jmp(readHdr);
        a.bind(hdrDone);
        a.ldrb(RAX, M(-664));
        a.shlImm(RAX, 8);
        a.ldrb(RCX, M(-663));
        a.or_(RAX, RCX);
        a.mov(M(-88), RAX);  // respLen
        a.test(RAX, RAX);
        a.jcc(E, tcpCloseFail);
        a.cmpImm(RAX, 4096);
        a.jcc(G, tcpCloseFail);
        a.xor_(RAX, RAX);
        a.mov(M(-80), RAX);  // pos
        a.bind(bodyLoop);
        a.mov(R8, M(-80));
        a.mov(R9, M(-88));
        a.cmp(R8, R9);
        a.jcc(GE, bodyDone);
        a.mov(RDI, M(-64));
        a.mov(RSI, M(-8));
        a.addImm(RSI, kNetOffResp);
        a.add(RSI, R8);
        a.mov(RDX, R9);
        a.sub(RDX, R8);
        a.xor_(R10, R10);
        a.xor_(R8, R8);
        a.xor_(R9, R9);
        sys(kX64SysRecvfrom);
        a.test(RAX, RAX);
        a.jcc(G, bodyAdv);
        a.jcc(E, tcpCloseFail);
        a.neg(RAX);
        a.cmpImm(RAX, 4);
        a.jcc(E, bodyLoop);
        a.jmp(tcpCloseFail);
        a.bind(bodyAdv);
        a.mov(R8, M(-80));
        a.add(R8, RAX);
        a.mov(M(-80), R8);
        a.jmp(bodyLoop);
        a.bind(bodyDone);
        a.mov(RDI, M(-64));
        sys(kX64SysClose);
        a.mov(RAX, M(-88));
        a.jmp(tcpRet);
        a.bind(tcpCloseFail);
        a.mov(RDI, M(-64));
        sys(kX64SysClose);
        a.bind(tcpFail);
        a.movImm(RAX, static_cast<uint64_t>(-1));
        a.bind(tcpRet);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_random_id() -> RAX = 16-bit DNS transaction ID (never 0)
    // getrandom(2 bytes) with a clock_gettime/pid fallback.
    {
        a.bind("h_rt_tcp_random_id");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        std::string fallback = a.newLabel("ri_fallback");
        std::string done = a.newLabel("ri_done");
        std::string ret = a.newLabel("ri_ret");
        a.lea(RDI, RBP, -16);
        a.movImm(RSI, 2);
        a.xor_(RDX, RDX);
        sys(kX64SysGetrandom);
        a.cmpImm(RAX, 2);
        a.jcc(NE, fallback);
        a.ldrb(RAX, M(-16));
        a.shlImm(RAX, 8);
        a.ldrb(RCX, M(-15));
        a.or_(RAX, RCX);
        a.jmp(done);
        a.bind(fallback);
        a.movImm(RDI, 1);
        a.lea(RSI, RBP, -16);
        sys(kX64SysClockGettime);
        sys(kX64SysGetpid);
        a.mov(RCX, RAX);
        a.shlImm(RCX, 16);
        a.mov(RDX, M(-8));
        a.xor_(RDX, RCX);
        a.lea(RAX, RBP, -16);
        a.xor_(RDX, RAX);
        a.andImm(RDX, 0xFFFF);
        a.mov(RAX, RDX);
        a.bind(done);
        a.test(RAX, RAX);
        a.jcc(NE, ret);
        a.movImm(RAX, 1);
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_dns_exchange(RDI=ws, RSI=serverIdx, RDX=queryLen)
    //     -> RAX = response length (>=0), or -1 on failure.
    // Connected UDP socket, 1 s ppoll wait, 2 send attempts, drops replies
    // shorter than 12 bytes or with a mismatched ID, TCP fallback on TC.
    {
        a.bind("h_rt_tcp_dns_exchange");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 160);
        // slots: -8 ws, -16 idx, -24 qlen, -32 srvPtr, -40 addrlen,
        // -48 family, -56 port, -64 fd, -72 attempt, -80 recvCount,
        // -88 recvLen.  sockaddr at RBP-152; pollfd at RBP-120;
        // timespec at RBP-112.
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.mov(M(-24), RDX);
        std::string exV6 = a.newLabel("dx_v6");
        std::string exSocket = a.newLabel("dx_socket");
        std::string exStart = a.newLabel("dx_start");
        std::string exAttempt = a.newLabel("dx_attempt");
        std::string exSent = a.newLabel("dx_sent");
        std::string exRecvLoop = a.newLabel("dx_recvloop");
        std::string exPollReady = a.newLabel("dx_pollready");
        std::string exRecvErr = a.newLabel("dx_recverr");
        std::string exMoreRecv = a.newLabel("dx_morerecv");
        std::string exTruncated = a.newLabel("dx_truncated");
        std::string exNextAttempt = a.newLabel("dx_nextattempt");
        std::string exCloseFail = a.newLabel("dx_closefail");
        std::string exFail = a.newLabel("dx_fail");
        std::string exRet = a.newLabel("dx_ret");
        a.mov(RAX, M(-16));
        a.imulImm(RAX, 24);
        a.mov(R8, M(-8));
        a.addImm(R8, kNetOffServers);
        a.add(R8, RAX);
        a.mov(M(-32), R8);  // srvPtr
        a.mov(RCX, Mem::at(R8, 0));
        a.mov(M(-48), RCX);  // family
        a.mov(RDX, M(-8));
        a.mov(RDX, Mem::at(RDX, kNetOffDnsPort));
        a.mov(M(-56), RDX);  // port
        a.xor_(RAX, RAX);
        a.mov(M(-152), RAX);
        a.mov(M(-144), RAX);
        a.mov(M(-136), RAX);
        a.mov(M(-128), RAX);
        a.cmpImm(RCX, 4);
        a.jcc(NE, exV6);
        a.movImm(RAX, 2);
        a.strb(RAX, M(-152));
        a.movImm(RAX, 16);
        a.mov(M(-40), RAX);
        a.mov(RAX, M(-56));
        a.shrImm(RAX, 8);
        a.strb(RAX, M(-150));
        a.mov(RAX, M(-56));
        a.andImm(RAX, 255);
        a.strb(RAX, M(-149));
        for (int k = 0; k < 4; ++k) {
            a.mov(R8, M(-32));
            a.ldrb(RAX, Mem::at(R8, 8 + k));
            a.strb(RAX, M(-148 + k));
        }
        a.movImm(RAX, 2);
        a.mov(M(-48), RAX);
        a.jmp(exSocket);
        a.bind(exV6);
        a.movImm(RAX, 10);
        a.strb(RAX, M(-152));
        a.movImm(RAX, 28);
        a.mov(M(-40), RAX);
        a.mov(RAX, M(-56));
        a.shrImm(RAX, 8);
        a.strb(RAX, M(-150));
        a.mov(RAX, M(-56));
        a.andImm(RAX, 255);
        a.strb(RAX, M(-149));
        a.mov(R8, M(-32));
        a.mov(RCX, Mem::at(R8, 8));
        a.mov(M(-144), RCX);
        a.mov(RCX, Mem::at(R8, 16));
        a.mov(M(-136), RCX);
        a.movImm(RAX, 10);
        a.mov(M(-48), RAX);
        a.bind(exSocket);
        // socket(family, SOCK_DGRAM=2, 0)
        a.mov(RDI, M(-48));
        a.movImm(RSI, 2);
        a.xor_(RDX, RDX);
        sys(kX64SysSocket);
        a.test(RAX, RAX);
        a.jcc(S, exFail);
        a.mov(M(-64), RAX);  // fd
        // connect(fd, sockaddr, addrlen)
        a.mov(RDI, RAX);
        a.lea(RSI, RBP, -152);
        a.mov(RDX, M(-40));
        sys(kX64SysConnect);
        a.test(RAX, RAX);
        a.jcc(NS, exStart);
        a.mov(RDI, M(-64));
        sys(kX64SysClose);
        a.jmp(exFail);
        a.bind(exStart);
        a.xor_(RAX, RAX);
        a.mov(M(-72), RAX);  // attempt = 0
        a.bind(exAttempt);
        // sendto(fd, ws+kOffQuery, qlen, 0, NULL, NULL)
        a.mov(RDI, M(-64));
        a.mov(RSI, M(-8));
        a.addImm(RSI, kNetOffQuery);
        a.mov(RDX, M(-24));
        a.xor_(R10, R10);
        a.xor_(R8, R8);
        a.xor_(R9, R9);
        sys(kX64SysSendto);
        a.test(RAX, RAX);
        a.jcc(NS, exSent);
        a.neg(RAX);
        a.cmpImm(RAX, 4);
        a.jcc(E, exAttempt);
        a.jmp(exNextAttempt);
        a.bind(exSent);
        a.xor_(RAX, RAX);
        a.mov(M(-80), RAX);  // recvCount = 0
        a.bind(exRecvLoop);
        // pollfd: fd, POLLIN(1)
        a.mov(RAX, M(-64));
        a.movImm(RCX, 0x100000000ULL);
        a.or_(RAX, RCX);
        a.mov(M(-120), RAX);
        // timespec: 1 s
        a.movImm(RAX, 1);
        a.mov(M(-112), RAX);
        a.xor_(RAX, RAX);
        a.mov(M(-104), RAX);
        a.lea(RDI, RBP, -120);
        a.movImm(RSI, 1);
        a.lea(RDX, RBP, -112);
        a.xor_(R10, R10);
        sys(kX64SysPpoll);
        a.test(RAX, RAX);
        a.jcc(G, exPollReady);
        a.jcc(E, exNextAttempt);
        a.neg(RAX);
        a.cmpImm(RAX, 4);
        a.jcc(E, exRecvLoop);
        a.jmp(exNextAttempt);
        a.bind(exPollReady);
        // recvfrom(fd, ws+kOffResp, 4096, 0, NULL, NULL)
        a.mov(RDI, M(-64));
        a.mov(RSI, M(-8));
        a.addImm(RSI, kNetOffResp);
        a.movImm(RDX, 4096);
        a.xor_(R10, R10);
        a.xor_(R8, R8);
        a.xor_(R9, R9);
        sys(kX64SysRecvfrom);
        a.test(RAX, RAX);
        a.jcc(S, exRecvErr);
        a.mov(M(-88), RAX);  // recvLen
        a.cmpImm(RAX, 12);
        a.jcc(L, exMoreRecv);
        a.mov(R8, M(-8));
        a.ldrb(RAX, Mem::at(R8, kNetOffQuery));
        a.ldrb(RCX, Mem::at(R8, kNetOffResp));
        a.cmp(RAX, RCX);
        a.jcc(NE, exMoreRecv);
        a.ldrb(RAX, Mem::at(R8, kNetOffQuery + 1));
        a.ldrb(RCX, Mem::at(R8, kNetOffResp + 1));
        a.cmp(RAX, RCX);
        a.jcc(NE, exMoreRecv);
        a.ldrb(RAX, Mem::at(R8, kNetOffResp + 2));
        a.andImm(RAX, 2);
        a.test(RAX, RAX);
        a.jcc(NE, exTruncated);
        // success
        a.mov(RDI, M(-64));
        sys(kX64SysClose);
        a.mov(RAX, M(-88));
        a.jmp(exRet);
        a.bind(exRecvErr);
        a.neg(RAX);
        a.cmpImm(RAX, 4);
        a.jcc(E, exRecvLoop);
        a.jmp(exNextAttempt);
        a.bind(exMoreRecv);
        a.mov(R8, M(-80));
        a.inc(R8);
        a.mov(M(-80), R8);
        a.cmpImm(R8, 4);
        a.jcc(L, exRecvLoop);
        a.jmp(exNextAttempt);
        a.bind(exTruncated);
        a.mov(RDI, M(-64));
        sys(kX64SysClose);
        a.mov(RDI, M(-8));
        a.mov(RSI, M(-16));
        a.mov(RDX, M(-24));
        a.call("h_rt_tcp_dns_exchange_tcp");
        a.jmp(exRet);
        a.bind(exNextAttempt);
        a.mov(R8, M(-72));
        a.inc(R8);
        a.mov(M(-72), R8);
        a.cmpImm(R8, static_cast<int32_t>(kNetDnsAttempts));
        a.jcc(L, exAttempt);
        a.jmp(exCloseFail);
        a.bind(exCloseFail);
        a.mov(RDI, M(-64));
        sys(kX64SysClose);
        a.bind(exFail);
        a.movImm(RAX, static_cast<uint64_t>(-1));
        a.bind(exRet);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_dns_parse(RDI=ws, RSI=msgLen, RDX=qtype, RCX=qid)
    //     -> RAX >= 0: number of addresses appended; -1 malformed/bad ID,
    //        -2 NXDOMAIN, -4 other RCODE.
    {
        a.bind("h_rt_tcp_dns_parse");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 160);
        // slots: -8 ws, -16 msgLen, -24 qtype, -32 qid, -40 respPtr,
        // -48 count, -56 ansOff, -64 recIdx, -72 nextOff, -80 nameLen,
        // -88 ANCOUNT, -96 chainCount, -104 followed, -112 rdataOff,
        // -120 rdlength, -128 curNameLen, -136 cnameLen, -144 qdIndex,
        // -152 qdCount.
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.mov(M(-24), RDX);
        a.mov(M(-32), RCX);
        a.mov(RAX, RDI);
        a.addImm(RAX, kNetOffResp);
        a.mov(M(-40), RAX);
        a.xor_(RAX, RAX);
        a.mov(M(-48), RAX);
        std::string qdLoop = a.newLabel("dp_qdloop");
        std::string qdDone = a.newLabel("dp_qddone");
        std::string chainLoop = a.newLabel("dp_chainloop");
        std::string recLoop = a.newLabel("dp_recloop");
        std::string chainScanDone = a.newLabel("dp_chainscandone");
        std::string notCname = a.newLabel("dp_notcname");
        std::string checkAAAA = a.newLabel("dp_checkaaaa");
        std::string recNext = a.newLabel("dp_recnext");
        std::string dpDone = a.newLabel("dp_done");
        std::string dpZero = a.newLabel("dp_zero");
        std::string dpNx = a.newLabel("dp_nx");
        std::string dpOther = a.newLabel("dp_other");
        std::string dpBad = a.newLabel("dp_bad");
        std::string dpRet = a.newLabel("dp_ret");
        a.mov(R9, M(-16));
        a.cmpImm(R9, 12);
        a.jcc(L, dpBad);
        a.mov(R11, M(-40));
        // ID
        a.ldrb(RAX, Mem::at(R11, 0));
        a.shlImm(RAX, 8);
        a.ldrb(RCX, Mem::at(R11, 1));
        a.or_(RAX, RCX);
        a.mov(RDX, M(-32));
        a.cmp(RAX, RDX);
        a.jcc(NE, dpBad);
        // flags: QR=1, opcode=0, TC=0
        a.ldrb(R8, Mem::at(R11, 2));
        a.mov(RAX, R8);
        a.andImm(RAX, 0x80);
        a.test(RAX, RAX);
        a.jcc(E, dpBad);
        a.mov(RAX, R8);
        a.andImm(RAX, 0x78);
        a.test(RAX, RAX);
        a.jcc(NE, dpBad);
        a.mov(RAX, R8);
        a.andImm(RAX, 0x02);
        a.test(RAX, RAX);
        a.jcc(NE, dpBad);
        // RCODE
        a.ldrb(R9, Mem::at(R11, 3));
        a.mov(RAX, R9);
        a.andImm(RAX, 0x0F);
        a.cmpImm(RAX, 3);
        a.jcc(E, dpNx);
        a.test(RAX, RAX);
        a.jcc(NE, dpOther);
        // QDCOUNT <= 8
        a.ldrb(RAX, Mem::at(R11, 4));
        a.shlImm(RAX, 8);
        a.ldrb(RCX, Mem::at(R11, 5));
        a.or_(RAX, RCX);
        a.cmpImm(RAX, 8);
        a.jcc(G, dpBad);
        a.mov(M(-152), RAX);
        a.movImm(RAX, 12);
        a.mov(M(-56), RAX);  // ansOff = 12
        a.xor_(RAX, RAX);
        a.mov(M(-144), RAX);  // qdIndex = 0
        a.bind(qdLoop);
        a.mov(R8, M(-144));
        a.mov(R9, M(-152));
        a.cmp(R8, R9);
        a.jcc(GE, qdDone);
        a.mov(RDI, M(-40));
        a.mov(RSI, M(-16));
        a.mov(RDX, M(-56));
        a.mov(RCX, M(-8));
        a.addImm(RCX, kNetOffScratch);
        a.movImm(R8, 256);
        a.call("h_rt_tcp_dns_name");
        a.cmpImm(RAX, 0);
        a.jcc(L, dpBad);
        a.addImm(RAX, 4);
        a.mov(M(-56), RAX);
        a.mov(R9, M(-16));
        a.cmp(RAX, R9);
        a.jcc(G, dpBad);
        a.mov(R8, M(-144));
        a.inc(R8);
        a.mov(M(-144), R8);
        a.jmp(qdLoop);
        a.bind(qdDone);
        // ANCOUNT <= 64
        a.mov(R11, M(-40));
        a.ldrb(RAX, Mem::at(R11, 6));
        a.shlImm(RAX, 8);
        a.ldrb(RCX, Mem::at(R11, 7));
        a.or_(RAX, RCX);
        a.cmpImm(RAX, 64);
        a.jcc(G, dpBad);
        a.mov(M(-88), RAX);
        a.test(RAX, RAX);
        a.jcc(E, dpZero);
        a.mov(RCX, M(-8));
        a.mov(RDX, Mem::at(RCX, kNetOffHostLen));
        a.mov(M(-128), RDX);  // curNameLen
        a.mov(RDI, RCX);
        a.addImm(RDI, kNetOffCurName);
        a.mov(RSI, RCX);
        a.addImm(RSI, kNetOffHost);
        a.call("h_rt_tcp_memcpy");
        a.xor_(RAX, RAX);
        a.mov(M(-96), RAX);  // chainCount = 0
        a.bind(chainLoop);
        a.xor_(RAX, RAX);
        a.mov(M(-104), RAX);  // followed = 0
        a.xor_(RAX, RAX);
        a.mov(M(-64), RAX);  // recIdx = 0
        a.bind(recLoop);
        a.mov(R8, M(-64));
        a.mov(R9, M(-88));
        a.cmp(R8, R9);
        a.jcc(GE, chainScanDone);
        a.mov(RDI, M(-40));
        a.mov(RSI, M(-16));
        a.mov(RDX, M(-56));
        a.mov(RCX, M(-8));
        a.addImm(RCX, kNetOffScratch);
        a.movImm(R8, 256);
        a.call("h_rt_tcp_dns_name");
        a.cmpImm(RAX, 0);
        a.jcc(L, dpBad);
        a.mov(M(-72), RAX);  // nextOff
        a.mov(M(-80), RDX);  // nameLen
        a.mov(R9, RAX);
        a.addImm(R9, 10);
        a.mov(R10, M(-16));
        a.cmp(R9, R10);
        a.jcc(G, dpBad);
        a.mov(R11, M(-40));
        a.add(R11, RAX);  // record header pointer
        // class
        a.ldrb(R8, Mem::at(R11, 2));
        a.shlImm(R8, 8);
        a.ldrb(RCX, Mem::at(R11, 3));
        a.or_(R8, RCX);
        // rdlength
        a.ldrb(R9, Mem::at(R11, 8));
        a.shlImm(R9, 8);
        a.ldrb(RCX, Mem::at(R11, 9));
        a.or_(R9, RCX);
        a.mov(M(-120), R9);
        a.mov(RAX, M(-72));
        a.addImm(RAX, 10);
        a.mov(M(-112), RAX);  // rdataOff
        a.mov(RCX, RAX);
        a.add(RCX, R9);
        a.mov(RSI, M(-16));
        a.cmp(RCX, RSI);
        a.jcc(G, dpBad);
        a.cmpImm(R8, 1);
        a.jcc(NE, recNext);
        // owner name: nameLen == curNameLen and case-insensitive equal
        a.mov(R8, M(-80));
        a.mov(R9, M(-128));
        a.cmp(R8, R9);
        a.jcc(NE, recNext);
        a.mov(RDI, M(-8));
        a.addImm(RDI, kNetOffScratch);
        a.mov(RSI, M(-8));
        a.addImm(RSI, kNetOffCurName);
        a.mov(RDX, R8);
        a.call("h_rt_tcp_memeq");
        a.test(RAX, RAX);
        a.jcc(E, recNext);
        // reload record type
        a.mov(R11, M(-40));
        a.mov(RAX, M(-72));
        a.add(R11, RAX);
        a.ldrb(R8, Mem::at(R11, 0));
        a.shlImm(R8, 8);
        a.ldrb(RAX, Mem::at(R11, 1));
        a.or_(R8, RAX);
        a.cmpImm(R8, 5);
        a.jcc(NE, notCname);
        // CNAME: decode RDATA name and follow
        a.mov(RDI, M(-40));
        a.mov(RSI, M(-16));
        a.mov(RDX, M(-112));
        a.mov(RCX, M(-8));
        a.addImm(RCX, kNetOffCname);
        a.movImm(R8, 256);
        a.call("h_rt_tcp_dns_name");
        a.cmpImm(RAX, 0);
        a.jcc(L, dpBad);
        a.mov(R9, RDX);  // cnameLen
        a.test(R9, R9);
        a.jcc(E, dpBad);
        a.cmpImm(R9, 253);
        a.jcc(G, dpBad);
        a.mov(M(-136), R9);
        a.mov(RDI, M(-8));
        a.addImm(RDI, kNetOffCurName);
        a.mov(RSI, M(-8));
        a.addImm(RSI, kNetOffCname);
        a.mov(RDX, R9);
        a.call("h_rt_tcp_memcpy");
        a.mov(R9, M(-136));
        a.mov(M(-128), R9);  // curNameLen
        a.movImm(RAX, 1);
        a.mov(M(-104), RAX);  // followed = 1
        a.jmp(chainScanDone);
        a.bind(notCname);
        a.mov(R9, M(-24));
        a.cmp(R8, R9);
        a.jcc(NE, recNext);
        a.cmpImm(R8, 1);
        a.jcc(NE, checkAAAA);
        a.mov(R9, M(-120));
        a.cmpImm(R9, 4);
        a.jcc(NE, recNext);
        a.mov(RDI, M(-8));
        a.movImm(RSI, 4);
        a.mov(RDX, M(-40));
        a.mov(R10, M(-112));
        a.add(RDX, R10);
        a.call("h_rt_tcp_add_cand");
        a.mov(R8, M(-48));
        a.inc(R8);
        a.mov(M(-48), R8);
        a.jmp(recNext);
        a.bind(checkAAAA);
        a.cmpImm(R8, 28);
        a.jcc(NE, recNext);
        a.mov(R9, M(-120));
        a.cmpImm(R9, 16);
        a.jcc(NE, recNext);
        a.mov(RDI, M(-8));
        a.movImm(RSI, 6);
        a.mov(RDX, M(-40));
        a.mov(R10, M(-112));
        a.add(RDX, R10);
        a.call("h_rt_tcp_add_cand");
        a.mov(R8, M(-48));
        a.inc(R8);
        a.mov(M(-48), R8);
        a.bind(recNext);
        a.mov(RAX, M(-112));
        a.mov(RCX, M(-120));
        a.add(RAX, RCX);
        a.mov(M(-56), RAX);  // ansOff = rdataOff + rdlength
        a.mov(R8, M(-64));
        a.inc(R8);
        a.mov(M(-64), R8);
        a.jmp(recLoop);
        a.bind(chainScanDone);
        a.mov(R8, M(-104));
        a.test(R8, R8);
        a.jcc(E, dpDone);
        a.mov(R8, M(-96));
        a.inc(R8);
        a.mov(M(-96), R8);
        a.cmpImm(R8, static_cast<int32_t>(kNetMaxCnameChain));
        a.jcc(L, chainLoop);
        a.jmp(dpBad);
        a.bind(dpDone);
        a.mov(RAX, M(-48));
        a.jmp(dpRet);
        a.bind(dpZero);
        a.xor_(RAX, RAX);
        a.jmp(dpRet);
        a.bind(dpNx);
        a.movImm(RAX, static_cast<uint64_t>(-2));
        a.jmp(dpRet);
        a.bind(dpOther);
        a.movImm(RAX, static_cast<uint64_t>(-4));
        a.jmp(dpRet);
        a.bind(dpBad);
        a.movImm(RAX, static_cast<uint64_t>(-1));
        a.bind(dpRet);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_dns_resolve(RDI=ws): resolve ws host (kind 4) via DNS, A then
    // AAAA; NXDOMAIN on A stops; if no server answered A at all, skip AAAA.
    {
        a.bind("h_rt_tcp_dns_resolve");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        // slots: -8 ws, -16 qid, -24 qtype, -32 srvIdx, -40 anyAnswer,
        // -48 qlen, -56 stop.
        a.mov(M(-8), RDI);
        std::string typeLoop = a.newLabel("dr_typeloop");
        std::string serverLoop = a.newLabel("dr_serverloop");
        std::string nextServer = a.newLabel("dr_nextserver");
        std::string gotNx = a.newLabel("dr_gotnx");
        std::string parseGood = a.newLabel("dr_parsegood");
        std::string serversDone = a.newLabel("dr_serversdone");
        std::string resolveDone = a.newLabel("dr_done");
        a.call("h_rt_tcp_random_id");
        a.mov(M(-16), RAX);
        a.movImm(RAX, 1);
        a.mov(M(-24), RAX);  // qtype = A
        a.bind(typeLoop);
        a.xor_(RAX, RAX);
        a.mov(M(-56), RAX);  // stop = 0
        a.mov(M(-40), RAX);  // anyAnswer = 0
        a.mov(M(-32), RAX);  // srvIdx = 0
        a.mov(RDI, M(-8));
        a.addImm(RDI, kNetOffQuery);
        a.mov(RSI, M(-8));
        a.addImm(RSI, kNetOffHost);
        a.mov(RDX, M(-8));
        a.mov(RDX, Mem::at(RDX, kNetOffHostLen));
        a.mov(RCX, M(-24));
        a.mov(R8, M(-16));
        a.call("h_rt_tcp_dns_build_query");
        a.cmpImm(RAX, 0);
        a.jcc(L, resolveDone);
        a.mov(M(-48), RAX);  // qlen
        a.bind(serverLoop);
        a.mov(R8, M(-32));
        a.mov(R9, M(-8));
        a.mov(R9, Mem::at(R9, kNetOffSrvCnt));
        a.cmp(R8, R9);
        a.jcc(GE, serversDone);
        a.mov(RDI, M(-8));
        a.mov(RSI, R8);
        a.mov(RDX, M(-48));
        a.call("h_rt_tcp_dns_exchange");
        a.cmpImm(RAX, 0);
        a.jcc(L, nextServer);
        a.mov(RSI, RAX);
        a.mov(RDI, M(-8));
        a.mov(RDX, M(-24));
        a.mov(RCX, M(-16));
        a.call("h_rt_tcp_dns_parse");
        a.cmpImm(RAX, 0);
        a.jcc(GE, parseGood);
        a.mov(RCX, RAX);
        a.movImm(RDX, static_cast<uint64_t>(-2));
        a.cmp(RCX, RDX);
        a.jcc(E, gotNx);
        a.jmp(nextServer);
        a.bind(gotNx);
        a.movImm(RAX, 1);
        a.mov(M(-40), RAX);  // anyAnswer = 1
        a.mov(M(-56), RAX);  // stop = 1
        a.jmp(serversDone);
        a.bind(parseGood);
        a.movImm(RAX, 1);
        a.mov(M(-40), RAX);
        a.jmp(serversDone);
        a.bind(nextServer);
        a.mov(R8, M(-32));
        a.inc(R8);
        a.mov(M(-32), R8);
        a.jmp(serverLoop);
        a.bind(serversDone);
        a.mov(R8, M(-56));
        a.test(R8, R8);
        a.jcc(NE, resolveDone);
        a.mov(R8, M(-24));
        a.cmpImm(R8, 1);
        a.jcc(NE, resolveDone);
        a.mov(R8, M(-40));
        a.test(R8, R8);
        a.jcc(E, resolveDone);
        a.movImm(R8, 28);
        a.mov(M(-24), R8);
        a.jmp(typeLoop);
        a.bind(resolveDone);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // =======================================================================
    // Public builtins (same names/semantics/error texts as ARM64)
    // =======================================================================

    // h_rt_tcp_listen(RDI=port Int) -> RAX = Result<Int, String>
    // Port range 0..65535; socket(AF_INET, SOCK_STREAM); SO_REUSEADDR;
    // bind 0.0.0.0:port; listen(fd, 128).
    {
        a.bind("h_rt_tcp_listen");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        // slots: -8 port, -16 fd; sockaddr_in at RBP-32; one at RBP-40.
        a.mov(M(-8), RDI);
        std::string invalid = a.newLabel("tl_invalid");
        std::string socketFail = a.newLabel("tl_socketfail");
        std::string bindFail = a.newLabel("tl_bindfail");
        std::string listenFail = a.newLabel("tl_listenfail");
        std::string ret = a.newLabel("tl_ret");
        a.test(RDI, RDI);
        a.jcc(S, invalid);
        a.cmpImm(RDI, 65535);
        a.jcc(G, invalid);
        // socket(AF_INET=2, SOCK_STREAM=1, 0)
        a.movImm(RDI, 2);
        a.movImm(RSI, 1);
        a.xor_(RDX, RDX);
        sys(kX64SysSocket);
        a.test(RAX, RAX);
        a.jcc(S, socketFail);
        a.mov(M(-16), RAX);  // fd
        // one = 1; setsockopt(fd, SOL_SOCKET=1, SO_REUSEADDR=2, &one, 4)
        a.movImm(RAX, 1);
        a.mov(M(-40), RAX);
        a.mov(RDI, M(-16));
        a.movImm(RSI, 1);
        a.movImm(RDX, 2);
        a.lea(R10, RBP, -40);
        a.movImm(R8, 4);
        sys(kX64SysSetsockopt);
        // sockaddr_in: 0.0.0.0:port
        a.xor_(RAX, RAX);
        a.mov(M(-32), RAX);
        a.mov(M(-24), RAX);
        a.movImm(RAX, 2);
        a.strb(RAX, M(-32));
        a.mov(RAX, M(-8));
        a.shrImm(RAX, 8);
        a.strb(RAX, M(-30));
        a.mov(RAX, M(-8));
        a.andImm(RAX, 255);
        a.strb(RAX, M(-29));
        // bind(fd, &addr, 16)
        a.mov(RDI, M(-16));
        a.lea(RSI, RBP, -32);
        a.movImm(RDX, 16);
        sys(kX64SysBind);
        a.test(RAX, RAX);
        a.jcc(S, bindFail);
        // listen(fd, 128)
        a.mov(RDI, M(-16));
        a.movImm(RSI, 128);
        sys(kX64SysListen);
        a.test(RAX, RAX);
        a.jcc(S, listenFail);
        // Ok(fd)
        a.mov(RSI, M(-16));
        a.xor_(RDI, RDI);
        a.call("h_rt_tcp_make_block");
        a.jmp(ret);
        a.bind(invalid);
        hstr(RDI, sInvalidPort);
        a.call("h_rt_tcp_make_err1");
        a.jmp(ret);
        a.bind(socketFail);
        a.mov(RSI, RAX);
        hstr(RDI, sSocketPrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(ret);
        a.bind(bindFail);
        a.mov(M(-8), RAX);  // negative errno
        a.mov(RDI, M(-16));
        sys(kX64SysClose);
        a.mov(RSI, M(-8));
        hstr(RDI, sBindPrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(ret);
        a.bind(listenFail);
        a.mov(M(-8), RAX);
        a.mov(RDI, M(-16));
        sys(kX64SysClose);
        a.mov(RSI, M(-8));
        hstr(RDI, sListenPrefix);
        a.call("h_rt_tcp_make_errno");
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_accept(RDI=listener Int) -> RAX = Result<Int, String>
    {
        a.bind("h_rt_tcp_accept");
        a.push(RBP);
        a.mov(RBP, RSP);
        std::string fail = a.newLabel("ta_fail");
        std::string ret = a.newLabel("ta_ret");
        a.xor_(RSI, RSI);
        a.xor_(RDX, RDX);
        sys(kX64SysAccept);
        a.test(RAX, RAX);
        a.jcc(S, fail);
        a.mov(RSI, RAX);
        a.xor_(RDI, RDI);
        a.call("h_rt_tcp_make_block");
        a.jmp(ret);
        a.bind(fail);
        a.mov(RSI, RAX);
        hstr(RDI, sAcceptPrefix);
        a.call("h_rt_tcp_make_errno");
        a.bind(ret);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_read(RDI=fd Int, RSI=maxBytes Int) -> RAX = Result<String, String>
    // maxBytes <= 0 -> 4096; clamp to 1 MiB; one recvfrom (EINTR retried).
    // n == 0 (EOF) -> Ok(""); n > 0 -> Ok(copy of n bytes); error -> Err.
    {
        a.bind("h_rt_tcp_read");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        // slots: -8 fd, -16 maxBytes, -24 buf, -32 n.
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        std::string positive = a.newLabel("tr_positive");
        std::string doRead = a.newLabel("tr_doread");
        std::string loop = a.newLabel("tr_loop");
        std::string recvOk = a.newLabel("tr_recvok");
        std::string recvZero = a.newLabel("tr_recvzero");
        std::string recvFail = a.newLabel("tr_recvfail");
        std::string ret = a.newLabel("tr_ret");
        a.cmpImm(RSI, 0);
        a.jcc(G, positive);
        a.movImm(RAX, 4096);
        a.mov(M(-16), RAX);
        a.bind(positive);
        a.mov(RAX, M(-16));
        a.cmpImm(RAX, static_cast<int32_t>(kNetMaxRead));
        a.jcc(LE, doRead);
        a.movImm(RAX, kNetMaxRead);
        a.mov(M(-16), RAX);
        a.bind(doRead);
        a.mov(RDI, M(-16));
        a.call("h_rt_alloc");
        a.mov(M(-24), RAX);  // receive buffer
        a.bind(loop);
        a.mov(RDI, M(-8));
        a.mov(RSI, M(-24));
        a.mov(RDX, M(-16));
        a.xor_(R10, R10);
        a.xor_(R8, R8);
        a.xor_(R9, R9);
        sys(kX64SysRecvfrom);
        a.test(RAX, RAX);
        a.jcc(G, recvOk);
        a.jcc(E, recvZero);
        a.cmpImm(RAX, -4);
        a.jcc(E, loop);
        a.jmp(recvFail);
        a.bind(recvOk);
        a.mov(M(-32), RAX);
        a.mov(RDI, M(-24));
        a.mov(RSI, M(-32));
        a.call("h_rt_tcp_str_from_buf");
        a.mov(RSI, RAX);
        a.xor_(RDI, RDI);
        a.call("h_rt_tcp_make_block");
        a.jmp(ret);
        a.bind(recvZero);
        hstr(RSI, sEmpty);
        a.xor_(RDI, RDI);
        a.call("h_rt_tcp_make_block");
        a.jmp(ret);
        a.bind(recvFail);
        a.mov(RSI, RAX);
        hstr(RDI, sReadPrefix);
        a.call("h_rt_tcp_make_errno");
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_write(RDI=fd Int, RSI=data String) -> RAX = Result<Unit, String>
    // Loops sendto(MSG_NOSIGNAL) until all bytes are sent; partial writes
    // continue, EINTR is retried, sendto == 0 ends the loop as Ok(Unit).
    {
        a.bind("h_rt_tcp_write");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        // slots: -8 fd, -16 dataPtr, -24 len, -32 off.
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        a.mov(RAX, Mem::at(RSI, -8));
        a.mov(M(-24), RAX);
        a.xor_(RAX, RAX);
        a.mov(M(-32), RAX);
        std::string loop = a.newLabel("tw_loop");
        std::string done = a.newLabel("tw_done");
        std::string sentPos = a.newLabel("tw_pos");
        std::string fail = a.newLabel("tw_fail");
        std::string ret = a.newLabel("tw_ret");
        a.bind(loop);
        a.mov(R8, M(-32));
        a.mov(R9, M(-24));
        a.cmp(R8, R9);
        a.jcc(GE, done);
        a.mov(RDI, M(-8));
        a.mov(RSI, M(-16));
        a.add(RSI, R8);
        a.mov(RDX, R9);
        a.sub(RDX, R8);
        a.movImm(R10, kNetMsgNoSignal);
        a.xor_(R8, R8);
        a.xor_(R9, R9);
        sys(kX64SysSendto);
        a.test(RAX, RAX);
        a.jcc(G, sentPos);
        a.jcc(E, done);
        a.cmpImm(RAX, -4);
        a.jcc(E, loop);
        a.jmp(fail);
        a.bind(sentPos);
        a.mov(R8, M(-32));
        a.add(R8, RAX);
        a.mov(M(-32), R8);
        a.jmp(loop);
        a.bind(done);
        a.xor_(RDI, RDI);
        a.xor_(RSI, RSI);
        a.call("h_rt_tcp_make_block");
        a.jmp(ret);
        a.bind(fail);
        a.mov(RSI, RAX);
        hstr(RDI, sWritePrefix);
        a.call("h_rt_tcp_make_errno");
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_close(RDI=fd Int) -> RAX = Result<Unit, String>
    {
        a.bind("h_rt_tcp_close");
        a.push(RBP);
        a.mov(RBP, RSP);
        std::string fail = a.newLabel("tc_fail");
        std::string ret = a.newLabel("tc_ret");
        sys(kX64SysClose);
        a.test(RAX, RAX);
        a.jcc(S, fail);
        a.xor_(RDI, RDI);
        a.xor_(RSI, RSI);
        a.call("h_rt_tcp_make_block");
        a.jmp(ret);
        a.bind(fail);
        a.mov(RSI, RAX);
        hstr(RDI, sClosePrefix);
        a.call("h_rt_tcp_make_errno");
        a.bind(ret);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_connect(RDI=host String, RSI=port Int) -> RAX = Result<Int, String>
    // 7168-byte resolver workspace at RBP-7200; slots: -8 host, -16 port,
    // -24 ws pointer.
    {
        a.bind("h_rt_tcp_connect");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 7200);
        a.mov(M(-8), RDI);
        a.mov(M(-16), RSI);
        std::string badPort = a.newLabel("tcn_badport");
        std::string badHost = a.newLabel("tcn_badhost");
        std::string k2 = a.newLabel("tcn_k2");
        std::string k3 = a.newLabel("tcn_k3");
        std::string k4 = a.newLabel("tcn_k4");
        std::string resolved = a.newLabel("tcn_resolved");
        std::string connFail = a.newLabel("tcn_connfail");
        std::string ret = a.newLabel("tcn_ret");
        a.test(RSI, RSI);
        a.jcc(S, badPort);
        a.cmpImm(RSI, 65535);
        a.jcc(G, badPort);
        a.lea(RAX, RBP, -7200);
        a.mov(M(-24), RAX);
        // Fresh resolver workspace: clear the candidate count (the stack
        // frame is reused across tcp_connect calls).
        a.xor_(RCX, RCX);
        a.mov(Mem::at(RAX, kNetOffCands), RCX);
        // prepare_host(ws, host bytes, host length)
        a.mov(RDI, RAX);
        a.mov(RSI, M(-8));
        a.mov(RDX, M(-8));
        a.mov(RDX, Mem::at(RDX, -8));
        a.call("h_rt_tcp_prepare_host");
        a.test(RAX, RAX);
        a.jcc(E, badHost);
        a.mov(R8, M(-24));
        a.mov(R9, Mem::at(R8, kNetOffKind));
        a.cmpImm(R9, 1);
        a.jcc(NE, k2);
        a.mov(RDI, R8);
        a.movImm(RSI, 4);
        a.mov(RDX, R8);
        a.addImm(RDX, kNetOffLitAddr);
        a.call("h_rt_tcp_add_cand");
        a.jmp(resolved);
        a.bind(k2);
        a.cmpImm(R9, 2);
        a.jcc(NE, k3);
        a.mov(RDI, R8);
        a.movImm(RSI, 6);
        a.mov(RDX, R8);
        a.addImm(RDX, kNetOffLitAddr);
        a.call("h_rt_tcp_add_cand");
        a.jmp(resolved);
        a.bind(k3);
        a.cmpImm(R9, 3);
        a.jcc(NE, k4);
        a.mov(RDI, R8);
        a.movImm(RSI, 4);
        a.leaSymbol(RDX, "h_net_addr_v4_loopback");
        a.call("h_rt_tcp_add_cand");
        a.mov(RDI, M(-24));
        a.movImm(RSI, 6);
        a.leaSymbol(RDX, "h_net_addr_v6_loopback");
        a.call("h_rt_tcp_add_cand");
        a.jmp(resolved);
        a.bind(k4);
        a.mov(RDI, R8);
        a.call("h_rt_tcp_hosts_lookup");
        a.mov(R8, M(-24));
        a.mov(RAX, Mem::at(R8, kNetOffCands));
        a.test(RAX, RAX);
        a.jcc(NE, resolved);
        a.mov(RDI, R8);
        a.call("h_rt_tcp_dns_config");
        a.mov(R8, M(-24));
        a.mov(RAX, Mem::at(R8, kNetOffSrvCnt));
        a.test(RAX, RAX);
        a.jcc(E, badHost);
        a.mov(RDI, R8);
        a.call("h_rt_tcp_dns_resolve");
        a.mov(R8, M(-24));
        a.mov(RAX, Mem::at(R8, kNetOffCands));
        a.test(RAX, RAX);
        a.jcc(E, badHost);
        a.bind(resolved);
        a.mov(RDI, M(-24));
        a.mov(RSI, M(-16));
        a.call("h_rt_tcp_connect_candidates");
        a.test(RAX, RAX);
        a.jcc(S, connFail);
        a.mov(RSI, RAX);
        a.xor_(RDI, RDI);
        a.call("h_rt_tcp_make_block");
        a.jmp(ret);
        a.bind(connFail);
        a.mov(RSI, RDX);
        a.neg(RSI);
        hstr(RDI, sConnectPrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(ret);
        a.bind(badPort);
        hstr(RDI, sConnInvalidPort);
        a.call("h_rt_tcp_make_err1");
        a.jmp(ret);
        a.bind(badHost);
        hstr(RDI, sCannotResolve);
        a.mov(RSI, M(-8));
        a.call("h_rt_str_concat");
        a.mov(RSI, RAX);
        a.movImm(RDI, 1);
        a.call("h_rt_tcp_make_block");
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }
}

// ---------------------------------------------------------------------------
// TCP / DNS / IPv6 networking runtime for the Windows target (Winsock 2,
// ws2_32.dll; Win64 ABI imports, H ABI public helpers).
//
// The portable host classification / candidate list / Result-block / errno
// text helpers above are shared with the Linux runtime, so host normalization
// and error messages stay identical; the OS boundary uses Winsock:
//   socket/bind/listen/accept/recv/send/closesocket/connect,
//   getaddrinfo/freeaddrinfo (hostnames only; IPv4 candidates first, then
//   IPv6), WSAGetLastError + a WSA->Linux-errno map (same strerror texts),
//   WSAStartup(2.2) lazily once under the h_win_net_lock SRW lock.
// Differences from Linux (documented in docs/WINDOWS_BACKEND.md):
//   * AF_INET6 is 23 (not 10); IPv6 literals/mapped addresses and AAAA
//     candidates use AF_INET6 sockets.
//   * SO_REUSEADDR is not set: on Windows it allows a second active listener
//     to bind the same address, whereas the Linux runtime (and its tests)
//     require a duplicate listen to fail with "bind: Address already in use";
//     the default Windows bind behavior matches for duplicate-bind failure
//     and rebind-after-close.
//   * Hostnames are resolved by the OS resolver through getaddrinfo (no
//     custom DNS client, no /etc/hosts scan; H_RESOLV_CONF / H_DNS_PORT are
//     Linux-only hooks).
//   * Never calls WSACleanup (Winsock stays initialized for process life).
//   * Errors from WSA calls are mapped to the Linux errno numbers/texts
//     (e.g. WSAECONNREFUSED -> "Connection refused", WSAENOTSOCK -> EBADF
//     "Bad file descriptor", send WSAECONNRESET -> EPIPE "Broken pipe").
// ---------------------------------------------------------------------------
static void emitX64WinNetRuntime(Asm& a) {
    using namespace x64;

    X64NetData d;
    emitX64NetCommonData(a, d);
    emitX64NetTailData(a, d);
    a.addGlobal("h_win_net_ready", 0);
    a.addGlobal("h_win_net_lock", 0);  // zero-initialized SRWLOCK (SRWLOCK_INIT)

    auto hstr = [&](int reg, const std::string& header) {
        a.leaSymbol(reg, header);
        a.addImm(reg, 8);
    };
    auto M = [&](int off) { return Mem::at(RBP, off); };

    emitX64NetCoreHelpers(a, d);
    emitX64NetMemeq(a);
    emitX64NetAddrHelpers(a, d);

    // -----------------------------------------------------------------
    // WSA error -> Linux errno mapping (positive Linux errno in RAX).
    // WSAENOTSOCK/WSAEBADF map to EBADF so invalid/closed socket handles
    // report the same "Bad file descriptor" text as Linux syscalls.
    // -----------------------------------------------------------------
    static const std::pair<int, int> kWsaToLinuxErrno[] = {
        {10004, 4},    // WSAEINTR -> EINTR
        {10009, 9},    // WSAEBADF -> EBADF
        {10013, 13},   // WSAEACCES -> EACCES
        {10014, 14},   // WSAEFAULT -> EFAULT
        {10022, 22},   // WSAEINVAL -> EINVAL
        {10024, 24},   // WSAEMFILE -> EMFILE
        {10035, 11},   // WSAEWOULDBLOCK -> EAGAIN
        {10036, 115},  // WSAEINPROGRESS -> EINPROGRESS
        {10037, 114},  // WSAEALREADY -> EALREADY
        {10038, 9},    // WSAENOTSOCK -> EBADF
        {10039, 89},   // WSAEDESTADDRREQ -> EDESTADDRREQ
        {10040, 90},   // WSAEMSGSIZE -> EMSGSIZE
        {10041, 91},   // WSAEPROTOTYPE -> EPROTOTYPE
        {10042, 92},   // WSAENOPROTOOPT -> ENOPROTOOPT
        {10043, 93},   // WSAEPROTONOSUPPORT -> EPROTONOSUPPORT
        {10044, 94},   // WSAESOCKTNOSUPPORT -> ESOCKTNOSUPPORT
        {10045, 95},   // WSAEOPNOTSUPP -> EOPNOTSUPP
        {10046, 96},   // WSAEPFNOSUPPORT -> EPFNOSUPPORT
        {10047, 97},   // WSAEAFNOSUPPORT -> EAFNOSUPPORT
        {10048, 98},   // WSAEADDRINUSE -> EADDRINUSE
        {10049, 99},   // WSAEADDRNOTAVAIL -> EADDRNOTAVAIL
        {10050, 100},  // WSAENETDOWN -> ENETDOWN
        {10051, 101},  // WSAENETUNREACH -> ENETUNREACH
        {10052, 102},  // WSAENETRESET -> ENETRESET
        {10053, 103},  // WSAECONNABORTED -> ECONNABORTED
        {10054, 104},  // WSAECONNRESET -> ECONNRESET
        {10055, 105},  // WSAENOBUFS -> ENOBUFS
        {10056, 106},  // WSAEISCONN -> EISCONN
        {10057, 107},  // WSAENOTCONN -> ENOTCONN
        {10058, 108},  // WSAESHUTDOWN -> ESHUTDOWN
        {10060, 110},  // WSAETIMEDOUT -> ETIMEDOUT
        {10061, 111},  // WSAECONNREFUSED -> ECONNREFUSED
        {10062, 40},   // WSAELOOP -> ELOOP
        {10063, 36},   // WSAENAMETOOLONG -> ENAMETOOLONG
        {10064, 112},  // WSAEHOSTDOWN -> EHOSTDOWN
        {10065, 113},  // WSAEHOSTUNREACH -> EHOSTUNREACH
        {10091, 5},    // WSASYSNOTREADY -> EIO
        {10092, 95},   // WSAVERNOTSUPPORTED -> EOPNOTSUPP
        {10093, 22},   // WSANOTINITIALISED -> EINVAL
        {10101, 107},  // WSAEDISCON -> ENOTCONN
        {10106, 5},    // WSAEPROVIDERFAILEDINIT -> EIO
    };
    {
        a.bind("h_rt_win_wsa_errno");
        std::vector<std::string> labs;
        labs.reserve(std::size(kWsaToLinuxErrno));
        for (const auto& e : kWsaToLinuxErrno) {
            std::string l = a.newLabel("wsa_e" + std::to_string(e.first));
            a.cmpImm(RDI, e.first);
            a.jcc(E, l);
            labs.push_back(std::move(l));
        }
        a.movImm(RAX, 5);  // EIO fallback for unmapped WSA codes
        a.ret();
        for (size_t i = 0; i < std::size(kWsaToLinuxErrno); ++i) {
            a.bind(labs[i]);
            a.movImm(RAX, kWsaToLinuxErrno[i].second);
            a.ret();
        }
    }
    // Send-side mapping: a peer that closed its socket makes Winsock report
    // WSAECONNRESET / WSAECONNABORTED on send; map those to EPIPE ("Broken
    // pipe") to match Linux sendto(MSG_NOSIGNAL) in the same situation.
    {
        std::string epipe = a.newLabel("wsa_epipe");
        a.bind("h_rt_win_wsa_errno_send");
        a.cmpImm(RDI, 10054);
        a.jcc(E, epipe);
        a.cmpImm(RDI, 10053);
        a.jcc(E, epipe);
        a.jmp("h_rt_win_wsa_errno");
        a.bind(epipe);
        a.movImm(RAX, 32);  // EPIPE "Broken pipe"
        a.ret();
    }

    // -----------------------------------------------------------------
    // h_rt_win_net_init() -> RAX = 0 on success, WSAStartup error code on
    // failure.  Lazy, thread-safe: WSAStartup(2.2) runs once under the
    // zero-initialized h_win_net_lock SRW lock; WSACleanup is never called.
    // -----------------------------------------------------------------
    {
        std::string lDone = a.newLabel("wni_done");
        std::string lOk = a.newLabel("wni_ok");
        a.bind("h_rt_win_net_init");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x1c0);  // WSADATA (408 bytes) at [rsp+0x20]; -8 = error
        a.xor_(RAX, RAX);
        a.mov(M(-8), RAX);
        a.leaSymbol(RDI, "h_win_net_lock");
        a.call("h_rt_thread__lock");
        a.movSymbol(RAX, "h_win_net_ready");
        a.test(RAX, RAX);
        a.jcc(NE, lDone);
        a.mov32Imm(RCX, 0x0202);  // MAKEWORD(2, 2)
        a.lea(RDX, Mem::at(RSP, 0x20));
        a.call("__imp_WSAStartup");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, lOk);
        a.mov(M(-8), RAX);
        a.jmp(lDone);
        a.bind(lOk);
        a.movImm(RAX, 1);
        a.movSymbolStore("h_win_net_ready", RAX);
        a.bind(lDone);
        a.leaSymbol(RDI, "h_win_net_lock");
        a.call("h_rt_thread__unlock");
        a.mov(RAX, M(-8));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // =======================================================================
    // Public builtins (same names/semantics/error texts as Linux/ARM64)
    // =======================================================================

    // h_rt_tcp_listen(RDI=port Int) -> RAX = Result<Int, String>
    // Port range 0..65535; socket(AF_INET, SOCK_STREAM); bind 0.0.0.0:port;
    // listen(fd, 128).  No SO_REUSEADDR on Windows (see header comment).
    {
        const int S_PORT = -8, S_FD = -16, S_ERR = -24, S_ADDR = -64;
        std::string lInvalid = a.newLabel("tlw_invalid");
        std::string lInitOk = a.newLabel("tlw_initok");
        std::string lSocketFail = a.newLabel("tlw_socketfail");
        std::string lBindFail = a.newLabel("tlw_bindfail");
        std::string lListenFail = a.newLabel("tlw_listenfail");
        std::string lRet = a.newLabel("tlw_ret");
        auto errnoFromLastError = [&]() {
            a.call("__imp_WSAGetLastError");
            a.mov32(RAX, RAX);
            a.mov(RDI, RAX);
            a.call("h_rt_win_wsa_errno");  // positive Linux errno in RAX
        };
        a.bind("h_rt_tcp_listen");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x80);
        a.mov(M(S_PORT), RDI);
        a.test(RDI, RDI);
        a.jcc(S, lInvalid);
        a.cmpImm(RDI, 65535);
        a.jcc(G, lInvalid);
        a.call("h_rt_win_net_init");
        a.test(RAX, RAX);
        a.jcc(E, lInitOk);
        a.mov(RDI, RAX);
        a.call("h_rt_win_wsa_errno");
        a.mov(RSI, RAX);
        a.neg(RSI);
        hstr(RDI, d.sSocketPrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(lRet);
        a.bind(lInitOk);
        // socket(AF_INET=2, SOCK_STREAM=1, 0)
        a.mov32Imm(RCX, 2);
        a.mov32Imm(RDX, 1);
        a.xor_(R8, R8);
        a.call("__imp_socket");
        a.cmpImm(RAX, -1);
        a.jcc(E, lSocketFail);
        a.mov(M(S_FD), RAX);
        // sockaddr_in {AF_INET, htons(port), INADDR_ANY}
        a.xor_(RAX, RAX);
        a.mov(M(S_ADDR), RAX);
        a.mov(M(S_ADDR + 8), RAX);
        a.movImm(RAX, 2);
        a.strb(RAX, M(S_ADDR));
        a.mov(RAX, M(S_PORT));
        a.shrImm(RAX, 8);
        a.strb(RAX, M(S_ADDR + 2));
        a.mov(RAX, M(S_PORT));
        a.andImm(RAX, 255);
        a.strb(RAX, M(S_ADDR + 3));
        // bind(fd, &addr, 16)
        a.mov(RCX, M(S_FD));
        a.lea(RDX, M(S_ADDR));
        a.movImm(R8, 16);
        a.call("__imp_bind");
        a.movsx32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(NE, lBindFail);
        // listen(fd, 128)
        a.mov(RCX, M(S_FD));
        a.movImm(RDX, 128);
        a.call("__imp_listen");
        a.movsx32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(NE, lListenFail);
        // Ok(fd)
        a.mov(RSI, M(S_FD));
        a.xor_(RDI, RDI);
        a.call("h_rt_tcp_make_block");
        a.jmp(lRet);
        a.bind(lSocketFail);
        errnoFromLastError();
        a.mov(RSI, RAX);
        a.neg(RSI);
        hstr(RDI, d.sSocketPrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(lRet);
        a.bind(lBindFail);
        errnoFromLastError();
        a.mov(M(S_ERR), RAX);
        a.mov(RCX, M(S_FD));
        a.call("__imp_closesocket");
        a.mov(RSI, M(S_ERR));
        a.neg(RSI);
        hstr(RDI, d.sBindPrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(lRet);
        a.bind(lListenFail);
        errnoFromLastError();
        a.mov(M(S_ERR), RAX);
        a.mov(RCX, M(S_FD));
        a.call("__imp_closesocket");
        a.mov(RSI, M(S_ERR));
        a.neg(RSI);
        hstr(RDI, d.sListenPrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(lRet);
        a.bind(lInvalid);
        hstr(RDI, d.sInvalidPort);
        a.call("h_rt_tcp_make_err1");
        a.bind(lRet);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_accept(RDI=listener Int) -> RAX = Result<Int, String>
    // Blocking accept(); invalid/closed handles report "Bad file descriptor".
    {
        const int S_FD = -8;
        std::string lInitOk = a.newLabel("taw_initok");
        std::string lFail = a.newLabel("taw_fail");
        std::string lRet = a.newLabel("taw_ret");
        a.bind("h_rt_tcp_accept");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x40);
        a.mov(M(S_FD), RDI);
        a.call("h_rt_win_net_init");
        a.test(RAX, RAX);
        a.jcc(E, lInitOk);
        a.mov(RDI, RAX);
        a.call("h_rt_win_wsa_errno");
        a.mov(RSI, RAX);
        a.neg(RSI);
        hstr(RDI, d.sAcceptPrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(lRet);
        a.bind(lInitOk);
        a.mov(RCX, M(S_FD));
        a.xor_(RDX, RDX);
        a.xor_(R8, R8);
        a.call("__imp_accept");
        a.cmpImm(RAX, -1);
        a.jcc(E, lFail);
        a.mov(RSI, RAX);
        a.xor_(RDI, RDI);
        a.call("h_rt_tcp_make_block");
        a.jmp(lRet);
        a.bind(lFail);
        a.call("__imp_WSAGetLastError");
        a.mov32(RAX, RAX);
        a.mov(RDI, RAX);
        a.call("h_rt_win_wsa_errno");
        a.mov(RSI, RAX);
        a.neg(RSI);
        hstr(RDI, d.sAcceptPrefix);
        a.call("h_rt_tcp_make_errno");
        a.bind(lRet);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_read(RDI=fd Int, RSI=maxBytes Int) -> RAX = Result<String, String>
    // maxBytes <= 0 -> 4096; clamp to 1 MiB; one recv (WSAEINTR retried).
    // n == 0 (EOF) -> Ok(""); n > 0 -> Ok(copy of n bytes); error -> Err.
    {
        const int S_FD = -8, S_MAX = -16, S_BUF = -24, S_N = -32;
        std::string lPositive = a.newLabel("trw_positive");
        std::string lDoRead = a.newLabel("trw_doread");
        std::string lInitOk = a.newLabel("trw_initok");
        std::string lLoop = a.newLabel("trw_loop");
        std::string lRecvOk = a.newLabel("trw_recvok");
        std::string lRecvZero = a.newLabel("trw_recvzero");
        std::string lRet = a.newLabel("trw_ret");
        a.bind("h_rt_tcp_read");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x60);
        a.mov(M(S_FD), RDI);
        a.mov(M(S_MAX), RSI);
        a.cmpImm(RSI, 0);
        a.jcc(G, lPositive);
        a.movImm(RAX, 4096);
        a.mov(M(S_MAX), RAX);
        a.bind(lPositive);
        a.mov(RAX, M(S_MAX));
        a.cmpImm(RAX, static_cast<int32_t>(kNetMaxRead));
        a.jcc(LE, lDoRead);
        a.movImm(RAX, kNetMaxRead);
        a.mov(M(S_MAX), RAX);
        a.bind(lDoRead);
        a.mov(RDI, M(S_MAX));
        a.call("h_rt_alloc");
        a.mov(M(S_BUF), RAX);
        a.call("h_rt_win_net_init");
        a.test(RAX, RAX);
        a.jcc(E, lInitOk);
        a.mov(RDI, RAX);
        a.call("h_rt_win_wsa_errno");
        a.mov(RSI, RAX);
        a.neg(RSI);
        hstr(RDI, d.sReadPrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(lRet);
        a.bind(lInitOk);
        a.bind(lLoop);
        a.mov(RCX, M(S_FD));
        a.mov(RDX, M(S_BUF));
        a.mov(R8, M(S_MAX));
        a.xor_(R9, R9);
        a.call("__imp_recv");
        a.movsx32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(G, lRecvOk);
        a.jcc(E, lRecvZero);
        a.call("__imp_WSAGetLastError");
        a.mov32(RAX, RAX);
        a.cmpImm(RAX, 10004);  // WSAEINTR
        a.jcc(E, lLoop);
        a.mov(RDI, RAX);
        a.call("h_rt_win_wsa_errno");
        a.mov(RSI, RAX);
        a.neg(RSI);
        hstr(RDI, d.sReadPrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(lRet);
        a.bind(lRecvOk);
        a.mov(M(S_N), RAX);
        a.mov(RDI, M(S_BUF));
        a.mov(RSI, M(S_N));
        a.call("h_rt_tcp_str_from_buf");
        a.mov(RSI, RAX);
        a.xor_(RDI, RDI);
        a.call("h_rt_tcp_make_block");
        a.jmp(lRet);
        a.bind(lRecvZero);
        hstr(RSI, d.sEmpty);
        a.xor_(RDI, RDI);
        a.call("h_rt_tcp_make_block");
        a.bind(lRet);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_write(RDI=fd Int, RSI=data String) -> RAX = Result<Unit, String>
    // Loop send() until all bytes are sent; partial writes continue, WSAEINTR
    // is retried, send() == 0 ends the loop as Ok(Unit).  A peer-closed send
    // error is mapped to EPIPE "Broken pipe" (Linux parity).
    {
        const int S_FD = -8, S_PTR = -16, S_LEN = -24, S_OFF = -32;
        std::string lInitOk = a.newLabel("tww_initok");
        std::string lLoop = a.newLabel("tww_loop");
        std::string lChunkOk = a.newLabel("tww_chunkok");
        std::string lDone = a.newLabel("tww_done");
        std::string lSent = a.newLabel("tww_sent");
        std::string lRet = a.newLabel("tww_ret");
        a.bind("h_rt_tcp_write");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x80);
        a.mov(M(S_FD), RDI);
        a.mov(M(S_PTR), RSI);
        a.mov(RAX, Mem::at(RSI, -8));
        a.mov(M(S_LEN), RAX);
        a.xor_(RAX, RAX);
        a.mov(M(S_OFF), RAX);
        a.call("h_rt_win_net_init");
        a.test(RAX, RAX);
        a.jcc(E, lInitOk);
        a.mov(RDI, RAX);
        a.call("h_rt_win_wsa_errno");
        a.mov(RSI, RAX);
        a.neg(RSI);
        hstr(RDI, d.sWritePrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(lRet);
        a.bind(lInitOk);
        a.bind(lLoop);
        a.mov(R10, M(S_OFF));
        a.mov(R11, M(S_LEN));
        a.cmp(R10, R11);
        a.jcc(GE, lDone);
        a.mov(RCX, M(S_FD));
        a.mov(RDX, M(S_PTR));
        a.add(RDX, R10);
        a.mov(R8, R11);
        a.sub(R8, R10);
        a.movImm(R9, 0x7fffffff);
        a.cmp(R8, R9);
        a.jcc(LE, lChunkOk);
        a.mov(R8, R9);
        a.bind(lChunkOk);
        a.xor_(R9, R9);
        a.call("__imp_send");
        a.movsx32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(G, lSent);
        a.jcc(E, lDone);
        a.call("__imp_WSAGetLastError");
        a.mov32(RAX, RAX);
        a.cmpImm(RAX, 10004);  // WSAEINTR
        a.jcc(E, lLoop);
        a.mov(RDI, RAX);
        a.call("h_rt_win_wsa_errno_send");
        a.mov(RSI, RAX);
        a.neg(RSI);
        hstr(RDI, d.sWritePrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(lRet);
        a.bind(lSent);
        a.mov(R10, M(S_OFF));
        a.add(R10, RAX);
        a.mov(M(S_OFF), R10);
        a.jmp(lLoop);
        a.bind(lDone);
        a.xor_(RDI, RDI);
        a.xor_(RSI, RSI);
        a.call("h_rt_tcp_make_block");
        a.bind(lRet);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_close(RDI=fd Int) -> RAX = Result<Unit, String>
    {
        const int S_FD = -8;
        std::string lInitOk = a.newLabel("tcw_initok");
        std::string lFail = a.newLabel("tcw_fail");
        std::string lRet = a.newLabel("tcw_ret");
        a.bind("h_rt_tcp_close");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x40);
        a.mov(M(S_FD), RDI);
        a.call("h_rt_win_net_init");
        a.test(RAX, RAX);
        a.jcc(E, lInitOk);
        a.mov(RDI, RAX);
        a.call("h_rt_win_wsa_errno");
        a.mov(RSI, RAX);
        a.neg(RSI);
        hstr(RDI, d.sClosePrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(lRet);
        a.bind(lInitOk);
        a.mov(RCX, M(S_FD));
        a.call("__imp_closesocket");
        a.movsx32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(NE, lFail);
        a.xor_(RDI, RDI);
        a.xor_(RSI, RSI);
        a.call("h_rt_tcp_make_block");
        a.jmp(lRet);
        a.bind(lFail);
        a.call("__imp_WSAGetLastError");
        a.mov32(RAX, RAX);
        a.mov(RDI, RAX);
        a.call("h_rt_win_wsa_errno");
        a.mov(RSI, RAX);
        a.neg(RSI);
        hstr(RDI, d.sClosePrefix);
        a.call("h_rt_tcp_make_errno");
        a.bind(lRet);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_win_tcp_connect_candidates(RDI=ws, RSI=port) -> RAX=fd or -1,
    // RDX=positive Linux errno.  Tries every candidate in order (IPv4 first,
    // then IPv6) until connect() succeeds; failed sockets are closed.  A
    // socket() error is recorded only when no earlier connect error exists
    // (same policy as Linux).
    {
        const int S_WS = -8, S_PORT = -16, S_COUNT = -24, S_I = -32, S_ERRNO = -40,
                  S_FD = -48, S_CAND = -56, S_ADDRLEN = -64, S_FAMILY = -72,
                  S_ADDR = -128;
        std::string iLoop = a.newLabel("ccw_loop");
        std::string iNext = a.newLabel("ccw_next");
        std::string allFailed = a.newLabel("ccw_allfail");
        std::string haveErr = a.newLabel("ccw_haveerr");
        std::string success = a.newLabel("ccw_success");
        std::string isV6 = a.newLabel("ccw_isv6");
        std::string doSocket = a.newLabel("ccw_socket");
        std::string socketFail = a.newLabel("ccw_sockfail");
        std::string ret = a.newLabel("ccw_ret");
        a.bind("h_rt_win_tcp_connect_candidates");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x100);
        a.mov(M(S_WS), RDI);
        a.mov(M(S_PORT), RSI);
        a.mov(RAX, Mem::at(RDI, kNetOffCands));
        a.mov(M(S_COUNT), RAX);
        a.xor_(RAX, RAX);
        a.mov(M(S_I), RAX);
        a.mov(M(S_ERRNO), RAX);
        a.bind(iLoop);
        a.mov(R8, M(S_I));
        a.mov(R9, M(S_COUNT));
        a.cmp(R8, R9);
        a.jcc(GE, allFailed);
        a.mov(RAX, R8);
        a.imulImm(RAX, 24);
        a.mov(R10, M(S_WS));
        a.lea(R10, R10, kNetOffCands + 8);
        a.add(R10, RAX);
        a.mov(M(S_CAND), R10);
        a.mov(R11, Mem::at(R10, 0));
        a.mov(M(S_FAMILY), R11);
        // zero the 32-byte sockaddr buffer at RBP-128
        a.xor_(RAX, RAX);
        a.mov(M(S_ADDR), RAX);
        a.mov(M(S_ADDR + 8), RAX);
        a.mov(M(S_ADDR + 16), RAX);
        a.mov(M(S_ADDR + 24), RAX);
        a.cmpImm(R11, 4);
        a.jcc(NE, isV6);
        // sockaddr_in {AF_INET=2, htons(port), addr, pad}
        a.movImm(RAX, 2);
        a.strb(RAX, M(S_ADDR));
        a.movImm(RAX, 16);
        a.mov(M(S_ADDRLEN), RAX);
        a.mov(RAX, M(S_PORT));
        a.shrImm(RAX, 8);
        a.strb(RAX, M(S_ADDR + 2));
        a.mov(RAX, M(S_PORT));
        a.andImm(RAX, 255);
        a.strb(RAX, M(S_ADDR + 3));
        for (int k = 0; k < 4; ++k) {
            a.mov(R8, M(S_CAND));
            a.ldrb(RAX, Mem::at(R8, 8 + k));
            a.strb(RAX, M(S_ADDR + 4 + k));
        }
        a.movImm(RAX, 2);
        a.mov(M(S_FAMILY), RAX);
        a.jmp(doSocket);
        a.bind(isV6);
        // sockaddr_in6 {AF_INET6=23, port, flowinfo=0, addr[16], scope=0}
        a.movImm(RAX, 23);
        a.strb(RAX, M(S_ADDR));
        a.movImm(RAX, 28);
        a.mov(M(S_ADDRLEN), RAX);
        a.mov(RAX, M(S_PORT));
        a.shrImm(RAX, 8);
        a.strb(RAX, M(S_ADDR + 2));
        a.mov(RAX, M(S_PORT));
        a.andImm(RAX, 255);
        a.strb(RAX, M(S_ADDR + 3));
        a.mov(R8, M(S_CAND));
        a.mov(R11, Mem::at(R8, 8));
        a.mov(M(S_ADDR + 8), R11);
        a.mov(R11, Mem::at(R8, 16));
        a.mov(M(S_ADDR + 16), R11);
        a.movImm(RAX, 23);
        a.mov(M(S_FAMILY), RAX);
        a.bind(doSocket);
        // socket(family, SOCK_STREAM=1, 0)
        a.mov(RCX, M(S_FAMILY));
        a.mov32Imm(RDX, 1);
        a.xor_(R8, R8);
        a.call("__imp_socket");
        a.cmpImm(RAX, -1);
        a.jcc(E, socketFail);
        a.mov(M(S_FD), RAX);
        // connect(fd, &sockaddr, addrlen)
        a.mov(RCX, RAX);
        a.lea(RDX, M(S_ADDR));
        a.mov(R8, M(S_ADDRLEN));
        a.call("__imp_connect");
        a.movsx32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(E, success);
        a.call("__imp_WSAGetLastError");
        a.mov32(RAX, RAX);
        a.mov(RDI, RAX);
        a.call("h_rt_win_wsa_errno");
        a.mov(M(S_ERRNO), RAX);  // connect errors always overwrite
        a.mov(RCX, M(S_FD));
        a.call("__imp_closesocket");
        a.jmp(iNext);
        a.bind(socketFail);
        a.call("__imp_WSAGetLastError");
        a.mov32(RAX, RAX);
        a.mov(RDI, RAX);
        a.call("h_rt_win_wsa_errno");
        a.mov(R8, M(S_ERRNO));
        a.test(R8, R8);
        a.jcc(NE, iNext);
        a.mov(M(S_ERRNO), RAX);
        a.bind(iNext);
        a.mov(R8, M(S_I));
        a.inc(R8);
        a.mov(M(S_I), R8);
        a.jmp(iLoop);
        a.bind(success);
        a.mov(RAX, M(S_FD));
        a.xor_(RDX, RDX);
        a.jmp(ret);
        a.bind(allFailed);
        a.mov(RDX, M(S_ERRNO));
        a.test(RDX, RDX);
        a.jcc(NE, haveErr);
        a.movImm(RDX, 111);  // ECONNREFUSED fallback (like Linux)
        a.bind(haveErr);
        a.movImm(RAX, static_cast<uint64_t>(-1));
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // h_rt_tcp_connect(RDI=host String, RSI=port Int) -> RAX = Result<Int, String>
    // 7488-byte frame: 32-byte shadow space, 32-byte outgoing reserve, the
    // 6936-byte resolver workspace at [rsp+0x40], locals at [rbp-8..-128].
    {
        const int S_HOST = -8, S_PORT = -16, S_WS = -24, S_RES = -32, S_NODE = -40,
                  S_PASS = -48, S_ADDED = -56, S_TARGET = -72, S_HINTS = -128;
        std::string badPort = a.newLabel("tcnw_badport");
        std::string badHost = a.newLabel("tcnw_badhost");
        std::string initOk = a.newLabel("tcnw_initok");
        std::string k2 = a.newLabel("tcnw_k2");
        std::string k3 = a.newLabel("tcnw_k3");
        std::string k4 = a.newLabel("tcnw_k4");
        std::string resolved = a.newLabel("tcnw_resolved");
        std::string connFail = a.newLabel("tcnw_connfail");
        std::string ret = a.newLabel("tcnw_ret");
        std::string passLoop = a.newLabel("tcnw_pass");
        std::string passReady = a.newLabel("tcnw_famready");
        std::string nodeLoop = a.newLabel("tcnw_node");
        std::string nodeNext = a.newLabel("tcnw_nodenext");
        std::string v6cand = a.newLabel("tcnw_v6cand");
        std::string candDone = a.newLabel("tcnw_canddone");
        std::string passNext = a.newLabel("tcnw_passnext");
        a.bind("h_rt_tcp_connect");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x1d40);  // 7488 bytes; RSP%16==0 at every call
        a.mov(M(S_HOST), RDI);
        a.mov(M(S_PORT), RSI);
        a.test(RSI, RSI);
        a.jcc(S, badPort);
        a.cmpImm(RSI, 65535);
        a.jcc(G, badPort);
        a.lea(RAX, Mem::at(RSP, 0x40));
        a.mov(M(S_WS), RAX);
        // Fresh resolver workspace: clear the candidate count (the stack
        // frame is reused across tcp_connect calls).
        a.xor_(RCX, RCX);
        a.mov(Mem::at(RAX, kNetOffCands), RCX);
        // prepare_host(ws, host bytes, host length)
        a.mov(RDI, RAX);
        a.mov(RSI, M(S_HOST));
        a.mov(RDX, M(S_HOST));
        a.mov(RDX, Mem::at(RDX, -8));
        a.call("h_rt_tcp_prepare_host");
        a.test(RAX, RAX);
        a.jcc(E, badHost);
        a.call("h_rt_win_net_init");
        a.test(RAX, RAX);
        a.jcc(E, initOk);
        a.mov(RDI, RAX);
        a.call("h_rt_win_wsa_errno");
        a.mov(RDX, RAX);
        a.jmp(connFail);
        a.bind(initOk);
        a.mov(R8, M(S_WS));
        a.mov(R9, Mem::at(R8, kNetOffKind));
        a.cmpImm(R9, 1);
        a.jcc(NE, k2);
        a.mov(RDI, R8);
        a.movImm(RSI, 4);
        a.mov(RDX, R8);
        a.addImm(RDX, kNetOffLitAddr);
        a.call("h_rt_tcp_add_cand");
        a.jmp(resolved);
        a.bind(k2);
        a.cmpImm(R9, 2);
        a.jcc(NE, k3);
        // IPv4-mapped IPv6 literal (::ffff:a.b.c.d): Windows does not allow
        // an AF_INET6 socket to connect to a v4-mapped address
        // (WSAEADDRNOTAVAIL), so translate it to an AF_INET candidate to
        // keep Linux semantics.
        {
            std::string mapped = a.newLabel("tcnw_v4mapped");
            std::string notMapped = a.newLabel("tcnw_notmapped");
            a.mov(R10, R8);
            a.addImm(R10, kNetOffLitAddr);
            a.xor_(RCX, RCX);
            a.bind(mapped);
            a.ldrb(RAX, Mem::indexed(R10, RCX, 1, 0));
            a.test(RAX, RAX);
            a.jcc(NE, notMapped);
            a.inc(RCX);
            a.cmpImm(RCX, 10);
            a.jcc(L, mapped);
            a.ldrb(RAX, Mem::at(R10, 10));
            a.cmpImm(RAX, 255);
            a.jcc(NE, notMapped);
            a.ldrb(RAX, Mem::at(R10, 11));
            a.cmpImm(RAX, 255);
            a.jcc(NE, notMapped);
            a.mov(RDI, R8);
            a.movImm(RSI, 4);
            a.mov(RDX, R10);
            a.addImm(RDX, 12);
            a.call("h_rt_tcp_add_cand");
            a.jmp(resolved);
            a.bind(notMapped);
        }
        a.mov(RDI, R8);
        a.movImm(RSI, 6);
        a.mov(RDX, R8);
        a.addImm(RDX, kNetOffLitAddr);
        a.call("h_rt_tcp_add_cand");
        a.jmp(resolved);
        a.bind(k3);
        a.cmpImm(R9, 3);
        a.jcc(NE, k4);
        a.mov(RDI, R8);
        a.movImm(RSI, 4);
        a.leaSymbol(RDX, "h_net_addr_v4_loopback");
        a.call("h_rt_tcp_add_cand");
        a.mov(RDI, M(S_WS));
        a.movImm(RSI, 6);
        a.leaSymbol(RDX, "h_net_addr_v6_loopback");
        a.call("h_rt_tcp_add_cand");
        a.jmp(resolved);
        a.bind(k4);
        // Hostname: getaddrinfo (Windows OS resolver / hosts file) with
        // hints {ai_family=AF_UNSPEC, ai_socktype=SOCK_STREAM}.
        a.xor_(RAX, RAX);
        for (int off = S_HINTS; off <= S_HINTS + 40; off += 8) a.mov(M(off), RAX);
        a.movImm(RAX, 1);
        a.mov32(M(S_HINTS + 8), RAX);  // ai_socktype at hints+8
        // NUL-terminate the normalized host in the workspace.
        a.mov(R8, M(S_WS));
        a.addImm(R8, kNetOffHost);
        a.mov(R9, M(S_WS));
        a.mov(R9, Mem::at(R9, kNetOffHostLen));
        a.add(R8, R9);
        a.xor_(RAX, RAX);
        a.strb(RAX, Mem::at(R8, 0));
        // getaddrinfo(name, NULL, &hints, &res)
        a.mov(RCX, M(S_WS));
        a.addImm(RCX, kNetOffHost);
        a.xor_(RDX, RDX);
        a.lea(R8, M(S_HINTS));
        a.lea(R9, M(S_RES));
        a.call("__imp_getaddrinfo");
        a.mov32(RAX, RAX);
        a.test(RAX, RAX);
        a.jcc(NE, badHost);
        // Two passes over the result list: AF_INET candidates first, then
        // AF_INET6 (Linux resolver order: A before AAAA).
        a.xor_(RAX, RAX);
        a.mov(M(S_ADDED), RAX);
        a.mov(M(S_PASS), RAX);
        a.bind(passLoop);
        a.mov(RAX, M(S_PASS));
        a.movImm(R9, 2);  // AF_INET
        a.cmpImm(RAX, 0);
        a.jcc(E, passReady);
        a.movImm(R9, 23);  // AF_INET6 (Windows)
        a.bind(passReady);
        a.mov(M(S_TARGET), R9);
        a.mov(RAX, M(S_RES));
        a.mov(M(S_NODE), RAX);
        a.bind(nodeLoop);
        a.mov(R10, M(S_NODE));
        a.test(R10, R10);
        a.jcc(E, passNext);
        a.mov32(RAX, Mem::at(R10, 4));  // ai_family
        a.mov(R8, M(S_TARGET));
        a.cmp(RAX, R8);
        a.jcc(NE, nodeNext);
        a.mov(RAX, Mem::at(R10, 32));  // ai_addr
        a.test(RAX, RAX);
        a.jcc(E, nodeNext);
        a.cmpImm(R8, 2);
        a.jcc(NE, v6cand);
        a.mov(RDI, M(S_WS));
        a.movImm(RSI, 4);
        a.addImm(RAX, 4);  // sin_addr at sockaddr_in+4
        a.mov(RDX, RAX);
        a.call("h_rt_tcp_add_cand");
        a.jmp(candDone);
        a.bind(v6cand);
        a.mov(RDI, M(S_WS));
        a.movImm(RSI, 6);
        a.addImm(RAX, 8);  // sin6_addr at sockaddr_in6+8
        a.mov(RDX, RAX);
        a.call("h_rt_tcp_add_cand");
        a.bind(candDone);
        a.movImm(RAX, 1);
        a.mov(M(S_ADDED), RAX);
        a.bind(nodeNext);
        a.mov(R10, M(S_NODE));
        a.mov(RAX, Mem::at(R10, 40));  // ai_next
        a.mov(M(S_NODE), RAX);
        a.jmp(nodeLoop);
        a.bind(passNext);
        a.mov(RAX, M(S_PASS));
        a.inc(RAX);
        a.mov(M(S_PASS), RAX);
        a.cmpImm(RAX, 2);
        a.jcc(L, passLoop);
        a.mov(RCX, M(S_RES));
        a.call("__imp_freeaddrinfo");
        a.mov(RAX, M(S_ADDED));
        a.test(RAX, RAX);
        a.jcc(E, badHost);
        a.bind(resolved);
        a.mov(RDI, M(S_WS));
        a.mov(RSI, M(S_PORT));
        a.call("h_rt_win_tcp_connect_candidates");
        a.test(RAX, RAX);
        a.jcc(S, connFail);
        a.mov(RSI, RAX);
        a.xor_(RDI, RDI);
        a.call("h_rt_tcp_make_block");
        a.jmp(ret);
        a.bind(connFail);
        a.mov(RSI, RDX);
        a.neg(RSI);
        hstr(RDI, d.sConnectPrefix);
        a.call("h_rt_tcp_make_errno");
        a.jmp(ret);
        a.bind(badPort);
        hstr(RDI, d.sConnInvalidPort);
        a.call("h_rt_tcp_make_err1");
        a.jmp(ret);
        a.bind(badHost);
        hstr(RDI, d.sCannotResolve);
        a.mov(RSI, M(S_HOST));
        a.call("h_rt_str_concat");
        a.mov(RSI, RAX);
        a.movImm(RDI, 1);
        a.call("h_rt_tcp_make_block");
        a.bind(ret);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }
}

// Conservative GC + size-class allocator emitters (included at the end of the
// anonymous namespace so they can use loadStrChars and the x64 constants).
#include "x64_gc.hpp"

}  // namespace

void emitX64Runtime(Asm& a, X64RuntimeData& data, X64Target target,
                    const X64RuntimeHooks& hooks) {
    // ------------------------------------------------------------------
    // Static data and globals
    // ------------------------------------------------------------------
    data.panicPrefix = a.addString("panic: ");
    data.newline = a.addString("\n");
    data.msgOob = a.addString("array index out of bounds");
    data.msgAssert = a.addString("assertion failed");
    data.msgOom = a.addString("out of memory");
    data.msgInvalidInt = a.addString("invalid Int string");
    data.msgFilled = a.addString("filled_array count must be non-negative");
    data.strTrue = a.addString("true");
    data.strFalse = a.addString("false");
    data.strUnit = a.addString("()");
    data.invalidIntPrefix = a.addString("invalid Int string: \"");
    data.quote = a.addString("\"");
    data.msgDivZero = a.addString("division by zero");
    data.msgModZero = a.addString("modulo by zero");
    data.msgShiftRange = a.addString("shift count out of range (expected 0..63)");
    data.msgNonFiniteFloat = a.addString("cannot convert non-finite Float to Int");
    data.msgFloatRange = a.addString("Float value is out of Int range");
    data.msgNonExhaustive = a.addString("non-exhaustive match");
    data.msgUnwrapNone = a.addString("unwrap() called on None");
    data.msgUnwrapErr = a.addString("unwrap() called on Err");
    data.msgUnwrapErrOnOk = a.addString("unwrap_err() called on Ok");
    data.msgStrOob = a.addString("string index out of bounds");
    data.msgFmtNotEnough = a.addString("not enough arguments for format string");
    data.msgFmtTooMany = a.addString("too many arguments for format string");
    data.msgFmtUnmatchedOpen = a.addString("invalid format string: unmatched '{'");
    data.msgFmtUnmatchedClose = a.addString("invalid format string: unmatched '}'");
    data.invalidFloatPrefix = a.addString("invalid Float string: \"");
    data.msgInsertOob = a.addString("insert index out of bounds");
    data.msgRemoveOob = a.addString("remove index out of bounds");
    data.msgRepeat = a.addString("repeat count must be non-negative");
    data.msgKeyNotFound = a.addString("key not found");
    // ------------------------------------------------------------------
    // GC allocator metadata.  Everything between h_gc_meta_lo and
    // h_gc_meta_hi is bookkeeping for the conservative collector (region
    // table, free-list heads, counter/lock/work-stack globals) and is
    // EXCLUDED from the conservative data-segment root scan: free-list heads
    // and region base/top pointers point into the heap and must not be
    // mistaken for roots.  The range is contiguous in .data.
    // ------------------------------------------------------------------
    a.dataBind("h_gc_meta_lo");
    a.addGlobal("h_heap_ptr", 0);
    a.addGlobal("h_heap_end", 0);
    a.addGlobal("h_stack_top", 0);  // main-thread initial RSP, set by _start/h_entry
    // Global lock guarding the allocator (concurrent allocations from several
    // threads must never hand out the same block).  Linux uses it as a
    // spinlock (xchg acquire / TSO release store); Windows (W2) uses the same
    // word as a zero-initialized SRWLOCK (SRWLOCK_INIT).
    a.addGlobal("h_rt__alloc_lock", 0);
    a.addGlobal("h_gc_region_count", 0);
    a.addGlobal("h_gc_cur", 0);          // current region entry pointer
    a.addGlobal("h_gc_alloc_bytes", 0);  // totals allocated since the last GC
    a.addGlobal("h_gc_threshold", kGcThresholdInit);
    a.addGlobal("h_gc_live_bytes", 0);
    // GC is permanently off for programs with a #[global_allocator] (their
    // blocks carry tag 1 and live outside the region table) and becomes
    // sticky-off after raw_alloc or an internal GC failure.
    a.addGlobal("h_gc_disabled", hooks.customAllocator ? 1 : 0);
    a.addGlobal("h_gc_running", 0);
    a.addGlobal("h_gc_abort", 0);
    a.addGlobal("h_gc_threads", 0);  // live worker count (0 => GC allowed)
    a.addGlobal("h_gc_work_base", 0);
    a.addGlobal("h_gc_work_top", 0);
    a.addGlobal("h_gc_work_end", 0);
    a.addGlobal("h_gc_free_large", 0);  // > 16 MiB first-fit free-list head
    a.dataBind("h_gc_regions");
    a.addBytes(std::string(static_cast<size_t>(kGcRegionMax * kGcRegionEntrySize), '\0'));
    a.dataBind("h_gc_free_lists");
    a.addBytes(std::string(static_cast<size_t>(kGcFreeListSlots * 8), '\0'));
    a.dataBind("h_gc_meta_hi");
    // Process arguments captured from the initial stack pointer in _start.
    a.addGlobal("h_argc", 0);
    a.addGlobal("h_argv", 0);
    // Global allocator hooks (SPEC §14.7).  h_alloc_self holds the allocator
    // value returned by the #[global_allocator] factory (passed as `self` to
    // alloc/dealloc); h_alloc_ready is set to 1 right after the factory
    // returns.  These are ordinary roots (not GC metadata): h_alloc_self can
    // reference heap blocks.  h_alloc_ready is always emitted (the GC entry
    // check reads it; it stays 0 without a custom allocator).
    a.addGlobal("h_alloc_ready", 0);
    if (hooks.customAllocator) {
        a.addGlobal("h_alloc_self", 0);
    }

    // The Windows target swaps only the OS boundary of write/exit/alloc for
    // Win64-ABI kernel32 calls; every other helper below is shared unchanged.
    if (target == X64Target::Windows) {
        emitX64WinWrite(a);
        emitX64WinExit(a);
    } else {
    // ------------------------------------------------------------------
    // h_rt_write(fd=RDI, buf=RSI, len=RDX) -> RAX
    // Writes the whole buffer, retrying partial writes and EINTR. Returns 0
    // once every byte was written (or for len <= 0) and a negative errno on
    // an unrecoverable error. Only caller-saved registers are touched.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_write");
        std::string loop = a.newLabel("wr_loop");
        std::string done = a.newLabel("wr_done");
        std::string zero = a.newLabel("wr_zero");
        a.mov(R8, RDI);   // fd
        a.mov(R9, RSI);   // buf
        a.mov(R10, RDX);  // remaining
        a.test(R10, R10);
        a.jcc(LE, zero);
        a.bind(loop);
        a.mov(RDI, R8);
        a.mov(RSI, R9);
        a.mov(RDX, R10);
        a.movImm(RAX, 1);  // write
        a.syscall();
        a.cmpImm(RAX, -4);  // -EINTR
        a.jcc(E, loop);
        a.test(RAX, RAX);
        a.jcc(LE, done);  // error or no progress
        a.add(R9, RAX);
        a.sub(R10, RAX);
        a.test(R10, R10);
        a.jcc(G, loop);
        a.bind(zero);
        a.movImm(RAX, 0);
        a.ret();
        a.bind(done);
        a.ret();  // RAX = negative errno (or 0)
    }

    // ------------------------------------------------------------------
    // h_rt_exit(code=RDI): exit_group, does not return.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_exit");
        a.movImm(RAX, 231);  // exit_group
        a.syscall();
        a.ud2();
    }
    }

    // ------------------------------------------------------------------
    // h_rt_panic(msg=RDI): "panic: <msg>\n" to stderr, exit_group(101).
    //
    // Linux is thread-aware: the current thread's ThreadState* lives in the
    // per-thread FS base (0 on the main thread, installed by clone's
    // CLONE_SETTLS for workers; emitX64Start clears FS with ARCH_SET_FS, 0).
    // arch_prctl(ARCH_GET_FS, &slot) reads it, so the decision never relies on
    // a general-purpose register that runtime modules might be using as
    // scratch:
    //   * FS base == 0 -> main thread: original behaviour, write the message
    //     to stderr and exit_group(101).
    //   * FS base != 0 -> worker thread: state = FS base; store the message
    //     data pointer in state->error, publish done=1, futex-wake joiners
    //     and terminate only this thread with exit(60); the process keeps
    //     running and a later join()/join_capture() observes the error.
    // The worker path takes no locks and uses no heap.
    //
    // Windows (W2) mirrors this with the TLS thread identity: the worker's
    // ThreadState* lives in the process-wide TLS slot allocated by
    // h_rt_thread_spawn (h_win_tls_index) and is set with TlsSetValue in
    // h_win_thread_entry; the main thread never sets it, so TlsGetValue
    // returns NULL there.  * TLS value == NULL (or no slot allocated yet) ->
    // main thread: stderr + ExitProcess(101).  * non-NULL -> worker: store
    // the message in state->error, set done=1, terminate only this thread
    // with ExitThread(0); the process keeps running and join()/join_capture()
    // observes the error.  No locks/heap on either path.
    // ------------------------------------------------------------------
    if (target == X64Target::Windows) {
        a.bind("h_rt_panic");
        std::string workerL = a.newLabel("wpanic_worker");
        std::string mainL = a.newLabel("wpanic_main");
        a.push(RDI);  // entry RSP%16 == 8 -> 0; saved msg at [rsp]
        // Worker detection: the TLS slot holds the worker's ThreadState*; the
        // main thread never sets it (TlsGetValue returns NULL).  If no thread
        // was ever spawned the slot index is still TLS_OUT_OF_INDEXES.
        a.movSymbol(RAX, "h_win_tls_index");
        a.movImm(RCX, X64_TLS_OUT_OF_INDEXES);
        a.cmp(RAX, RCX);
        a.jcc(E, mainL);
        a.mov32(RCX, RAX);
        a.subImm(RSP, 0x20);  // 32B shadow space; RSP%16==0
        a.call("__imp_TlsGetValue");
        a.addImm(RSP, 0x20);
        a.test(RAX, RAX);
        a.jcc(NE, workerL);
        a.bind(mainL);
        // ---- main-thread panic: stderr + ExitProcess(101) ---------------
        // prefix
        a.movImm(RDI, 2);
        loadStrChars(a, RSI, data.panicPrefix);
        a.movImm(RDX, 7);
        a.call("h_rt_write");
        // message (saved at [rsp])
        a.mov(RSI, Mem::at(RSP, 0));
        a.mov(RDX, Mem::at(RSI, -8));
        a.movImm(RDI, 2);
        a.call("h_rt_write");
        // newline
        a.movImm(RDI, 2);
        loadStrChars(a, RSI, data.newline);
        a.movImm(RDX, 1);
        a.call("h_rt_write");
        a.movImm(RDI, 101);
        a.call("h_rt_exit");
        a.ud2();
        // ---- worker-thread panic: RAX = ThreadState*, no locks/heap -----
        a.bind(workerL);
        a.mov(RCX, Mem::at(RSP, 0));
        a.mov(Mem::at(RAX, X64_TS_ERROR), RCX);  // error = H string data ptr
        a.movImm(RCX, 1);
        a.mov(Mem::at(RAX, X64_TS_DONE), RCX);   // done = 1 (x86 TSO release)
        a.movImm(RAX, -1);
        a.xadd64(Mem::ripSym("h_gc_threads"), RAX);
        a.subImm(RSP, 0x20);
        a.movImm(RCX, 0);
        a.call("__imp_ExitThread");
        a.ud2();
    } else if (!hooks.panicHandler.empty()) {
        // User handler (SPEC §14.7): RDI is the message String (data pointer
        // with the length at [RDI-8], the normal H String representation).
        // Every panic - main thread or worker thread, explicit, assert,
        // bounds/div/OOM/atomic/sync - routes here; the default stderr/exit
        // path and the worker-capture path are not emitted at all.  The
        // handler is typed fn(String) -> Never; UD2 traps if it ever returns.
        a.bind("h_rt_panic");
        a.subImm(RSP, 8);  // entry RSP%16 == 8 -> 0 before the call
        a.call(hooks.panicHandler);
        a.ud2();
        a.ret();
    } else {
        a.bind("h_rt_panic");
        std::string workerL = a.newLabel("panic_worker");
        a.push(RDI);        // entry RSP%16 == 8 -> 0; saved msg at [rsp]
        a.subImm(RSP, 16);  // scratch slot for ARCH_GET_FS (alignment kept)
        a.movImm(RDI, X64_ARCH_GET_FS);
        a.mov(RSI, RSP);
        a.movImm(RAX, X64_SYS_ARCH_PRCTL);
        a.syscall();
        a.mov(R8, Mem::at(RSP, 0));  // FS base = ThreadState* or 0
        a.addImm(RSP, 16);           // RSP%16 == 0, [rsp] = msg
        a.test(R8, R8);
        a.jcc(NE, workerL);
        // ---- main-thread panic: stderr + exit_group(101) ---------------
        a.movImm(RDI, 2);
        loadStrChars(a, RSI, data.panicPrefix);
        a.movImm(RDX, 7);
        a.call("h_rt_write");
        a.mov(RSI, Mem::at(RSP, 0));
        a.mov(RDX, Mem::at(RSI, -8));
        a.movImm(RDI, 2);
        a.call("h_rt_write");
        a.movImm(RDI, 2);
        loadStrChars(a, RSI, data.newline);
        a.movImm(RDX, 1);
        a.call("h_rt_write");
        a.movImm(RDI, 101);
        a.call("h_rt_exit");
        a.ud2();
        // ---- worker-thread panic: R8 = ThreadState*, no locks/heap -----
        a.bind(workerL);
        a.mov(RAX, Mem::at(RSP, 0));
        a.mov(Mem::at(R8, X64_TS_ERROR), RAX);  // error = H string data ptr
        a.movImm(RAX, 1);
        a.mov(Mem::at(R8, X64_TS_DONE), RAX);   // done = 1 (x86 TSO release)
        a.lea(RDI, Mem::at(R8, X64_TS_DONE));
        a.movImm(RSI, X64_FUTEX_WAKE_PRIVATE);
        a.movImm(RDX, static_cast<uint64_t>(X64_INT_MAX));
        a.movImm(R10, 0);
        a.movImm(R8, 0);
        a.movImm(R9, 0);
        a.movImm(RAX, X64_SYS_FUTEX);
        a.syscall();
        // Worker panic path: drop the live-worker count before exiting.
        a.movImm(RAX, -1);
        a.xadd64(Mem::ripSym("h_gc_threads"), RAX);
        a.movImm(RDI, 0);
        a.movImm(RAX, X64_SYS_EXIT);
        a.syscall();
        a.ud2();
    }

    // ------------------------------------------------------------------
    // h_rt_panic_oob(): panic "array index out of bounds".
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_panic_oob");
        loadStrChars(a, RDI, data.msgOob);
        a.jmp("h_rt_panic");
    }

    // ------------------------------------------------------------------
    // h_rt_assert_fail(msg=RDI or 0): panic with msg or "assertion failed".
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_assert_fail");
        std::string have = a.newLabel("assert_have");
        a.test(RDI, RDI);
        a.jcc(NE, have);
        loadStrChars(a, RDI, data.msgAssert);
        a.bind(have);
        a.jmp("h_rt_panic");
    }

    // GC runtime + unified allocator (both targets; Linux also emits
    // h_rt_raw_alloc / h_rt_raw_free).  See src/x64_gc.hpp and
    // docs/GC_DESIGN_X64.md.
    emitX64GcRuntime(a, target);
    emitX64AllocRuntime(a, data, target, hooks);

    // ------------------------------------------------------------------
    // h_rt_i64_to_str(RDI=Int) -> RAX = new decimal String (handles
    // INT64_MIN and negative values; digits are extracted with unsigned
    // division on the two's-complement magnitude).
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_i64_to_str");
        std::string pos = a.newLabel("i2s_pos");
        std::string loop = a.newLabel("i2s_loop");
        std::string noSign = a.newLabel("i2s_nosign");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 96);  // RSP stays 16-byte aligned
        a.mov(R8, RDI);    // magnitude
        a.movImm(R9, 0);   // negative flag
        a.test(R8, R8);
        a.jcc(NS, pos);
        a.movImm(R9, 1);
        a.neg(R8);  // INT64_MIN stays 0x8000000000000000 as unsigned magnitude
        a.bind(pos);
        a.lea(R10, Mem::at(RBP, -48));  // one past the end of the digit buffer
        a.movImm(RCX, 10);
        a.bind(loop);
        a.mov(RAX, R8);
        a.xor_(RDX, RDX);
        a.div(RCX);  // unsigned divide: RAX = quotient, RDX = remainder
        a.addImm(RDX, 48);
        a.dec(R10);
        a.strb(RDX, Mem::at(R10, 0));
        a.mov(R8, RAX);
        a.test(R8, R8);
        a.jcc(NE, loop);
        a.test(R9, R9);
        a.jcc(E, noSign);
        a.dec(R10);
        a.movImm(RAX, 45);  // '-'
        a.strb(RAX, Mem::at(R10, 0));
        a.bind(noSign);
        a.lea(RAX, Mem::at(RBP, -48));
        a.sub(RAX, R10);  // length
        a.mov(Mem::at(RBP, -16), RAX);
        a.mov(Mem::at(RBP, -24), R10);  // digits start
        a.mov(RDI, RAX);
        a.addImm(RDI, 8);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, -32), RAX);  // base
        a.mov(RCX, Mem::at(RBP, -16));
        a.mov(Mem::at(RAX, 0), RCX);  // length header
        a.mov(RSI, Mem::at(RBP, -24));
        a.lea(RDI, Mem::at(RAX, 8));
        a.mov(RCX, Mem::at(RBP, -16));
        emitCopyBytes(a, RSI, RDI, RCX, RDX);
        a.mov(RAX, Mem::at(RBP, -32));
        a.addImm(RAX, 8);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_bool_to_str(RDI=0/1) -> RAX = static "true"/"false" String.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_bool_to_str");
        std::string isFalse = a.newLabel("bts_false");
        a.test(RDI, RDI);
        a.jcc(E, isFalse);
        loadStrChars(a, RAX, data.strTrue);
        a.ret();
        a.bind(isFalse);
        loadStrChars(a, RAX, data.strFalse);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_print_str(RDI=String) -> writes to stdout.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_print_str");
        a.mov(RSI, RDI);
        a.mov(RDX, Mem::at(RDI, -8));
        a.movImm(RDI, 1);
        a.jmp("h_rt_write");
    }

    // ------------------------------------------------------------------
    // h_rt_print_bool(RDI=0/1) -> writes "true"/"false" to stdout.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_print_bool");
        std::string isFalse = a.newLabel("pb_false");
        std::string go = a.newLabel("pb_go");
        a.test(RDI, RDI);
        a.jcc(E, isFalse);
        loadStrChars(a, RSI, data.strTrue);
        a.movImm(RDX, 4);
        a.jmp(go);
        a.bind(isFalse);
        loadStrChars(a, RSI, data.strFalse);
        a.movImm(RDX, 5);
        a.bind(go);
        a.movImm(RDI, 1);
        a.jmp("h_rt_write");
    }

    // ------------------------------------------------------------------
    // h_rt_str_len(RDI=String) -> RAX = [ptr-8].
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_str_len");
        a.mov(RAX, Mem::at(RDI, -8));
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_str_eq(RDI, RSI=String) -> RAX = 0/1 (byte equality).
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_str_eq");
        std::string neq = a.newLabel("eq_ne");
        std::string eq = a.newLabel("eq_eq");
        std::string loop = a.newLabel("eq_loop");
        a.mov(RDX, Mem::at(RDI, -8));
        a.mov(RAX, Mem::at(RSI, -8));
        a.cmp(RDX, RAX);
        a.jcc(NE, neq);
        a.mov(R8, RDI);
        a.mov(R9, RSI);
        a.test(RDX, RDX);
        a.jcc(E, eq);
        a.bind(loop);
        a.ldrb(RAX, Mem::at(R8, 0));
        a.ldrb(RCX, Mem::at(R9, 0));
        a.cmp(RAX, RCX);
        a.jcc(NE, neq);
        a.inc(R8);
        a.inc(R9);
        a.dec(RDX);
        a.jcc(NE, loop);
        a.bind(eq);
        a.movImm(RAX, 1);
        a.ret();
        a.bind(neq);
        a.movImm(RAX, 0);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_str_cmp(RDI, RSI=String) -> RAX = -1/0/1 (unsigned byte order,
    // shorter prefix sorts first).
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_str_cmp");
        std::string minOk = a.newLabel("cmp_minok");
        std::string loop = a.newLabel("cmp_loop");
        std::string lens = a.newLabel("cmp_lens");
        std::string lt = a.newLabel("cmp_lt");
        std::string gt = a.newLabel("cmp_gt");
        a.mov(RDX, Mem::at(RDI, -8));  // lenA
        a.mov(RCX, Mem::at(RSI, -8));  // lenB
        a.mov(R10, RDX);
        a.cmp(R10, RCX);
        a.jcc(BE, minOk);
        a.mov(R10, RCX);
        a.bind(minOk);
        a.mov(R8, RDI);
        a.mov(R9, RSI);
        a.test(R10, R10);
        a.jcc(E, lens);
        a.bind(loop);
        a.ldrb(RAX, Mem::at(R8, 0));
        a.ldrb(R11, Mem::at(R9, 0));
        a.cmp(RAX, R11);
        a.jcc(B, lt);
        a.jcc(A, gt);
        a.inc(R8);
        a.inc(R9);
        a.dec(R10);
        a.jcc(NE, loop);
        a.bind(lens);
        a.cmp(RDX, RCX);
        a.jcc(B, lt);
        a.jcc(A, gt);
        a.movImm(RAX, 0);
        a.ret();
        a.bind(lt);
        a.movImm(RAX, static_cast<uint64_t>(-1));
        a.ret();
        a.bind(gt);
        a.movImm(RAX, 1);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_str_from_buf(src=RDI, len=RSI) -> RAX = new String (copies len
    // bytes; handles overflow and OOM via h_rt_alloc / panic).
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_str_from_buf");
        std::string oom = a.newLabel("sfb_oom");
        std::string done = a.newLabel("sfb_done");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);  // RSP stays 16-byte aligned
        a.mov(Mem::at(RBP, -8), RDI);   // src
        a.mov(Mem::at(RBP, -16), RSI);  // len
        a.movImm(RAX, 0xFFFFFFFFFFFFFFF7ULL);  // UINT64_MAX - 8
        a.cmp(RSI, RAX);
        a.jcc(A, oom);
        a.lea(RDI, Mem::at(RSI, 8));
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, -24), RAX);  // base
        a.mov(RCX, Mem::at(RBP, -16));
        a.mov(Mem::at(RAX, 0), RCX);  // length header
        a.mov(RSI, Mem::at(RBP, -8));
        a.lea(RDI, Mem::at(RAX, 8));
        a.mov(RCX, Mem::at(RBP, -16));
        emitCopyBytes(a, RSI, RDI, RCX, RDX);
        a.mov(RAX, Mem::at(RBP, -24));
        a.addImm(RAX, 8);
        a.bind(done);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(oom);
        loadStrChars(a, RDI, data.msgOom);
        a.call("h_rt_panic");  // RSP is 16-byte aligned here
        a.ud2();
    }

    // ------------------------------------------------------------------
    // h_rt_str_concat(a=RDI, b=RSI) -> RAX = new String a+b.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_str_concat");
        std::string oom = a.newLabel("concat_oom");
        std::string done = a.newLabel("concat_done");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        a.mov(Mem::at(RBP, -8), RDI);   // a
        a.mov(Mem::at(RBP, -16), RSI);  // b
        a.mov(RAX, Mem::at(RDI, -8));
        a.mov(Mem::at(RBP, -24), RAX);  // lenA
        a.mov(RCX, Mem::at(RSI, -8));
        a.mov(Mem::at(RBP, -32), RCX);  // lenB
        a.add(RAX, RCX);
        a.jcc(B, oom);  // length sum overflow
        a.mov(Mem::at(RBP, -40), RAX);  // total
        a.mov(RDI, RAX);
        a.addImm(RDI, 8);
        a.cmp(RDI, RAX);
        a.jcc(BE, oom);  // +8 overflow
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, -48), RAX);  // base
        a.mov(RCX, Mem::at(RBP, -40));
        a.mov(Mem::at(RAX, 0), RCX);  // total length header
        // copy a
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RDI, RAX);
        a.addImm(RDI, 8);
        a.mov(RCX, Mem::at(RBP, -24));
        emitCopyBytes(a, RSI, RDI, RCX, RDX);
        // copy b at base+8+lenA
        a.mov(RDI, Mem::at(RBP, -48));
        a.addImm(RDI, 8);
        a.mov(R8, Mem::at(RBP, -24));
        a.add(RDI, R8);
        a.mov(RSI, Mem::at(RBP, -16));
        a.mov(RCX, Mem::at(RBP, -32));
        emitCopyBytes(a, RSI, RDI, RCX, RDX);
        a.mov(RAX, Mem::at(RBP, -48));
        a.addImm(RAX, 8);
        a.bind(done);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(oom);
        loadStrChars(a, RDI, data.msgOom);
        a.call("h_rt_panic");
        a.ud2();
    }

    // ------------------------------------------------------------------
    // h_rt_str_slice(s=RDI, start=RSI, end=RDX) -> new String.
    // Clamps start/end into [0, len] and start <= end (ARM64 semantics).
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_str_slice");
        std::string sOk = a.newLabel("slice_sok");
        std::string eOk = a.newLabel("slice_eok");
        std::string eClamped = a.newLabel("slice_eclamped");
        std::string startOk = a.newLabel("slice_startok");
        a.mov(R8, RDI);  // s
        a.mov(R9, Mem::at(R8, -8));  // len
        a.test(RSI, RSI);
        a.jcc(NS, sOk);
        a.movImm(RSI, 0);
        a.bind(sOk);
        a.test(RDX, RDX);
        a.jcc(NS, eOk);
        a.movImm(RDX, 0);
        a.bind(eOk);
        a.cmp(RDX, R9);
        a.jcc(LE, eClamped);
        a.mov(RDX, R9);
        a.bind(eClamped);
        a.cmp(RSI, RDX);
        a.jcc(LE, startOk);
        a.mov(RSI, RDX);
        a.bind(startOk);
        a.add(R8, RSI);  // src = s + clamped start
        a.mov(RAX, RDX);
        a.sub(RAX, RSI);  // new length = end - start
        a.mov(RDI, R8);
        a.mov(RSI, RAX);
        a.jmp("h_rt_str_from_buf");
    }

    // ------------------------------------------------------------------
    // h_rt_arr_new(capacity=RDI) -> RAX: [0]=len(0), [8]=cap, data at +16.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_arr_new");
        std::string oom = a.newLabel("arrnew_oom");
        a.mov(R8, RDI);
        a.movImm(RAX, kArrCapLimit);
        a.cmp(R8, RAX);
        a.jcc(A, oom);
        a.imul(RDI, R8, 8);
        a.addImm(RDI, 16);
        a.push(R8);
        a.call("h_rt_alloc");
        a.pop(R8);
        a.movImm(RDX, 0);
        a.mov(Mem::at(RAX, 0), RDX);  // len = 0
        a.mov(Mem::at(RAX, 8), R8);   // cap
        a.ret();
        a.bind(oom);
        loadStrChars(a, RDI, data.msgOom);
        a.jmp("h_rt_panic");
    }

    // ------------------------------------------------------------------
    // h_rt_arr_clone(arr=RDI) -> RAX = fresh Array with len/cap = arr.len and
    // all element slots copied. Used to give arrays H value semantics on
    // binding, assignment, return and element storage (elements are
    // primitives, so a shallow slot copy is a full value copy).
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_arr_clone");
        std::string loop = a.newLabel("aclone_loop");
        std::string done = a.newLabel("aclone_done");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        a.mov(Mem::at(RBP, -8), RDI);  // src
        a.mov(RCX, Mem::at(RDI, 0));   // len
        a.mov(Mem::at(RBP, -16), RCX);
        a.mov(RDI, RCX);
        a.call("h_rt_arr_new");
        a.mov(Mem::at(RBP, -24), RAX);  // dst
        a.mov(RCX, Mem::at(RBP, -16));
        a.mov(Mem::at(RAX, 0), RCX);  // dst.len = len
        a.mov(RSI, Mem::at(RBP, -8));
        a.addImm(RSI, 16);
        a.mov(RDI, RAX);
        a.addImm(RDI, 16);
        a.test(RCX, RCX);
        a.jcc(E, done);
        a.bind(loop);
        a.mov(RDX, Mem::at(RSI, 0));
        a.mov(Mem::at(RDI, 0), RDX);
        a.addImm(RSI, 8);
        a.addImm(RDI, 8);
        a.dec(RCX);
        a.jcc(NE, loop);
        a.bind(done);
        a.mov(RAX, Mem::at(RBP, -24));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_arr_push(arr=RDI, value bits=RSI) -> RAX = arr (possibly moved).
    // Fast path appends in place when len < cap; otherwise grows cap*2 (4
    // from zero), copies the old elements and appends the new value.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_arr_push");
        std::string fast = a.newLabel("push_fast");
        std::string zeroCap = a.newLabel("push_capzero");
        std::string capReady = a.newLabel("push_capready");
        std::string oom = a.newLabel("push_oom");
        a.mov(RCX, Mem::at(RDI, 0));  // len
        a.mov(RDX, Mem::at(RDI, 8));  // cap
        a.cmp(RCX, RDX);
        a.jcc(B, fast);
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        a.mov(Mem::at(RBP, -8), RDI);   // arr
        a.mov(Mem::at(RBP, -16), RSI);  // value
        a.mov(Mem::at(RBP, -24), RCX);  // len
        a.test(RDX, RDX);
        a.jcc(E, zeroCap);
        a.movImm(RAX, kPushCapLimit);
        a.cmp(RDX, RAX);
        a.jcc(A, oom);
        a.mov(R8, RDX);
        a.add(R8, R8);  // newcap = cap*2
        a.jmp(capReady);
        a.bind(zeroCap);
        a.movImm(R8, 4);
        a.bind(capReady);
        a.mov(Mem::at(RBP, -32), R8);  // newcap
        // Grow through h_rt_realloc: the default bump path allocates a new
        // block and copies min(old,new)-16 payload bytes; with a
        // #[global_allocator] the old custom block is released through the
        // dealloc hook after the copy (mirrors ARM64 h_rt_arr_push).
        a.mov(RSI, R8);
        a.shlImm(RSI, 3);   // newcap * 8
        a.addImm(RSI, 16);  // + [len, cap] header
        a.mov(RDI, Mem::at(RBP, -8));
        a.call("h_rt_realloc");
        a.mov(Mem::at(RBP, -40), RAX);  // newarr
        a.mov(R8, Mem::at(RBP, -40));
        a.mov(RDX, Mem::at(RBP, -32));
        a.mov(Mem::at(R8, 8), RDX);  // cap = newcap
        a.lea(R9, Mem::at(R8, 16));
        a.mov(RCX, Mem::at(RBP, -24));
        a.mov(RDX, Mem::at(RBP, -16));
        a.mov(Mem::indexed(R9, RCX, 8, 0), RDX);  // newarr[16 + 8*len] = value
        a.addImm(RCX, 1);
        a.mov(Mem::at(R8, 0), RCX);  // len = len+1
        a.mov(RAX, R8);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(oom);
        loadStrChars(a, RDI, data.msgOom);
        a.call("h_rt_panic");  // RSP aligned in the frame
        a.ud2();
        a.bind(fast);
        a.lea(R8, Mem::at(RDI, 16));
        a.mov(Mem::indexed(R8, RCX, 8, 0), RSI);
        a.addImm(RCX, 1);
        a.mov(Mem::at(RDI, 0), RCX);
        a.mov(RAX, RDI);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_arr_filled(value=RDI, count=RSI) -> RAX = new Array with count
    // copies of value. Negative count panics; huge counts panic in arr_new.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_arr_filled");
        std::string neg = a.newLabel("fill_neg");
        std::string loop = a.newLabel("fill_loop");
        std::string done = a.newLabel("fill_done");
        a.test(RSI, RSI);
        a.jcc(S, neg);
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        a.mov(Mem::at(RBP, -8), RDI);   // value
        a.mov(Mem::at(RBP, -16), RSI);  // count
        a.mov(RDI, RSI);
        a.call("h_rt_arr_new");
        a.mov(Mem::at(RBP, -24), RAX);  // arr
        a.mov(RCX, Mem::at(RBP, -16));
        a.mov(Mem::at(RAX, 0), RCX);  // len = count
        a.mov(RDI, RAX);
        a.addImm(RDI, 16);
        a.mov(RDX, Mem::at(RBP, -8));
        a.test(RCX, RCX);
        a.jcc(E, done);
        a.bind(loop);
        a.mov(Mem::at(RDI, 0), RDX);
        a.addImm(RDI, 8);
        a.dec(RCX);
        a.jcc(NE, loop);
        a.bind(done);
        a.mov(RAX, Mem::at(RBP, -24));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(neg);
        loadStrChars(a, RDI, data.msgFilled);
        a.jmp("h_rt_panic");
    }

    // ------------------------------------------------------------------
    // h_rt_str_parse_int(s=RDI) -> RAX = value; RDX = 0 on success, 1 on
    // failure (invalid syntax or signed 64-bit overflow). Mirrors the ARM64
    // parse: leading whitespace, optional sign, at least one digit, the whole
    // string must be consumed. Leaf helper (no calls / stack changes).
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_str_parse_int");
        std::string wsLoop = a.newLabel("pi_ws");
        std::string wsDone = a.newLabel("pi_wsdone");
        std::string wsAdv = a.newLabel("pi_wsadv");
        std::string afterSign = a.newLabel("pi_sign");
        std::string notMinus = a.newLabel("pi_notminus");
        std::string digLoop = a.newLabel("pi_dig");
        std::string digDone = a.newLabel("pi_digdone");
        std::string noEqCheck = a.newLabel("pi_noeq");
        std::string negPath = a.newLabel("pi_neg");
        std::string ok = a.newLabel("pi_ok");
        std::string fail = a.newLabel("pi_fail");
        a.mov(RSI, Mem::at(RDI, -8));  // len
        a.movImm(R8, 0);   // idx
        a.movImm(R9, 0);   // neg
        a.movImm(R10, 0);  // acc
        a.movImm(R11, 0);  // digit count
        // skip leading whitespace (space, \t \n \v \f \r)
        a.bind(wsLoop);
        a.cmp(R8, RSI);
        a.jcc(AE, fail);
        a.ldrb(RCX, Mem::indexed(RDI, R8, 1, 0));
        a.cmpImm(RCX, 32);
        a.jcc(E, wsAdv);
        a.cmpImm(RCX, 9);
        a.jcc(B, wsDone);
        a.cmpImm(RCX, 13);
        a.jcc(A, wsDone);
        a.bind(wsAdv);
        a.inc(R8);
        a.jmp(wsLoop);
        a.bind(wsDone);
        // optional sign
        a.cmpImm(RCX, 45);  // '-'
        a.jcc(NE, notMinus);
        a.movImm(R9, 1);
        a.inc(R8);
        a.jmp(afterSign);
        a.bind(notMinus);
        a.cmpImm(RCX, 43);  // '+'
        a.jcc(NE, afterSign);
        a.inc(R8);
        a.bind(afterSign);
        // digits
        a.bind(digLoop);
        a.cmp(R8, RSI);
        a.jcc(AE, digDone);
        a.ldrb(RCX, Mem::indexed(RDI, R8, 1, 0));
        a.subImm(RCX, 48);
        a.cmpImm(RCX, 9);
        a.jcc(A, digDone);
        // overflow check: acc > UINT64_MAX/10, or == and digit > 5
        a.movImm(RAX, 0x1999999999999999ULL);
        a.cmp(R10, RAX);
        a.jcc(A, fail);
        a.jcc(NE, noEqCheck);
        a.cmpImm(RCX, 5);
        a.jcc(A, fail);
        a.bind(noEqCheck);
        a.imulImm(R10, 10);
        a.add(R10, RCX);
        a.inc(R11);
        a.inc(R8);
        a.jmp(digLoop);
        a.bind(digDone);
        a.test(R11, R11);
        a.jcc(E, fail);
        a.cmp(R8, RSI);
        a.jcc(NE, fail);  // trailing characters
        a.test(R9, R9);
        a.jcc(NE, negPath);
        a.movImm(RAX, 0x7FFFFFFFFFFFFFFFULL);
        a.cmp(R10, RAX);
        a.jcc(A, fail);
        a.mov(RAX, R10);
        a.jmp(ok);
        a.bind(negPath);
        a.movImm(RAX, 0x8000000000000000ULL);
        a.cmp(R10, RAX);
        a.jcc(A, fail);
        a.mov(RAX, R10);
        a.neg(RAX);
        a.bind(ok);
        a.movImm(RDX, 0);
        a.ret();
        a.bind(fail);
        a.movImm(RAX, 0);
        a.movImm(RDX, 1);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_print_err_str(RDI=String) -> writes to stderr (fd=2).
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_print_err_str");
        a.mov(RSI, RDI);
        a.mov(RDX, Mem::at(RDI, -8));
        a.movImm(RDI, 2);
        a.jmp("h_rt_write");
    }

    // ------------------------------------------------------------------
    // h_rt_cstr_to_str(RDI=NUL-terminated bytes) -> RAX = new H String.
    // Leaf; tail-calls h_rt_str_from_buf (same stack alignment contract).
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_cstr_to_str");
        std::string loop = a.newLabel("cstr_loop");
        std::string done = a.newLabel("cstr_done");
        a.mov(R8, RDI);      // src
        a.movImm(RSI, 0);    // len
        a.bind(loop);
        a.ldrb(RAX, Mem::indexed(R8, RSI, 1, 0));
        a.test(RAX, RAX);
        a.jcc(E, done);
        a.inc(RSI);
        a.jmp(loop);
        a.bind(done);
        a.mov(RDI, R8);
        a.jmp("h_rt_str_from_buf");
    }

    // ------------------------------------------------------------------
    // h_rt_build_args() -> Array<String>: builds argv[0..argc-1] from the
    // argc/argv captured by _start into h_argc/h_argv.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_build_args");
        std::string loop = a.newLabel("args_loop");
        std::string done = a.newLabel("args_done");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
        // On Windows the process argv is captured lazily from GetCommandLineW
        // through shell32 CommandLineToArgvW into h_argc/h_argv (UTF-8).
        if (target == X64Target::Windows) a.call("h_rt_win_init_args");
        a.movSymbol(R8, "h_argc");
        a.mov(Mem::at(RBP, -8), R8);    // argc
        a.movSymbol(R9, "h_argv");
        a.mov(Mem::at(RBP, -16), R9);   // argv
        a.mov(RDI, R8);
        a.call("h_rt_arr_new");
        a.mov(Mem::at(RBP, -24), RAX);  // array
        a.movImm(RAX, 0);
        a.mov(Mem::at(RBP, -32), RAX);  // idx = 0
        a.bind(loop);
        a.mov(R8, Mem::at(RBP, -32));
        a.mov(R9, Mem::at(RBP, -8));
        a.cmp(R8, R9);
        a.jcc(AE, done);
        a.mov(R10, Mem::at(RBP, -16));
        a.mov(RDI, Mem::indexed(R10, R8, 8, 0));
        a.call("h_rt_cstr_to_str");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, -24));
        a.call("h_rt_arr_push");
        a.mov(Mem::at(RBP, -24), RAX);
        a.mov(R8, Mem::at(RBP, -32));
        a.inc(R8);
        a.mov(Mem::at(RBP, -32), R8);
        a.jmp(loop);
        a.bind(done);
        a.mov(RAX, Mem::at(RBP, -24));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_format_args(RDI=fmt String, RSI=Array<String> args) -> String.
    // Runtime counterpart of h::format for non-literal format strings:
    //   {{ -> '{', }} -> '}', {} -> next argument string.
    // Mirrors the ARM64 runtime parser, including panic diagnostics for
    // unmatched braces and argument-count mismatches.
    // ------------------------------------------------------------------
    {
        std::string emptyStr = a.addString("");
        a.bind("h_rt_format_args");
        std::string loop = a.newLabel("fmt_loop");
        std::string openB = a.newLabel("fmt_open");
        std::string closeB = a.newLabel("fmt_close");
        std::string litScan = a.newLabel("fmt_litscan");
        std::string litDone = a.newLabel("fmt_litdone");
        std::string openLit = a.newLabel("fmt_openlit");
        std::string done = a.newLabel("fmt_done");
        std::string notEnough = a.newLabel("fmt_notenough");
        std::string tooMany = a.newLabel("fmt_toomany");
        std::string unmatchedOpen = a.newLabel("fmt_uopen");
        std::string unmatchedClose = a.newLabel("fmt_ucls");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        a.mov(Mem::at(RBP, -8), RDI);   // fmt
        a.mov(Mem::at(RBP, -16), RSI);  // args array
        a.mov(R8, Mem::at(RDI, -8));    // fmt.len
        a.mov(Mem::at(RBP, -24), R8);   // len
        a.movImm(RAX, 0);
        a.mov(Mem::at(RBP, -32), RAX);  // i = 0
        a.mov(Mem::at(RBP, -40), RAX);  // argi = 0
        loadStrChars(a, RAX, emptyStr);
        a.mov(Mem::at(RBP, -48), RAX);  // acc = ""

        auto concatToAcc = [&]() {
            // RAX = string to append to acc.
            a.mov(RSI, RAX);
            a.mov(RDI, Mem::at(RBP, -48));
            a.call("h_rt_str_concat");
            a.mov(Mem::at(RBP, -48), RAX);
        };

        a.bind(loop);
        a.mov(R8, Mem::at(RBP, -32));   // i
        a.mov(R9, Mem::at(RBP, -24));   // len
        a.cmp(R8, R9);
        a.jcc(AE, done);
        a.mov(R10, Mem::at(RBP, -8));   // fmt
        a.ldrb(RAX, Mem::indexed(R10, R8, 1, 0));
        a.cmpImm(RAX, 123);             // '{'
        a.jcc(E, openB);
        a.cmpImm(RAX, 125);             // '}'
        a.jcc(E, closeB);
        // Literal run: scan j from i until '{', '}' or end.
        a.mov(R8, Mem::at(RBP, -32));
        a.mov(Mem::at(RBP, -56), R8);   // j = i
        a.bind(litScan);
        a.mov(R8, Mem::at(RBP, -56));   // j
        a.mov(R9, Mem::at(RBP, -24));   // len
        a.cmp(R8, R9);
        a.jcc(AE, litDone);
        a.mov(R10, Mem::at(RBP, -8));
        a.ldrb(RAX, Mem::indexed(R10, R8, 1, 0));
        a.cmpImm(RAX, 123);
        a.jcc(E, litDone);
        a.cmpImm(RAX, 125);
        a.jcc(E, litDone);
        a.addImm(R8, 1);
        a.mov(Mem::at(RBP, -56), R8);
        a.jmp(litScan);
        a.bind(litDone);
        a.mov(R8, Mem::at(RBP, -32));   // i
        a.mov(R9, Mem::at(RBP, -56));   // j
        a.cmp(R8, R9);
        a.jcc(GE, loop);                // empty run (defensive)
        a.mov(RDI, Mem::at(RBP, -8));
        a.mov(RSI, R8);
        a.mov(RDX, R9);
        a.call("h_rt_str_slice");
        concatToAcc();
        a.mov(R8, Mem::at(RBP, -56));
        a.mov(Mem::at(RBP, -32), R8);   // i = j
        a.jmp(loop);

        a.bind(openB);
        a.mov(R8, Mem::at(RBP, -32));
        a.addImm(R8, 1);                // j = i + 1
        a.mov(Mem::at(RBP, -56), R8);
        a.mov(R9, Mem::at(RBP, -24));
        a.cmp(R8, R9);
        a.jcc(AE, unmatchedOpen);
        a.mov(R10, Mem::at(RBP, -8));
        a.ldrb(RAX, Mem::indexed(R10, R8, 1, 0));
        a.cmpImm(RAX, 123);
        a.jcc(E, openLit);
        a.cmpImm(RAX, 125);
        a.jcc(NE, unmatchedOpen);
        // Placeholder {}: fetch args[argi].
        a.mov(R8, Mem::at(RBP, -40));   // argi
        a.mov(R9, Mem::at(RBP, -16));   // args array
        a.mov(R10, Mem::at(R9, 0));     // args.len
        a.cmp(R8, R10);
        a.jcc(AE, notEnough);
        a.mov(RAX, Mem::indexed(R9, R8, 8, 16));
        concatToAcc();
        a.mov(R8, Mem::at(RBP, -40));
        a.addImm(R8, 1);
        a.mov(Mem::at(RBP, -40), R8);   // argi++
        a.mov(R8, Mem::at(RBP, -32));
        a.addImm(R8, 2);
        a.mov(Mem::at(RBP, -32), R8);   // i += 2
        a.jmp(loop);

        a.bind(openLit);
        // "{{": emit the second '{' (slice j..j+1) and advance past both.
        a.mov(RDI, Mem::at(RBP, -8));
        a.mov(RSI, Mem::at(RBP, -56));
        a.mov(RDX, Mem::at(RBP, -56));
        a.addImm(RDX, 1);
        a.call("h_rt_str_slice");
        concatToAcc();
        a.mov(R8, Mem::at(RBP, -56));
        a.addImm(R8, 1);
        a.mov(Mem::at(RBP, -32), R8);
        a.jmp(loop);

        a.bind(closeB);
        a.mov(R8, Mem::at(RBP, -32));
        a.addImm(R8, 1);
        a.mov(Mem::at(RBP, -56), R8);
        a.mov(R9, Mem::at(RBP, -24));
        a.cmp(R8, R9);
        a.jcc(AE, unmatchedClose);
        a.mov(R10, Mem::at(RBP, -8));
        a.ldrb(RAX, Mem::indexed(R10, R8, 1, 0));
        a.cmpImm(RAX, 125);
        a.jcc(NE, unmatchedClose);
        // "}}": emit the second '}'.
        a.mov(RDI, Mem::at(RBP, -8));
        a.mov(RSI, Mem::at(RBP, -56));
        a.mov(RDX, Mem::at(RBP, -56));
        a.addImm(RDX, 1);
        a.call("h_rt_str_slice");
        concatToAcc();
        a.mov(R8, Mem::at(RBP, -56));
        a.addImm(R8, 1);
        a.mov(Mem::at(RBP, -32), R8);
        a.jmp(loop);

        a.bind(done);
        a.mov(R8, Mem::at(RBP, -40));   // argi
        a.mov(R9, Mem::at(RBP, -16));
        a.mov(R10, Mem::at(R9, 0));     // args.len
        a.cmp(R8, R10);
        a.jcc(NE, tooMany);
        a.mov(RAX, Mem::at(RBP, -48));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();

        auto emitFmtPanic = [&](const std::string& label, const std::string& msg) {
            a.bind(label);
            loadStrChars(a, RDI, msg);
            a.call("h_rt_panic");
            a.ud2();
        };
        emitFmtPanic(notEnough, data.msgFmtNotEnough);
        emitFmtPanic(tooMany, data.msgFmtTooMany);
        emitFmtPanic(unmatchedOpen, data.msgFmtUnmatchedOpen);
        emitFmtPanic(unmatchedClose, data.msgFmtUnmatchedClose);
    }

    // ------------------------------------------------------------------
    // h_rt_str_trim(RDI=String) -> new String with ASCII whitespace
    // (0x20 and 0x09..0x0D) removed from both ends.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_str_trim");
        std::string l1 = a.newLabel("trim_l1");
        std::string a1 = a.newLabel("trim_a1");
        std::string d1 = a.newLabel("trim_d1");
        std::string l2 = a.newLabel("trim_l2");
        std::string dec2 = a.newLabel("trim_dec2");
        std::string d2 = a.newLabel("trim_d2");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        a.mov(Mem::at(RBP, -8), RDI);   // s
        a.mov(R8, Mem::at(RDI, -8));
        a.mov(Mem::at(RBP, -16), R8);   // b = len
        a.movImm(RAX, 0);
        a.mov(Mem::at(RBP, -24), RAX);  // a = 0
        a.bind(l1);
        a.mov(R8, Mem::at(RBP, -24));   // a
        a.mov(R9, Mem::at(RBP, -16));   // b
        a.cmp(R8, R9);
        a.jcc(GE, d1);
        a.mov(R10, Mem::at(RBP, -8));
        a.ldrb(RAX, Mem::indexed(R10, R8, 1, 0));
        a.cmpImm(RAX, 32);
        a.jcc(E, a1);
        a.cmpImm(RAX, 9);
        a.jcc(B, d1);
        a.cmpImm(RAX, 13);
        a.jcc(A, d1);
        a.bind(a1);
        a.addImm(R8, 1);
        a.mov(Mem::at(RBP, -24), R8);
        a.jmp(l1);
        a.bind(d1);
        a.bind(l2);
        a.mov(R8, Mem::at(RBP, -16));   // b
        a.mov(R9, Mem::at(RBP, -24));   // a
        a.cmp(R8, R9);
        a.jcc(LE, d2);
        a.mov(R10, Mem::at(RBP, -8));
        a.mov(R11, R8);
        a.subImm(R11, 1);
        a.ldrb(RAX, Mem::indexed(R10, R11, 1, 0));
        a.cmpImm(RAX, 32);
        a.jcc(E, dec2);
        a.cmpImm(RAX, 9);
        a.jcc(B, d2);
        a.cmpImm(RAX, 13);
        a.jcc(A, d2);
        a.bind(dec2);
        a.subImm(R8, 1);
        a.mov(Mem::at(RBP, -16), R8);
        a.jmp(l2);
        a.bind(d2);
        a.mov(R8, Mem::at(RBP, -16));
        a.mov(R9, Mem::at(RBP, -24));
        a.sub(R8, R9);                  // new length = b - a
        a.mov(RDI, Mem::at(RBP, -8));
        a.add(RDI, R9);                 // src = s + a
        a.mov(RSI, R8);
        a.call("h_rt_str_from_buf");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_str_to_upper / h_rt_str_to_lower(RDI=String) -> new String with
    // ASCII a-z / A-Z case folded (matches the ARM64 runtime).
    // ------------------------------------------------------------------
    for (int upper = 1; upper >= 0; --upper) {
        std::string loop = a.newLabel(upper ? "up_loop" : "lo_loop");
        std::string skip = a.newLabel(upper ? "up_skip" : "lo_skip");
        std::string done = a.newLabel(upper ? "up_done" : "lo_done");
        a.bind(upper ? "h_rt_str_to_upper" : "h_rt_str_to_lower");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 32);
        a.mov(Mem::at(RBP, -8), RDI);   // s
        a.mov(R8, Mem::at(RDI, -8));
        a.mov(Mem::at(RBP, -16), R8);   // len
        a.mov(RSI, R8);
        a.call("h_rt_str_from_buf");    // RDI = s still
        a.mov(Mem::at(RBP, -24), RAX);  // dst
        a.movImm(RAX, 0);
        a.mov(Mem::at(RBP, -32), RAX);  // i = 0
        a.bind(loop);
        a.mov(R8, Mem::at(RBP, -32));   // i
        a.mov(R9, Mem::at(RBP, -16));   // len
        a.cmp(R8, R9);
        a.jcc(AE, done);
        a.mov(R10, Mem::at(RBP, -24));
        a.add(R10, R8);
        a.ldrb(RAX, Mem::at(R10, 0));
        if (upper) {
            a.cmpImm(RAX, 97);
            a.jcc(B, skip);
            a.cmpImm(RAX, 122);
            a.jcc(A, skip);
            a.subImm(RAX, 32);
        } else {
            a.cmpImm(RAX, 65);
            a.jcc(B, skip);
            a.cmpImm(RAX, 90);
            a.jcc(A, skip);
            a.addImm(RAX, 32);
        }
        a.bind(skip);
        a.strb(RAX, Mem::at(R10, 0));
        a.addImm(R8, 1);
        a.mov(Mem::at(RBP, -32), R8);
        a.jmp(loop);
        a.bind(done);
        a.mov(RAX, Mem::at(RBP, -24));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_str_contains(RDI=s, RSI=sub) -> 0/1 (byte substring; empty sub
    // is always contained). Leaf.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_str_contains");
        std::string outer = a.newLabel("sc_outer");
        std::string inner = a.newLabel("sc_inner");
        std::string nextI = a.newLabel("sc_nexti");
        std::string found = a.newLabel("sc_found");
        std::string notFound = a.newLabel("sc_notfound");
        a.mov(RDX, Mem::at(RDI, -8));   // slen
        a.mov(RCX, Mem::at(RSI, -8));   // sublen
        a.test(RCX, RCX);
        a.jcc(E, found);
        a.cmp(RCX, RDX);
        a.jcc(A, notFound);             // sublen > slen
        a.mov(R8, RDX);
        a.sub(R8, RCX);                 // limit = slen - sublen
        a.movImm(R9, 0);                // i
        a.bind(outer);
        a.cmp(R9, R8);
        a.jcc(A, notFound);
        a.movImm(R10, 0);               // j
        a.bind(inner);
        a.cmp(R10, RCX);
        a.jcc(AE, found);
        a.mov(R11, R9);
        a.add(R11, R10);
        a.ldrb(RAX, Mem::indexed(RDI, R11, 1, 0));
        a.ldrb(R11, Mem::indexed(RSI, R10, 1, 0));
        a.cmp(RAX, R11);
        a.jcc(NE, nextI);
        a.addImm(R10, 1);
        a.jmp(inner);
        a.bind(nextI);
        a.addImm(R9, 1);
        a.jmp(outer);
        a.bind(found);
        a.movImm(RAX, 1);
        a.ret();
        a.bind(notFound);
        a.movImm(RAX, 0);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_str_starts_with / h_rt_str_ends_with(RDI=s, RSI=affix) -> 0/1.
    // Leaf helpers (byte prefix/suffix).
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_str_starts_with");
        std::string l1 = a.newLabel("sw_loop");
        std::string t1 = a.newLabel("sw_true");
        std::string f1 = a.newLabel("sw_false");
        a.mov(RDX, Mem::at(RDI, -8));   // slen
        a.mov(RCX, Mem::at(RSI, -8));   // plen
        a.cmp(RCX, RDX);
        a.jcc(A, f1);
        a.movImm(R8, 0);
        a.bind(l1);
        a.cmp(R8, RCX);
        a.jcc(AE, t1);
        a.ldrb(RAX, Mem::indexed(RDI, R8, 1, 0));
        a.ldrb(R9, Mem::indexed(RSI, R8, 1, 0));
        a.cmp(RAX, R9);
        a.jcc(NE, f1);
        a.addImm(R8, 1);
        a.jmp(l1);
        a.bind(t1);
        a.movImm(RAX, 1);
        a.ret();
        a.bind(f1);
        a.movImm(RAX, 0);
        a.ret();
    }
    {
        a.bind("h_rt_str_ends_with");
        std::string l2 = a.newLabel("ew_loop");
        std::string t2 = a.newLabel("ew_true");
        std::string f2 = a.newLabel("ew_false");
        a.mov(RDX, Mem::at(RDI, -8));   // slen
        a.mov(RCX, Mem::at(RSI, -8));   // suflen
        a.cmp(RDX, RCX);
        a.jcc(B, f2);                   // slen < suflen
        a.mov(R10, RDX);
        a.sub(R10, RCX);                // offset = slen - suflen
        a.movImm(R8, 0);                // i
        a.bind(l2);
        a.cmp(R8, RCX);
        a.jcc(AE, t2);
        a.mov(R9, R10);
        a.add(R9, R8);
        a.ldrb(RAX, Mem::indexed(RDI, R9, 1, 0));
        a.ldrb(R9, Mem::indexed(RSI, R8, 1, 0));
        a.cmp(RAX, R9);
        a.jcc(NE, f2);
        a.addImm(R8, 1);
        a.jmp(l2);
        a.bind(t2);
        a.movImm(RAX, 1);
        a.ret();
        a.bind(f2);
        a.movImm(RAX, 0);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_float_to_str(RDI=double bits) -> new String.
    // Exact glibc "%.15g" formatting (15 significant decimal digits,
    // round-half-to-even, shortest trailing-zero-stripped form).  Port of
    // the ARM64 algorithm in native_rt_float.cpp: unpack the double into
    // m * 2^e, build the exact integer M in 32-bit limbs (multiply by 5^f or
    // shift left), extract base-10^9 chunks, produce decimal digits, round
    // to 15 significant digits and format.  Sign is preserved for zero,
    // infinity and NaN ("-0", "-inf", "-nan").
    // ------------------------------------------------------------------
    {
        const int O_SIGN = -48, O_M = -56, O_F = -64, O_SHIFT = -72, O_EXP = -80,
                  O_FRAC = -88, O_TOP = -96, O_D = -112, O_MSD = -120,
                  O_K = -128, O_ND = -136, O_LEN = -144;
        const int LIMBS_OFF = -1024, CHUNKS_OFF = -1792, DIGITS_OFF = -2600,
                  OUT_OFF = -2632, FRAME = 2656;
        auto msl = [&](int off) { return Mem::at(RBP, off); };
        a.bind("h_rt_float_to_str");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, FRAME);
        a.mov(msl(-8), RBX);
        a.mov(msl(-16), R12);
        a.mov(msl(-24), R13);
        a.mov(msl(-32), R14);
        a.mov(msl(-40), R15);
        a.lea(R12, Mem::at(RBP, LIMBS_OFF));
        a.lea(R13, Mem::at(RBP, CHUNKS_OFF));
        a.lea(R14, Mem::at(RBP, DIGITS_OFF));
        a.lea(R15, Mem::at(RBP, OUT_OFF));

        std::string lFinite = a.newLabel("f2s_finite");
        std::string lInf = a.newLabel("f2s_inf");
        std::string lNan = a.newLabel("f2s_nan");
        std::string lZero = a.newLabel("f2s_zero");
        std::string lNormal = a.newLabel("f2s_normal");
        std::string lSub = a.newLabel("f2s_sub");
        std::string lUnpacked = a.newLabel("f2s_unpacked");
        std::string lNegE = a.newLabel("f2s_nege");
        std::string lShiftChk = a.newLabel("f2s_shiftchk");
        std::string lExtract = a.newLabel("f2s_extract");
        std::string lMsLoop = a.newLabel("f2s_msloop");
        std::string lMsDone = a.newLabel("f2s_msdone");
        std::string lFillChunk = a.newLabel("f2s_fillchunk");
        std::string lFillCntOk = a.newLabel("f2s_fillcntok");
        std::string lFillDigit = a.newLabel("f2s_filldigit");
        std::string lFillNext = a.newLabel("f2s_fillnext");
        std::string lFillDone = a.newLabel("f2s_filldone");
        std::string lNdOk = a.newLabel("f2s_ndok");
        std::string lRoundDone = a.newLabel("f2s_rounddone");
        std::string lRestLoop = a.newLabel("f2s_restloop");
        std::string lRestNone = a.newLabel("f2s_restnone");
        std::string lDoRoundUp = a.newLabel("f2s_doroundup");
        std::string lCarryLoop = a.newLabel("f2s_carryloop");
        std::string lCarryInc = a.newLabel("f2s_carryinc");
        std::string lCarryAllNine = a.newLabel("f2s_carryallnine");
        std::string lZeroD = a.newLabel("f2s_zerod");
        std::string lNoMinus = a.newLabel("f2s_nominus");
        std::string lSci = a.newLabel("f2s_sci");
        std::string lFixedNeg = a.newLabel("f2s_fixedneg");
        std::string lIntLoop = a.newLabel("f2s_intloop");
        std::string lIntDone = a.newLabel("f2s_intdone");
        std::string lFracScan = a.newLabel("f2s_fracscan");
        std::string lFracScanDone = a.newLabel("f2s_fracscandone");
        std::string lFracNext = a.newLabel("f2s_fracnext");
        std::string lFracOut = a.newLabel("f2s_fracout");
        std::string lZeroLoop = a.newLabel("f2s_zeroloop");
        std::string lZeroDone = a.newLabel("f2s_zerodone");
        std::string lNegLast = a.newLabel("f2s_neglast");
        std::string lNegLastDone = a.newLabel("f2s_neglastdone");
        std::string lNegLastNext = a.newLabel("f2s_neglastnext");
        std::string lNegOut = a.newLabel("f2s_negout");
        std::string lSciLastLoop = a.newLabel("f2s_scilast");
        std::string lSciLastDone = a.newLabel("f2s_scilastdone");
        std::string lSciNext = a.newLabel("f2s_scinext");
        std::string lSciExp = a.newLabel("f2s_sciexp");
        std::string lSciExpDigits = a.newLabel("f2s_sciexpdigits");
        std::string lSciPos = a.newLabel("f2s_scipos");
        std::string lSciFrac = a.newLabel("f2s_scifrac");
        std::string lSciTwo = a.newLabel("f2s_scitwo");
        std::string lTail = a.newLabel("f2s_tail");
        std::string lCopy = a.newLabel("f2s_copy");
        std::string lCopyDone = a.newLabel("f2s_copydone");

        // ---- unpack / classify ----
        a.mov(R8, RDI);
        a.mov(R9, R8);
        a.shrImm(R9, 63);
        a.mov(msl(O_SIGN), R9);
        a.shlImm(R8, 1);
        a.shrImm(R8, 1);  // abs bits
        a.mov(R9, R8);
        a.shrImm(R9, 52);  // expField
        a.mov(msl(O_EXP), R9);
        a.movImm(R10, 0x000FFFFFFFFFFFFFULL);
        a.mov(R11, R8);
        a.and_(R11, R10);  // frac
        a.mov(msl(O_FRAC), R11);
        a.cmpImm(R9, 0x7FF);
        a.jcc(NE, lFinite);
        a.test(R11, R11);
        a.jcc(E, lInf);
        a.jmp(lNan);

        a.bind(lFinite);
        a.test(R9, R9);
        a.jcc(NE, lNormal);
        a.test(R11, R11);
        a.jcc(NE, lSub);
        a.jmp(lZero);

        a.bind(lSub);
        a.mov(msl(O_M), R11);
        a.movImm(R8, 1074);
        a.mov(msl(O_F), R8);
        a.movImm(R8, 0);
        a.mov(msl(O_SHIFT), R8);
        a.jmp(lUnpacked);

        a.bind(lNormal);
        a.movImm(R8, 1ULL << 52);
        a.or_(R11, R8);
        a.mov(msl(O_M), R11);
        a.mov(R8, R9);
        a.subImm(R8, 1075);  // e = expField - 1075
        a.test(R8, R8);
        a.jcc(S, lNegE);
        a.movImm(R9, 0);
        a.mov(msl(O_F), R9);
        a.mov(msl(O_SHIFT), R8);
        a.jmp(lUnpacked);
        a.bind(lNegE);
        a.neg(R8);
        a.mov(msl(O_F), R8);
        a.movImm(R8, 0);
        a.mov(msl(O_SHIFT), R8);

        // ---- limbs = m (2 x 32-bit), rest zero ----
        a.bind(lUnpacked);
        a.mov(R8, msl(O_M));
        a.mov32(R9, R8);
        a.mov(Mem::at(R12, 0), R9);
        a.shrImm(R8, 32);
        a.mov(Mem::at(R12, 8), R8);
        a.movImm(R8, 2);
        a.movImm(R9, 0);
        std::string lZLimb = a.newLabel("f2s_zlimb");
        std::string lZDone = a.newLabel("f2s_zlimbdone");
        a.bind(lZLimb);
        a.cmpImm(R8, 96);
        a.jcc(AE, lZDone);
        a.mov(Mem::indexed(R12, R8, 8, 0), R9);
        a.inc(R8);
        a.jmp(lZLimb);
        a.bind(lZDone);

        // multiply all 96 limbs by R9 (small value)
        auto emitMulSmall = [&]() {
            std::string loop = a.newLabel("f2s_ms");
            a.movImm(R10, 0);
            a.movImm(R11, 0);
            a.bind(loop);
            a.mov(RAX, Mem::indexed(R12, R10, 8, 0));
            a.imul(RAX, R9);
            a.add(RAX, R11);
            a.mov32(RDX, RAX);
            a.mov(Mem::indexed(R12, R10, 8, 0), RDX);
            a.shrImm(RAX, 32);
            a.mov(R11, RAX);
            a.inc(R10);
            a.cmpImm(R10, 96);
            a.jcc(B, loop);
        };

        a.mov(R8, msl(O_F));
        a.test(R8, R8);
        a.jcc(E, lShiftChk);
        std::string lM13 = a.newLabel("f2s_m13");
        std::string lM1 = a.newLabel("f2s_m1");
        std::string lMulDone = a.newLabel("f2s_muldone");
        a.bind(lM13);
        a.cmpImm(R8, 13);
        a.jcc(L, lM1);
        a.movImm(R9, 1220703125ULL);  // 5^13
        emitMulSmall();
        a.subImm(R8, 13);
        a.jmp(lM13);
        a.bind(lM1);
        a.test(R8, R8);
        a.jcc(E, lMulDone);
        a.movImm(R9, 5);
        emitMulSmall();
        a.dec(R8);
        a.jmp(lM1);
        a.bind(lMulDone);
        a.jmp(lExtract);

        // M = m << shift (shift >= 0)
        a.bind(lShiftChk);
        a.mov(R8, msl(O_SHIFT));
        a.test(R8, R8);
        a.jcc(E, lExtract);
        a.mov(R9, R8);
        a.shrImm(R9, 5);  // word shift
        a.movImm(R10, 31);
        a.and_(R10, R8);  // bit shift
        a.movImm(R11, 95);  // i
        std::string lShiftLoop = a.newLabel("f2s_shift");
        std::string lNoSrc = a.newLabel("f2s_nosrc");
        std::string lStoreV = a.newLabel("f2s_storev");
        a.bind(lShiftLoop);
        a.mov(RSI, R11);
        a.sub(RSI, R9);  // src = i - ws
        a.test(RSI, RSI);
        a.jcc(S, lNoSrc);
        a.mov(RAX, Mem::indexed(R12, RSI, 8, 0));
        a.mov(RCX, R10);
        a.shlCl(RAX);
        a.test(R10, R10);
        a.jcc(E, lStoreV);
        a.test(RSI, RSI);
        a.jcc(E, lStoreV);
        a.mov(RDI, RSI);
        a.dec(RDI);
        a.mov(RDX, Mem::indexed(R12, RDI, 8, 0));
        a.movImm(RCX, 32);
        a.sub(RCX, R10);
        a.shrCl(RDX);
        a.or_(RAX, RDX);
        a.jmp(lStoreV);
        a.bind(lNoSrc);
        a.movImm(RAX, 0);
        a.bind(lStoreV);
        a.mov32(RAX, RAX);
        a.mov(Mem::indexed(R12, R11, 8, 0), RAX);
        a.test(R11, R11);
        a.jcc(E, lExtract);
        a.dec(R11);
        a.jmp(lShiftLoop);

        // ---- extract base-10^9 chunks ----
        a.bind(lExtract);
        a.movImm(R11, 96);
        std::string lFindTop = a.newLabel("f2s_top");
        std::string lTopDone = a.newLabel("f2s_topdone");
        a.bind(lFindTop);
        a.test(R11, R11);
        a.jcc(E, lTopDone);
        a.mov(RSI, R11);
        a.dec(RSI);
        a.mov(RAX, Mem::indexed(R12, RSI, 8, 0));
        a.test(RAX, RAX);
        a.jcc(NE, lTopDone);
        a.dec(R11);
        a.jmp(lFindTop);
        a.bind(lTopDone);
        a.mov(msl(O_TOP), R11);
        a.movImm(RBX, 0);  // C
        a.movImm(R9, 1000000000ULL);
        std::string lDivChunk = a.newLabel("f2s_divchunk");
        std::string lDivLimb = a.newLabel("f2s_divlimb");
        std::string lDivLimbDone = a.newLabel("f2s_divlimbdone");
        std::string lShrinkTop = a.newLabel("f2s_shrink");
        std::string lExtractDone = a.newLabel("f2s_extractdone");
        a.bind(lDivChunk);
        a.xor_(RDI, RDI);  // rem
        a.mov(R11, msl(O_TOP));
        a.dec(R11);
        a.bind(lDivLimb);
        a.mov(R8, RDI);
        a.shlImm(R8, 32);
        a.mov(R10, Mem::indexed(R12, R11, 8, 0));
        a.or_(R8, R10);
        a.mov(RAX, R8);
        a.xor_(RDX, RDX);
        a.div(R9);
        a.mov(Mem::indexed(R12, R11, 8, 0), RAX);
        a.mov(RDI, RDX);
        a.test(R11, R11);
        a.jcc(E, lDivLimbDone);
        a.dec(R11);
        a.jmp(lDivLimb);
        a.bind(lDivLimbDone);
        a.mov(Mem::indexed(R13, RBX, 8, 0), RDI);
        a.inc(RBX);
        a.bind(lShrinkTop);
        a.mov(R11, msl(O_TOP));
        a.test(R11, R11);
        a.jcc(E, lExtractDone);
        a.dec(R11);
        a.mov(RAX, Mem::indexed(R12, R11, 8, 0));
        a.test(RAX, RAX);
        a.jcc(NE, lDivChunk);
        a.mov(msl(O_TOP), R11);
        a.jmp(lShrinkTop);
        a.bind(lExtractDone);

        // ---- decimal digits, most significant first ----
        a.mov(R8, RBX);
        a.dec(R8);
        a.mov(R10, Mem::indexed(R13, R8, 8, 0));  // ms chunk
        a.movImm(R11, 1);                         // msDigits
        a.movImm(R9, 10);
        a.bind(lMsLoop);
        a.cmpImm(R10, 10);
        a.jcc(L, lMsDone);
        a.mov(RAX, R10);
        a.xor_(RDX, RDX);
        a.div(R9);
        a.mov(R10, RAX);
        a.inc(R11);
        a.jmp(lMsLoop);
        a.bind(lMsDone);
        a.mov(msl(O_MSD), R11);
        a.mov(R8, RBX);
        a.dec(R8);
        a.imulImm(R8, 9);
        a.add(R8, R11);
        a.mov(msl(O_D), R8);

        a.movImm(R9, 0);  // j
        a.movImm(RSI, 10);
        a.bind(lFillChunk);
        a.cmp(R9, RBX);
        a.jcc(AE, lFillDone);
        a.mov(R10, Mem::indexed(R13, R9, 8, 0));  // val
        a.movImm(R11, 9);                         // cnt
        a.mov(RCX, R9);
        a.inc(RCX);
        a.cmp(RCX, RBX);
        a.jcc(NE, lFillCntOk);
        a.mov(R11, msl(O_MSD));
        a.bind(lFillCntOk);
        a.movImm(RDI, 0);
        a.bind(lFillDigit);
        a.cmp(RDI, R11);
        a.jcc(AE, lFillNext);
        a.mov(RAX, R10);
        a.xor_(RDX, RDX);
        a.div(RSI);
        a.mov(R10, RAX);
        a.dec(R8);  // pos--
        a.strb(RDX, Mem::indexed(R14, R8, 1, 0));
        a.inc(RDI);
        a.jmp(lFillDigit);
        a.bind(lFillNext);
        a.inc(R9);
        a.jmp(lFillChunk);
        a.bind(lFillDone);

        // ---- exponent k and rounding ----
        a.mov(R8, msl(O_D));
        a.dec(R8);
        a.mov(R9, msl(O_F));
        a.sub(R8, R9);
        a.mov(msl(O_K), R8);  // k = D - 1 - f
        a.mov(R9, msl(O_D));
        a.cmpImm(R9, 15);
        a.jcc(LE, lNdOk);
        a.movImm(R9, 15);
        a.bind(lNdOk);
        a.mov(msl(O_ND), R9);

        a.mov(R9, msl(O_D));
        a.cmpImm(R9, 15);
        a.jcc(LE, lRoundDone);
        a.ldrb(R10, Mem::at(R14, 15));  // digits[15]
        a.cmpImm(R10, 5);
        a.jcc(G, lDoRoundUp);
        a.jcc(L, lRoundDone);
        a.movImm(R9, 16);
        a.bind(lRestLoop);
        a.mov(R10, msl(O_D));
        a.cmp(R9, R10);
        a.jcc(GE, lRestNone);
        a.ldrb(R11, Mem::indexed(R14, R9, 1, 0));
        a.test(R11, R11);
        a.jcc(NE, lDoRoundUp);
        a.inc(R9);
        a.jmp(lRestLoop);
        a.bind(lRestNone);
        a.ldrb(R10, Mem::at(R14, 14));
        a.movImm(R11, 1);
        a.and_(R10, R11);
        a.test(R10, R10);
        a.jcc(NE, lDoRoundUp);
        a.jmp(lRoundDone);

        a.bind(lDoRoundUp);
        a.movImm(R9, 14);  // carry position
        a.bind(lCarryLoop);
        a.ldrb(R10, Mem::indexed(R14, R9, 1, 0));
        a.cmpImm(R10, 9);
        a.jcc(NE, lCarryInc);
        a.movImm(R11, 0);
        a.strb(R11, Mem::indexed(R14, R9, 1, 0));
        a.test(R9, R9);
        a.jcc(E, lCarryAllNine);
        a.dec(R9);
        a.jmp(lCarryLoop);
        a.bind(lCarryInc);
        a.inc(R10);
        a.strb(R10, Mem::indexed(R14, R9, 1, 0));
        a.jmp(lRoundDone);
        a.bind(lCarryAllNine);
        a.movImm(R10, 1);
        a.strb(R10, Mem::at(R14, 0));
        a.movImm(R10, 0);
        a.movImm(R9, 1);
        a.bind(lZeroD);
        a.strb(R10, Mem::indexed(R14, R9, 1, 0));
        a.inc(R9);
        a.cmpImm(R9, 15);
        a.jcc(L, lZeroD);
        a.mov(R8, msl(O_K));
        a.inc(R8);
        a.mov(msl(O_K), R8);
        a.bind(lRoundDone);

        // ---- format ----
        a.mov(R11, R15);  // out cursor
        a.mov(R8, msl(O_SIGN));
        a.test(R8, R8);
        a.jcc(E, lNoMinus);
        a.movImm(R9, 45);  // '-'
        a.strb(R9, Mem::at(R11, 0));
        a.inc(R11);
        a.bind(lNoMinus);
        a.mov(R8, msl(O_K));
        a.cmpImm(R8, -4);
        a.jcc(L, lSci);
        a.cmpImm(R8, 15);
        a.jcc(GE, lSci);
        a.test(R8, R8);
        a.jcc(S, lFixedNeg);

        // fixed, k in [0, 14]
        a.movImm(R9, 0);
        a.bind(lIntLoop);
        a.cmp(R9, R8);
        a.jcc(G, lIntDone);
        a.ldrb(R10, Mem::indexed(R14, R9, 1, 0));
        a.addImm(R10, 48);
        a.strb(R10, Mem::at(R11, 0));
        a.inc(R11);
        a.inc(R9);
        a.jmp(lIntLoop);
        a.bind(lIntDone);
        a.mov(R9, R8);
        a.inc(R9);  // start = k + 1
        a.mov(RAX, msl(O_ND));
        a.cmp(R9, RAX);
        a.jcc(GE, lTail);
        a.movImm(R10, 0);  // last nonzero index
        a.movImm(RDI, 0);  // found flag
        a.mov(RSI, R9);
        a.bind(lFracScan);
        a.mov(RAX, msl(O_ND));
        a.cmp(RSI, RAX);
        a.jcc(GE, lFracScanDone);
        a.ldrb(RAX, Mem::indexed(R14, RSI, 1, 0));
        a.test(RAX, RAX);
        a.jcc(E, lFracNext);
        a.mov(R10, RSI);
        a.movImm(RDI, 1);
        a.bind(lFracNext);
        a.inc(RSI);
        a.jmp(lFracScan);
        a.bind(lFracScanDone);
        a.test(RDI, RDI);
        a.jcc(E, lTail);
        a.movImm(RAX, 46);  // '.'
        a.strb(RAX, Mem::at(R11, 0));
        a.inc(R11);
        a.mov(RSI, R9);
        a.bind(lFracOut);
        a.cmp(RSI, R10);
        a.jcc(G, lTail);
        a.ldrb(RAX, Mem::indexed(R14, RSI, 1, 0));
        a.addImm(RAX, 48);
        a.strb(RAX, Mem::at(R11, 0));
        a.inc(R11);
        a.inc(RSI);
        a.jmp(lFracOut);

        // fixed, k in [-4, -1]
        a.bind(lFixedNeg);
        a.movImm(R9, 48);  // '0'
        a.strb(R9, Mem::at(R11, 0));
        a.inc(R11);
        a.movImm(R9, 46);  // '.'
        a.strb(R9, Mem::at(R11, 0));
        a.inc(R11);
        a.neg(R8);
        a.dec(R8);  // zero count = -k - 1
        a.movImm(R9, 0);
        a.bind(lZeroLoop);
        a.cmp(R9, R8);
        a.jcc(GE, lZeroDone);
        a.movImm(R10, 48);
        a.strb(R10, Mem::at(R11, 0));
        a.inc(R11);
        a.inc(R9);
        a.jmp(lZeroLoop);
        a.bind(lZeroDone);
        a.movImm(R10, 0);  // last nonzero
        a.movImm(R9, 0);
        a.bind(lNegLast);
        a.mov(RAX, msl(O_ND));
        a.cmp(R9, RAX);
        a.jcc(GE, lNegLastDone);
        a.ldrb(RAX, Mem::indexed(R14, R9, 1, 0));
        a.test(RAX, RAX);
        a.jcc(E, lNegLastNext);
        a.mov(R10, R9);
        a.bind(lNegLastNext);
        a.inc(R9);
        a.jmp(lNegLast);
        a.bind(lNegLastDone);
        a.movImm(R9, 0);
        a.bind(lNegOut);
        a.cmp(R9, R10);
        a.jcc(G, lTail);
        a.ldrb(RAX, Mem::indexed(R14, R9, 1, 0));
        a.addImm(RAX, 48);
        a.strb(RAX, Mem::at(R11, 0));
        a.inc(R11);
        a.inc(R9);
        a.jmp(lNegOut);

        // scientific: d[0][.d[1..last]]e{+,-}XX[X]
        a.bind(lSci);
        a.ldrb(R9, Mem::at(R14, 0));
        a.addImm(R9, 48);
        a.strb(R9, Mem::at(R11, 0));
        a.inc(R11);
        a.movImm(R10, 0);  // last nonzero in [1, nd-1]
        a.movImm(R9, 1);
        a.bind(lSciLastLoop);
        a.mov(RAX, msl(O_ND));
        a.cmp(R9, RAX);
        a.jcc(GE, lSciLastDone);
        a.ldrb(RAX, Mem::indexed(R14, R9, 1, 0));
        a.test(RAX, RAX);
        a.jcc(E, lSciNext);
        a.mov(R10, R9);
        a.bind(lSciNext);
        a.inc(R9);
        a.jmp(lSciLastLoop);
        a.bind(lSciLastDone);
        a.test(R10, R10);
        a.jcc(E, lSciExp);
        a.movImm(RAX, 46);
        a.strb(RAX, Mem::at(R11, 0));
        a.inc(R11);
        a.movImm(R9, 1);
        a.bind(lSciFrac);
        a.cmp(R9, R10);
        a.jcc(G, lSciExp);
        a.ldrb(RAX, Mem::indexed(R14, R9, 1, 0));
        a.addImm(RAX, 48);
        a.strb(RAX, Mem::at(R11, 0));
        a.inc(R11);
        a.inc(R9);
        a.jmp(lSciFrac);
        a.bind(lSciExp);
        a.movImm(R9, 101);  // 'e'
        a.strb(R9, Mem::at(R11, 0));
        a.inc(R11);
        a.mov(R8, msl(O_K));
        a.test(R8, R8);
        a.jcc(NS, lSciPos);
        a.movImm(R9, 45);  // '-'
        a.strb(R9, Mem::at(R11, 0));
        a.inc(R11);
        a.neg(R8);
        a.jmp(lSciExpDigits);
        a.bind(lSciPos);
        a.movImm(R9, 43);  // '+'
        a.strb(R9, Mem::at(R11, 0));
        a.inc(R11);
        // exponent digits (2 or 3)
        a.bind(lSciExpDigits);
        a.cmpImm(R8, 100);
        a.jcc(L, lSciTwo);
        a.movImm(R9, 100);
        a.mov(RAX, R8);
        a.xor_(RDX, RDX);
        a.div(R9);
        a.addImm(RAX, 48);
        a.strb(RAX, Mem::at(R11, 0));
        a.inc(R11);
        a.mov(R8, RDX);
        a.bind(lSciTwo);
        a.movImm(R9, 10);
        a.mov(RAX, R8);
        a.xor_(RDX, RDX);
        a.div(R9);
        a.addImm(RAX, 48);
        a.strb(RAX, Mem::at(R11, 0));
        a.inc(R11);
        a.addImm(RDX, 48);
        a.strb(RDX, Mem::at(R11, 0));
        a.inc(R11);
        a.jmp(lTail);

        // ---- special literal output ----
        auto emitSpecialLit = [&](const char* lit, const std::string& entryLabel, bool ignoreSign) {
            a.bind(entryLabel);
            if (ignoreSign) {
                // x86 SSE arithmetic yields the negative default QNaN for
                // 0.0/0.0 whereas AArch64 yields the positive one; both
                // format as "nan" on ARM64 goldens, so NaN never prints a
                // sign here.
                a.movImm(R8, 0);
                a.mov(msl(O_SIGN), R8);
            }
            a.mov(R11, R15);
            std::string noSign = a.newLabel("f2s_specsign");
            a.mov(R8, msl(O_SIGN));
            a.test(R8, R8);
            a.jcc(E, noSign);
            a.movImm(R9, 45);
            a.strb(R9, Mem::at(R11, 0));
            a.inc(R11);
            a.bind(noSign);
            for (const char* p = lit; *p; ++p) {
                a.movImm(R9, static_cast<unsigned char>(*p));
                a.strb(R9, Mem::at(R11, 0));
                a.inc(R11);
            }
            a.jmp(lTail);
        };
        emitSpecialLit("inf", lInf, false);
        emitSpecialLit("nan", lNan, true);
        emitSpecialLit("0", lZero, false);

        // ---- copy result to heap String ----
        a.bind(lTail);
        a.mov(R8, R11);
        a.sub(R8, R15);  // L
        a.mov(msl(O_LEN), R8);
        a.mov(RDI, R8);
        a.addImm(RDI, 8);
        a.call("h_rt_alloc");
        a.mov(R8, msl(O_LEN));
        a.mov(Mem::at(RAX, 0), R8);
        a.mov(RDI, RAX);
        a.addImm(RDI, 8);
        a.mov(RSI, R15);
        a.movImm(R9, 0);
        a.bind(lCopy);
        a.cmp(R9, R8);
        a.jcc(GE, lCopyDone);
        a.ldrb(R10, Mem::indexed(RSI, R9, 1, 0));
        a.strb(R10, Mem::indexed(RDI, R9, 1, 0));
        a.inc(R9);
        a.jmp(lCopy);
        a.bind(lCopyDone);
        a.addImm(RAX, 8);
        a.mov(RBX, msl(-8));
        a.mov(R12, msl(-16));
        a.mov(R13, msl(-24));
        a.mov(R14, msl(-32));
        a.mov(R15, msl(-40));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_fmod(RDI=a bits, RSI=b bits) -> RAX = result bits.
    // Exact IEEE-754 fmod via binary long division on the integer
    // significands (x86 port of the classic musl fmod algorithm).  A zero
    // result carries the sign of a (including -0.0).  NaN / zero divisor /
    // infinite dividend produce the canonical quiet NaN.
    // ------------------------------------------------------------------
    {
        std::string lNan = a.newLabel("fmod_nan");
        std::string lRetA = a.newLabel("fmod_reta");
        std::string lDiv = a.newLabel("fmod_div");
        std::string lXSub = a.newLabel("fmod_xsub");
        std::string lXSh = a.newLabel("fmod_xsh");
        std::string lXSubDone = a.newLabel("fmod_xsubdone");
        std::string lXNorm = a.newLabel("fmod_xnorm");
        std::string lXDone = a.newLabel("fmod_xdone");
        std::string lYSub = a.newLabel("fmod_ysub");
        std::string lYSh = a.newLabel("fmod_ysh");
        std::string lYSubDone = a.newLabel("fmod_ysubdone");
        std::string lYNorm = a.newLabel("fmod_ynorm");
        std::string lYDone = a.newLabel("fmod_ydone");
        std::string lLoop = a.newLabel("fmod_loop");
        std::string lNoSub = a.newLabel("fmod_nosub");
        std::string lPost = a.newLabel("fmod_post");
        std::string lNormLoop = a.newLabel("fmod_norm");
        std::string lNormDone = a.newLabel("fmod_normdone");
        std::string lSubScale = a.newLabel("fmod_subscale");
        std::string lApply = a.newLabel("fmod_apply");
        std::string lZero = a.newLabel("fmod_zero");
        a.bind("h_rt_fmod");
        // R8=ux, R9=uy, R10=ex, R11=ey, RDI=original a, RSI=sign(a)
        a.mov(R8, RDI);
        a.mov(R9, RSI);
        a.mov(RSI, R8);
        a.shrImm(RSI, 63);  // sx
        a.movImm(RDX, 0x7FFFFFFFFFFFFFFFULL);
        a.and_(R8, RDX);
        a.and_(R9, RDX);
        a.mov(R10, R8);
        a.shrImm(R10, 52);  // ex
        a.mov(R11, R9);
        a.shrImm(R11, 52);  // ey
        a.test(R9, R9);
        a.jcc(E, lNan);  // b == +-0
        a.movImm(RDX, 0x7FF0000000000000ULL);
        a.cmp(R9, RDX);
        a.jcc(A, lNan);  // b is NaN
        a.cmp(R8, RDX);
        a.jcc(AE, lNan);  // a is NaN or +-inf
        a.cmp(R8, R9);
        a.jcc(B, lRetA);  // |a| < |b| -> a
        a.jcc(A, lDiv);
        a.jmp(lZero);  // |a| == |b| -> signed zero
        a.bind(lRetA);
        a.mov(RAX, RDI);
        a.ret();
        a.bind(lNan);
        a.movImm(RAX, 0x7FF8000000000000ULL);
        a.ret();
        a.bind(lZero);
        a.mov(RAX, RSI);
        a.shlImm(RAX, 63);
        a.ret();

        a.bind(lDiv);
        // normalize x
        a.test(R10, R10);
        a.jcc(NE, lXNorm);
        a.mov(RAX, R8);
        a.shlImm(RAX, 12);
        a.bind(lXSub);
        a.test(RAX, RAX);
        a.jcc(NS, lXSh);
        a.jmp(lXSubDone);
        a.bind(lXSh);
        a.dec(R10);
        a.shlImm(RAX, 1);
        a.jmp(lXSub);
        a.bind(lXSubDone);
        a.mov(RDX, R10);
        a.neg(RDX);
        a.inc(RDX);
        a.mov(RCX, RDX);
        a.shlCl(R8);
        a.jmp(lXDone);
        a.bind(lXNorm);
        a.movImm(RAX, 0x000FFFFFFFFFFFFFULL);
        a.and_(R8, RAX);
        a.movImm(RAX, 1ULL << 52);
        a.or_(R8, RAX);
        a.bind(lXDone);
        // normalize y
        a.test(R11, R11);
        a.jcc(NE, lYNorm);
        a.mov(RAX, R9);
        a.shlImm(RAX, 12);
        a.bind(lYSub);
        a.test(RAX, RAX);
        a.jcc(NS, lYSh);
        a.jmp(lYSubDone);
        a.bind(lYSh);
        a.dec(R11);
        a.shlImm(RAX, 1);
        a.jmp(lYSub);
        a.bind(lYSubDone);
        a.mov(RDX, R11);
        a.neg(RDX);
        a.inc(RDX);
        a.mov(RCX, RDX);
        a.shlCl(R9);
        a.jmp(lYDone);
        a.bind(lYNorm);
        a.movImm(RAX, 0x000FFFFFFFFFFFFFULL);
        a.and_(R9, RAX);
        a.movImm(RAX, 1ULL << 52);
        a.or_(R9, RAX);
        a.bind(lYDone);

        // long division: while ex > ey
        a.bind(lLoop);
        a.cmp(R10, R11);
        a.jcc(LE, lPost);
        a.mov(RAX, R8);
        a.sub(RAX, R9);
        a.jcc(S, lNoSub);
        a.test(RAX, RAX);
        a.jcc(E, lZero);
        a.mov(R8, RAX);
        a.bind(lNoSub);
        a.shlImm(R8, 1);
        a.dec(R10);
        a.jmp(lLoop);
        a.bind(lPost);
        a.mov(RAX, R8);
        a.sub(RAX, R9);
        a.jcc(S, lNormLoop);
        a.test(RAX, RAX);
        a.jcc(E, lZero);
        a.mov(R8, RAX);
        a.bind(lNormLoop);
        a.mov(RAX, R8);
        a.shrImm(RAX, 52);
        a.test(RAX, RAX);
        a.jcc(NE, lNormDone);
        a.shlImm(R8, 1);
        a.dec(R10);
        a.jmp(lNormLoop);
        a.bind(lNormDone);
        a.test(R10, R10);
        a.jcc(LE, lSubScale);
        a.movImm(RAX, 1ULL << 52);
        a.sub(R8, RAX);
        a.mov(RAX, R10);
        a.shlImm(RAX, 52);
        a.or_(R8, RAX);
        a.jmp(lApply);
        a.bind(lSubScale);
        a.mov(RCX, R10);
        a.neg(RCX);
        a.inc(RCX);
        a.shrCl(R8);
        a.bind(lApply);
        a.mov(RAX, RSI);
        a.shlImm(RAX, 63);
        a.or_(R8, RAX);
        a.mov(RAX, R8);
        a.ret();
    }

    // ------------------------------------------------------------------
    // Option helpers: h_rt_option_some(payload=RDI) / h_rt_option_none().
    // Layout matches any enum: [0]=tag (0 Some / 1 None), [8]=payload.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_option_some");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 16);
        a.mov(Mem::at(RBP, -8), RDI);
        a.movImm(RDI, 16);
        a.call("h_rt_alloc");
        a.movImm(R8, 0);
        a.mov(Mem::at(RAX, 0), R8);
        a.mov(R8, Mem::at(RBP, -8));
        a.mov(Mem::at(RAX, 8), R8);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();

        a.bind("h_rt_option_none");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.movImm(RDI, 16);
        a.call("h_rt_alloc");
        a.movImm(R8, 1);
        a.mov(Mem::at(RAX, 0), R8);
        a.movImm(R8, 0);
        a.mov(Mem::at(RAX, 8), R8);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_str_parse_int_opt(RDI=String) -> Option<Int>.
    // ------------------------------------------------------------------
    {
        std::string lNone = a.newLabel("pio_none");
        std::string lDone = a.newLabel("pio_done");
        a.bind("h_rt_str_parse_int_opt");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.call("h_rt_str_parse_int");  // RAX=value, RDX=0 ok / 1 fail
        a.test(RDX, RDX);
        a.jcc(NE, lNone);
        a.mov(RDI, RAX);
        a.call("h_rt_option_some");
        a.jmp(lDone);
        a.bind(lNone);
        a.call("h_rt_option_none");
        a.bind(lDone);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_str_repeat(RDI=String, RSI=count) -> new String.
    // Negative count panics "repeat count must be non-negative"; length
    // multiplication overflow panics "out of memory".
    // ------------------------------------------------------------------
    {
        std::string lOk = a.newLabel("rep_ok");
        std::string lOom = a.newLabel("rep_oom");
        std::string lTotOk = a.newLabel("rep_totok");
        std::string lLoop = a.newLabel("rep_loop");
        std::string lCopy = a.newLabel("rep_copy");
        std::string lCopyDone = a.newLabel("rep_copydone");
        std::string lDone = a.newLabel("rep_done");
        std::string lAllocOk = a.newLabel("rep_allocok");
        a.bind("h_rt_str_repeat");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 64);
        a.mov(Mem::at(RBP, -8), RDI);   // s
        a.mov(Mem::at(RBP, -16), RSI);  // n
        a.test(RSI, RSI);
        a.jcc(NS, lOk);
        loadStrChars(a, RDI, data.msgRepeat);
        a.call("h_rt_panic");
        a.ud2();
        a.bind(lOk);
        a.mov(R8, Mem::at(RDI, -8));  // slen
        a.mov(Mem::at(RBP, -24), R8);
        a.mov(RAX, R8);
        a.imul(RAX, RSI);
        a.mov(Mem::at(RBP, -32), RAX);  // total
        a.test(R8, R8);
        a.jcc(E, lTotOk);
        // overflow check: total / slen == n
        a.xor_(RDX, RDX);
        a.div(R8);
        a.mov(R9, Mem::at(RBP, -16));
        a.cmp(RAX, R9);
        a.jcc(NE, lOom);
        a.bind(lTotOk);
        a.mov(RDI, Mem::at(RBP, -32));
        a.addImm(RDI, 8);
        a.mov(RAX, Mem::at(RBP, -32));
        a.cmp(RDI, RAX);
        a.jcc(BE, lOom);
        a.call("h_rt_alloc");
        a.bind(lAllocOk);
        a.mov(Mem::at(RBP, -40), RAX);  // base
        a.mov(R8, Mem::at(RBP, -32));
        a.mov(Mem::at(RAX, 0), R8);  // length
        a.movImm(RAX, 0);
        a.mov(Mem::at(RBP, -48), RAX);  // i
        a.bind(lLoop);
        a.mov(RAX, Mem::at(RBP, -48));
        a.mov(R9, Mem::at(RBP, -16));
        a.cmp(RAX, R9);
        a.jcc(AE, lDone);
        a.mov(RSI, Mem::at(RBP, -8));  // src cursor
        a.mov(R8, Mem::at(RBP, -48));
        a.mov(R11, Mem::at(RBP, -24));
        a.imul(R8, R11);
        a.mov(R9, Mem::at(RBP, -40));
        a.addImm(R9, 8);
        a.add(R8, R9);  // dst cursor
        a.mov(RCX, Mem::at(RBP, -24));
        a.test(RCX, RCX);
        a.jcc(E, lCopyDone);
        a.bind(lCopy);
        a.ldrb(RAX, Mem::at(RSI, 0));
        a.strb(RAX, Mem::at(R8, 0));
        a.inc(RSI);
        a.inc(R8);
        a.dec(RCX);
        a.jcc(NE, lCopy);
        a.bind(lCopyDone);
        a.mov(RAX, Mem::at(RBP, -48));
        a.addImm(RAX, 1);
        a.mov(Mem::at(RBP, -48), RAX);
        a.jmp(lLoop);
        a.bind(lDone);
        a.mov(RAX, Mem::at(RBP, -40));
        a.addImm(RAX, 8);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lOom);
        loadStrChars(a, RDI, data.msgOom);
        a.call("h_rt_panic");
        a.ud2();
    }

    // ------------------------------------------------------------------
    // h_rt_str_replace(RDI=s, RSI=from, RDX=to) -> new String.
    // Non-overlapping left-to-right replacement; an empty `from` returns
    // the receiver unchanged (same pointer).
    // ------------------------------------------------------------------
    {
        std::string lScan = a.newLabel("rpl_scan");
        std::string lP1 = a.newLabel("rpl_p1");
        std::string lP1Cmp = a.newLabel("rpl_p1cmp");
        std::string lP1Found = a.newLabel("rpl_p1found");
        std::string lP1Next = a.newLabel("rpl_p1next");
        std::string lP1Done = a.newLabel("rpl_p1done");
        std::string lLenOk = a.newLabel("rpl_lenok");
        std::string lOom = a.newLabel("rpl_oom");
        std::string lP2 = a.newLabel("rpl_p2");
        std::string lP2Cmp = a.newLabel("rpl_p2cmp");
        std::string lP2Found = a.newLabel("rpl_p2found");
        std::string lP2Next = a.newLabel("rpl_p2next");
        std::string lP2Tail = a.newLabel("rpl_p2tail");
        std::string lRetOrig = a.newLabel("rpl_orig");
        a.bind("h_rt_str_replace");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 112);
        a.mov(Mem::at(RBP, -8), RDI);   // s
        a.mov(Mem::at(RBP, -16), RSI);  // from
        a.mov(Mem::at(RBP, -24), RDX);  // to
        a.mov(R8, Mem::at(RDI, -8));
        a.mov(Mem::at(RBP, -32), R8);  // slen
        a.mov(R9, Mem::at(RSI, -8));
        a.mov(Mem::at(RBP, -40), R9);  // flen
        a.mov(R10, Mem::at(RDX, -8));
        a.mov(Mem::at(RBP, -48), R10);  // tlen
        a.test(R9, R9);
        a.jcc(E, lRetOrig);
        a.movImm(R8, 0);
        a.mov(Mem::at(RBP, -56), R8);  // i
        a.mov(Mem::at(RBP, -64), R8);  // count
        a.bind(lP1);
        a.mov(R8, Mem::at(RBP, -56));
        a.mov(R9, Mem::at(RBP, -32));
        a.mov(R10, Mem::at(RBP, -40));
        a.sub(R9, R10);
        a.cmp(R8, R9);
        a.jcc(G, lP1Done);
        a.movImm(RCX, 0);
        a.bind(lP1Cmp);
        a.mov(R9, Mem::at(RBP, -40));
        a.cmp(RCX, R9);
        a.jcc(AE, lP1Found);
        a.mov(R10, Mem::at(RBP, -8));
        a.mov(R11, R8);
        a.add(R11, RCX);
        a.ldrb(RAX, Mem::indexed(R10, R11, 1, 0));
        a.mov(R10, Mem::at(RBP, -16));
        a.ldrb(RDX, Mem::indexed(R10, RCX, 1, 0));
        a.cmp(RAX, RDX);
        a.jcc(NE, lP1Next);
        a.inc(RCX);
        a.jmp(lP1Cmp);
        a.bind(lP1Next);
        a.mov(R8, Mem::at(RBP, -56));
        a.inc(R8);
        a.mov(Mem::at(RBP, -56), R8);
        a.jmp(lP1);
        a.bind(lP1Found);
        a.mov(R8, Mem::at(RBP, -64));
        a.inc(R8);
        a.mov(Mem::at(RBP, -64), R8);
        a.mov(R8, Mem::at(RBP, -56));
        a.mov(R9, Mem::at(RBP, -40));
        a.add(R8, R9);
        a.mov(Mem::at(RBP, -56), R8);
        a.jmp(lP1);
        a.bind(lP1Done);
        // diff = tlen - flen
        a.mov(R8, Mem::at(RBP, -48));
        a.mov(R9, Mem::at(RBP, -40));
        a.sub(R8, R9);
        a.mov(Mem::at(RBP, -104), R8);  // diff
        a.mov(R9, Mem::at(RBP, -64));   // count
        a.mov(RAX, R8);
        a.imul(RAX, R9);
        a.mov(Mem::at(RBP, -112), RAX);  // delta
        a.test(R9, R9);
        a.jcc(E, lLenOk);
        // overflow check: delta / count == diff
        a.cqo();
        a.idiv(R9);
        a.mov(R10, Mem::at(RBP, -104));
        a.cmp(RAX, R10);
        a.jcc(NE, lOom);
        a.bind(lLenOk);
        a.mov(R8, Mem::at(RBP, -32));
        a.mov(R9, Mem::at(RBP, -112));
        a.add(R8, R9);
        a.mov(Mem::at(RBP, -96), R8);  // outlen
        a.test(R8, R8);
        a.jcc(S, lOom);
        a.movImm(R9, 0x7FFFFFFFFFFFFF00ULL);
        a.cmp(R8, R9);
        a.jcc(A, lOom);
        a.mov(RDI, R8);
        a.addImm(RDI, 8);
        a.mov(RAX, R8);
        a.cmp(RDI, RAX);
        a.jcc(BE, lOom);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, -72), RAX);  // base
        a.mov(R8, Mem::at(RBP, -96));
        a.mov(Mem::at(RAX, 0), R8);  // length header
        a.addImm(RAX, 8);
        a.mov(Mem::at(RBP, -80), RAX);  // dst cursor
        a.movImm(R8, 0);
        a.mov(Mem::at(RBP, -56), R8);  // i
        a.mov(Mem::at(RBP, -88), R8);  // copied
        a.bind(lP2);
        a.mov(R8, Mem::at(RBP, -56));
        a.mov(R9, Mem::at(RBP, -32));
        a.mov(R10, Mem::at(RBP, -40));
        a.sub(R9, R10);
        a.cmp(R8, R9);
        a.jcc(G, lP2Tail);
        a.movImm(RCX, 0);
        a.bind(lP2Cmp);
        a.mov(R9, Mem::at(RBP, -40));
        a.cmp(RCX, R9);
        a.jcc(AE, lP2Found);
        a.mov(R10, Mem::at(RBP, -8));
        a.mov(R11, R8);
        a.add(R11, RCX);
        a.ldrb(RAX, Mem::indexed(R10, R11, 1, 0));
        a.mov(R10, Mem::at(RBP, -16));
        a.ldrb(RDX, Mem::indexed(R10, RCX, 1, 0));
        a.cmp(RAX, RDX);
        a.jcc(NE, lP2Next);
        a.inc(RCX);
        a.jmp(lP2Cmp);
        a.bind(lP2Next);
        a.mov(R8, Mem::at(RBP, -56));
        a.inc(R8);
        a.mov(Mem::at(RBP, -56), R8);
        a.jmp(lP2);
        a.bind(lP2Found);
        // copy s[copied .. i)
        a.mov(RCX, Mem::at(RBP, -56));
        a.mov(RAX, Mem::at(RBP, -88));
        a.sub(RCX, RAX);
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RAX, Mem::at(RBP, -88));
        a.add(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, -80));
        emitCopyBytes(a, RSI, RDI, RCX, RAX);
        a.mov(Mem::at(RBP, -80), RDI);
        // copy to
        a.mov(RSI, Mem::at(RBP, -24));
        a.mov(RDI, Mem::at(RBP, -80));
        a.mov(RCX, Mem::at(RBP, -48));
        emitCopyBytes(a, RSI, RDI, RCX, RAX);
        a.mov(Mem::at(RBP, -80), RDI);
        a.mov(R8, Mem::at(RBP, -56));
        a.mov(R9, Mem::at(RBP, -40));
        a.add(R8, R9);
        a.mov(Mem::at(RBP, -56), R8);
        a.mov(Mem::at(RBP, -88), R8);
        a.jmp(lP2);
        a.bind(lP2Tail);
        // copy s[copied .. slen)
        a.mov(RCX, Mem::at(RBP, -32));
        a.mov(RAX, Mem::at(RBP, -88));
        a.sub(RCX, RAX);
        a.mov(RSI, Mem::at(RBP, -8));
        a.mov(RAX, Mem::at(RBP, -88));
        a.add(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, -80));
        emitCopyBytes(a, RSI, RDI, RCX, RAX);
        a.mov(Mem::at(RBP, -80), RDI);
        a.mov(RAX, Mem::at(RBP, -72));
        a.addImm(RAX, 8);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lRetOrig);
        a.mov(RAX, Mem::at(RBP, -8));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind(lOom);
        loadStrChars(a, RDI, data.msgOom);
        a.call("h_rt_panic");
        a.ud2();
    }

    // ------------------------------------------------------------------
    // h_rt_str_split(RDI=s, RSI=sep) -> Array<String>.
    // Non-empty separator: non-overlapping occurrences, empty head/tail
    // pieces included.  Empty separator: one single-byte String per byte.
    // ------------------------------------------------------------------
    {
        std::string lNonEmpty = a.newLabel("spl_nonempty");
        std::string lChLoop = a.newLabel("spl_chloop");
        std::string lDone = a.newLabel("spl_done");
        std::string lSearchOuter = a.newLabel("spl_outer");
        std::string lSearch = a.newLabel("spl_search");
        std::string lCmp = a.newLabel("spl_cmp");
        std::string lFound = a.newLabel("spl_found");
        std::string lNotFound = a.newLabel("spl_notfound");
        std::string lNextPos = a.newLabel("spl_nextpos");
        a.bind("h_rt_str_split");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 80);
        a.mov(Mem::at(RBP, -8), RDI);   // s
        a.mov(Mem::at(RBP, -16), RSI);  // sep
        a.mov(R8, Mem::at(RDI, -8));
        a.mov(Mem::at(RBP, -24), R8);  // slen
        a.mov(R9, Mem::at(RSI, -8));
        a.mov(Mem::at(RBP, -32), R9);  // seplen
        a.test(R9, R9);
        a.jcc(NE, lNonEmpty);
        // empty separator: one 1-byte string per byte
        a.movImm(RDI, 4);
        a.call("h_rt_arr_new");
        a.mov(Mem::at(RBP, -40), RAX);
        a.movImm(R8, 0);
        a.mov(Mem::at(RBP, -48), R8);  // i
        a.bind(lChLoop);
        a.mov(R8, Mem::at(RBP, -48));
        a.mov(R9, Mem::at(RBP, -24));
        a.cmp(R8, R9);
        a.jcc(AE, lDone);
        a.mov(RDI, Mem::at(RBP, -8));
        a.add(RDI, R8);
        a.movImm(RSI, 1);
        a.call("h_rt_str_from_buf");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, -40));
        a.call("h_rt_arr_push");
        a.mov(Mem::at(RBP, -40), RAX);
        a.mov(R8, Mem::at(RBP, -48));
        a.inc(R8);
        a.mov(Mem::at(RBP, -48), R8);
        a.jmp(lChLoop);

        a.bind(lNonEmpty);
        a.movImm(RDI, 4);
        a.call("h_rt_arr_new");
        a.mov(Mem::at(RBP, -40), RAX);  // out array
        a.movImm(R8, 0);
        a.mov(Mem::at(RBP, -48), R8);  // start
        a.mov(R8, Mem::at(RBP, -24));
        a.mov(R9, Mem::at(RBP, -32));
        a.sub(R8, R9);
        a.mov(Mem::at(RBP, -64), R8);  // limit = slen - seplen
        a.bind(lSearchOuter);
        a.mov(R8, Mem::at(RBP, -48));
        a.mov(Mem::at(RBP, -56), R8);  // pos = start
        a.bind(lSearch);
        a.mov(R8, Mem::at(RBP, -56));
        a.mov(R9, Mem::at(RBP, -64));
        a.cmp(R8, R9);
        a.jcc(G, lNotFound);
        a.movImm(RCX, 0);
        a.bind(lCmp);
        a.mov(R9, Mem::at(RBP, -32));
        a.cmp(RCX, R9);
        a.jcc(AE, lFound);
        a.mov(R10, Mem::at(RBP, -8));
        a.mov(R11, R8);
        a.add(R11, RCX);
        a.ldrb(RAX, Mem::indexed(R10, R11, 1, 0));
        a.mov(R10, Mem::at(RBP, -16));
        a.ldrb(RDX, Mem::indexed(R10, RCX, 1, 0));
        a.cmp(RAX, RDX);
        a.jcc(NE, lNextPos);
        a.inc(RCX);
        a.jmp(lCmp);
        a.bind(lNextPos);
        a.mov(R8, Mem::at(RBP, -56));
        a.inc(R8);
        a.mov(Mem::at(RBP, -56), R8);
        a.jmp(lSearch);
        a.bind(lFound);
        a.mov(RDI, Mem::at(RBP, -8));
        a.mov(R9, Mem::at(RBP, -48));
        a.add(RDI, R9);
        a.mov(RSI, Mem::at(RBP, -56));
        a.sub(RSI, R9);
        a.call("h_rt_str_from_buf");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, -40));
        a.call("h_rt_arr_push");
        a.mov(Mem::at(RBP, -40), RAX);
        a.mov(R8, Mem::at(RBP, -56));
        a.mov(R9, Mem::at(RBP, -32));
        a.add(R8, R9);
        a.mov(Mem::at(RBP, -48), R8);
        a.jmp(lSearchOuter);
        a.bind(lNotFound);
        a.mov(RDI, Mem::at(RBP, -8));
        a.mov(R9, Mem::at(RBP, -48));
        a.add(RDI, R9);
        a.mov(RSI, Mem::at(RBP, -24));
        a.sub(RSI, R9);
        a.call("h_rt_str_from_buf");
        a.mov(RSI, RAX);
        a.mov(RDI, Mem::at(RBP, -40));
        a.call("h_rt_arr_push");
        a.mov(Mem::at(RBP, -40), RAX);
        a.bind(lDone);
        a.mov(RAX, Mem::at(RBP, -40));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_rt_str_chars(RDI=s) -> Array<String>: split on the empty string.
    // ------------------------------------------------------------------
    {
        std::string empty = a.addString("");
        a.bind("h_rt_str_chars");
        loadStrChars(a, RSI, empty);
        a.jmp("h_rt_str_split");
    }

    // ------------------------------------------------------------------
    // h_rt_arr_sort(RDI=arr, RSI=comparator fn pointer) -> in-place heapsort.
    // Comparator: (RDI=a, RSI=b) -> RAX = -1/0/1.  Slots are 8 bytes.
    // ------------------------------------------------------------------
    {
        std::string lDone = a.newLabel("sort_done");
        std::string lBuild = a.newLabel("sort_build");
        std::string lBuildDone = a.newLabel("sort_builddone");
        std::string lExt = a.newLabel("sort_ext");
        std::string lExtDone = a.newLabel("sort_extdone");
        a.bind("h_rt_arr_sort");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 96);
        a.mov(Mem::at(RBP, -8), RDI);   // arr
        a.mov(Mem::at(RBP, -16), RSI);  // cmp
        a.mov(R8, Mem::at(RDI, 0));
        a.mov(Mem::at(RBP, -24), R8);  // len
        a.cmpImm(R8, 2);
        a.jcc(L, lDone);
        // emitSift: root in [rbp-64], end (exclusive) in [rbp-72]
        auto emitSift = [&]() {
            std::string loop = a.newLabel("sift_loop");
            std::string noright = a.newLabel("sift_noright");
            std::string sdone = a.newLabel("sift_done");
            a.bind(loop);
            a.mov(R8, Mem::at(RBP, -64));
            a.shlImm(R8, 1);
            a.inc(R8);
            a.mov(Mem::at(RBP, -48), R8);  // child = 2*root+1
            a.mov(R9, Mem::at(RBP, -72));
            a.cmp(R8, R9);
            a.jcc(GE, sdone);
            a.mov(R9, R8);
            a.inc(R9);
            a.mov(Mem::at(RBP, -56), R9);  // right = child+1
            a.mov(R10, Mem::at(RBP, -72));
            a.cmp(R9, R10);
            a.jcc(GE, noright);
            // cmp(data[child], data[right])
            a.mov(R10, Mem::at(RBP, -8));
            a.addImm(R10, 16);
            a.mov(R11, Mem::at(RBP, -48));
            a.mov(RDI, Mem::indexed(R10, R11, 8, 0));
            a.mov(R11, Mem::at(RBP, -56));
            a.mov(RSI, Mem::indexed(R10, R11, 8, 0));
            a.mov(R11, Mem::at(RBP, -16));
            a.callReg(R11);
            a.test(RAX, RAX);
            a.jcc(GE, noright);
            a.mov(R8, Mem::at(RBP, -56));
            a.mov(Mem::at(RBP, -48), R8);  // child = right
            a.bind(noright);
            // cmp(data[root], data[child])
            a.mov(R10, Mem::at(RBP, -8));
            a.addImm(R10, 16);
            a.mov(R11, Mem::at(RBP, -64));
            a.mov(RDI, Mem::indexed(R10, R11, 8, 0));
            a.mov(R11, Mem::at(RBP, -48));
            a.mov(RSI, Mem::indexed(R10, R11, 8, 0));
            a.mov(R11, Mem::at(RBP, -16));
            a.callReg(R11);
            a.test(RAX, RAX);
            a.jcc(GE, sdone);
            // swap data[root], data[child]
            a.mov(R10, Mem::at(RBP, -8));
            a.addImm(R10, 16);
            a.mov(R11, Mem::at(RBP, -64));
            a.mov(RAX, Mem::indexed(R10, R11, 8, 0));
            a.mov(R9, Mem::at(RBP, -48));
            a.mov(R8, Mem::indexed(R10, R9, 8, 0));
            a.mov(Mem::indexed(R10, R11, 8, 0), R8);
            a.mov(Mem::indexed(R10, R9, 8, 0), RAX);
            a.mov(R8, R9);
            a.mov(Mem::at(RBP, -64), R8);  // root = child
            a.jmp(loop);
            a.bind(sdone);
        };
        // build phase
        a.mov(R8, Mem::at(RBP, -24));
        a.shrImm(R8, 1);
        a.dec(R8);
        a.mov(Mem::at(RBP, -32), R8);
        a.bind(lBuild);
        a.mov(R8, Mem::at(RBP, -32));
        a.test(R8, R8);
        a.jcc(S, lBuildDone);
        a.mov(Mem::at(RBP, -64), R8);
        a.mov(R9, Mem::at(RBP, -24));
        a.mov(Mem::at(RBP, -72), R9);
        emitSift();
        a.mov(R8, Mem::at(RBP, -32));
        a.dec(R8);
        a.mov(Mem::at(RBP, -32), R8);
        a.jmp(lBuild);
        a.bind(lBuildDone);
        // extract phase
        a.mov(R8, Mem::at(RBP, -24));
        a.dec(R8);
        a.mov(Mem::at(RBP, -32), R8);
        a.bind(lExt);
        a.mov(R8, Mem::at(RBP, -32));
        a.cmpImm(R8, 0);
        a.jcc(LE, lExtDone);
        a.mov(R10, Mem::at(RBP, -8));
        a.addImm(R10, 16);
        a.mov(R11, R8);
        a.mov(RAX, Mem::at(R10, 0));
        a.mov(R9, Mem::indexed(R10, R11, 8, 0));
        a.mov(Mem::at(R10, 0), R9);
        a.mov(Mem::indexed(R10, R11, 8, 0), RAX);
        a.mov(R8, Mem::at(RBP, -32));
        a.mov(Mem::at(RBP, -72), R8);
        a.movImm(R8, 0);
        a.mov(Mem::at(RBP, -64), R8);
        emitSift();
        a.mov(R8, Mem::at(RBP, -32));
        a.dec(R8);
        a.mov(Mem::at(RBP, -32), R8);
        a.jmp(lExt);
        a.bind(lExtDone);
        a.bind(lDone);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
    }

    // ------------------------------------------------------------------
    // Math runtime: sin / cos / tan / log / exp / pow.
    // All take/return IEEE-754 bit patterns in RDI/RSI -> RAX and use only
    // SSE2 arithmetic (no libm, no x87).
    // ------------------------------------------------------------------
    {
        emitX64FmaHelper(a);
        // ------------------------------------------------------------------
        // sin / cos / tan: exact port of the AArch64 reference algorithm
        // (Cody-Waite + Payne-Hanek reduction, degree-19/18 Taylor
        // polynomials, all FMA steps via x64_fma/x64_fmsub).  Internal
        // x64_sincos_core returns RAX = sin bits, RDX = cos bits.
        // ------------------------------------------------------------------
        {
            const uint64_t kInvPio2 = 0x3FE45F306DC9C883ULL;
            const uint64_t kPio2_1 = 0x3FF921FB54442D18ULL;
            const uint64_t kPio2_2 = 0x3C91A62633145C07ULL;
            const uint64_t kPio2_3 = 0xB91F1976B7ED8FBCULL;
            const uint64_t kPio4 = 0x3FE921FB54442D18ULL;
            const uint64_t kNegPio4 = 0xBFE921FB54442D18ULL;
            const uint64_t kHalf = 0x3FE0000000000000ULL;
            const uint64_t kNegHalf = 0xBFE0000000000000ULL;
            const uint64_t kOne = 0x3FF0000000000000ULL;
            const uint64_t kSignBit = 0x8000000000000000ULL;
            const uint64_t kSin[9] = {
                0xBFC5555555555555ULL, 0x3F81111111111111ULL, 0xBF2A01A01A01A01AULL,
                0x3EC71DE3A556C734ULL, 0xBE5AE64567F544E4ULL, 0x3DE6124613A86D09ULL,
                0xBD6AE7F3E733B81FULL, 0x3CE952C77030AD4AULL, 0xBC62F49B46814157ULL};
            const uint64_t kCos[9] = {
                0xBFE0000000000000ULL, 0x3FA5555555555555ULL, 0xBF56C16C16C16C17ULL,
                0x3EFA01A01A01A01AULL, 0xBE927E4FB7789F5CULL, 0x3E21EED8EFF8D898ULL,
                0xBDA93974A8C07C9DULL, 0x3D2AE7F3E733B81FULL, 0xBCA6827863B97D97ULL};
            const uint64_t kTwoOverPiWords[21] = {
                0x28BE60DB9391054AULL, 0x7F09D5F47D4D3770ULL, 0x36D8A5664F10E410ULL,
                0x7F9458EAF7AEF158ULL, 0x6DC91B8E909374B8ULL, 0x01924BBA82746487ULL,
                0x3F877AC72C4A69CFULL, 0xBA208D7D4BAED121ULL, 0x3A671C09AD17DF90ULL,
                0x4E64758E60D4CE7DULL, 0x272117E2EF7E4A0EULL, 0xC7FE25FFF7816603ULL,
                0xFBCBC462D6829B47ULL, 0xDB4D9FB3C9F2C26DULL, 0xD3D18FD9A797FA8BULL,
                0x5D49EEB1FAF97C5EULL, 0xCF41CE7DE294A4BAULL, 0x9AFED7EC47E35742ULL,
                0x1580CC11BF1EDAEAULL, 0xFC33EF0826BD0D87ULL, 0x4000000000000000ULL};
            std::string tableBytes;
            tableBytes.resize(sizeof(kTwoOverPiWords));
            for (size_t i = 0; i < sizeof(kTwoOverPiWords) / sizeof(kTwoOverPiWords[0]); ++i) {
                uint64_t w = kTwoOverPiWords[i];
                for (int j = 0; j < 8; ++j)
                    tableBytes[i * 8 + static_cast<size_t>(j)] = static_cast<char>((w >> (8 * j)) & 0xFF);
            }
            std::string twoOverPiLabel = a.addBytes(tableBytes);

            int nslots = 0;
            auto S = [&]() { return -8 * (++nslots); };
            const int sX = S(), sAbs = S(), sK = S(), sKd = S(), sR = S(), sQ = S(), sTmpD = S();
            const int sSign = S(), sE = S(), sM = S(), sM0 = S(), sM1 = S(), sB = S();
            const int sXhi = S(), sXlo = S(), sU0 = S(), sU1 = S(), sU2 = S(), sU3 = S();
            const int sCarry = S(), sLimb0 = S(), sLimb1 = S(), sLimb2 = S(), sLimb3 = S();
            const int sQraw = S(), sQabs = S(), sFrac = S(), sRabs = S();
            const int sT = S(), sV = S(), sPS = S(), sPC = S(), sS0 = S(), sC0 = S();
            const int sSin = S(), sCos = S(), sNegS = S(), sNegC = S();
            const int cInvPio2 = S(), cPio2_1 = S(), cPio2_2 = S(), cPio2_3 = S();
            const int cPio4 = S(), cNegPio4 = S(), cHalf = S(), cNegHalf = S(), cOne = S(), c2m62 = S();
            int cSin[9], cCos[9];
            for (int i = 0; i < 9; ++i) cSin[i] = S();
            for (int i = 0; i < 9; ++i) cCos[i] = S();
            const int frame = ((nslots * 8 + 15) / 16) * 16;

            auto Ld = [&](int reg, int sl) { a.mov(reg, Mem::at(RBP, sl)); };
            auto St = [&](int sl, int reg) { a.mov(Mem::at(RBP, sl), reg); };
            auto setC = [&](int sl, uint64_t bits) { a.movImm(RAX, bits); St(sl, RAX); };
            auto xld = [&](int xmm, int sl) { Ld(RAX, sl); a.movqToXmm(xmm, RAX); };
            auto xst = [&](int sl, int xmm) { a.movqFromXmm(RAX, xmm); St(sl, RAX); };
            auto xmov = [&](int dst, int src) { Ld(RAX, src); St(dst, RAX); };
            auto adds = [&](int dst, int x, int y) {
                xld(XMM0, x); xld(XMM1, y); a.addsd(XMM0, XMM1); xst(dst, XMM0);
            };
            auto subs = [&](int dst, int x, int y) {
                xld(XMM0, x); xld(XMM1, y); a.subsd(XMM0, XMM1); xst(dst, XMM0);
            };
            auto muls = [&](int dst, int x, int y) {
                xld(XMM0, x); xld(XMM1, y); a.mulsd(XMM0, XMM1); xst(dst, XMM0);
            };
            auto fmaS = [&](int dst, int n, int m, int add) {
                Ld(RDI, n); Ld(RSI, m); Ld(RDX, add); a.call("x64_fma"); St(dst, RAX);
            };
            auto fmsS = [&](int dst, int n, int m, int sub) {
                Ld(RDI, n); Ld(RSI, m); Ld(RDX, sub); a.call("x64_fmsub"); St(dst, RAX);
            };
            auto emitFrinta = [&](int ySlot, int kSlot, int kdSlot) {
                std::string lUp = a.newLabel("fr_up"), lDown = a.newLabel("fr_down");
                std::string lDone = a.newLabel("fr_done");
                xld(XMM0, ySlot);
                a.cvttsd2si(RAX, XMM0);
                a.cvtsi2sd(XMM1, RAX);
                a.subsd(XMM0, XMM1);
                a.movImm(R11, kHalf); a.movqToXmm(XMM2, R11);
                a.ucomisd(XMM0, XMM2);
                a.jcc(AE, lUp);
                a.movImm(R11, kNegHalf); a.movqToXmm(XMM2, R11);
                a.ucomisd(XMM2, XMM0);
                a.jcc(AE, lDown);
                a.jmp(lDone);
                a.bind(lUp);
                a.inc(RAX);
                a.jmp(lDone);
                a.bind(lDown);
                a.dec(RAX);
                a.bind(lDone);
                St(kSlot, RAX);
                a.cvtsi2sd(XMM1, RAX);
                xst(kdSlot, XMM1);
            };
            auto mulStep = [&](int uSlot, int prevSlot, bool hasPrev, int outSlot) {
                Ld(RAX, sM0); Ld(RCX, uSlot); a.imul(RAX, RCX);
                if (hasPrev) {
                    Ld(RDX, sM1); Ld(R8, prevSlot); a.imul(RDX, R8);
                    a.mov(R9, RAX); a.add(R9, RDX);
                    a.setcc(B, R10); a.movzx8(R10, R10);
                    Ld(R8, sCarry); a.mov(R11, R9); a.add(R11, R8);
                    a.setcc(B, R8); a.movzx8(R8, R8);
                    a.or_(R10, R8);
                    a.mov(RAX, R11);
                } else {
                    Ld(R8, sCarry); a.add(RAX, R8);
                    a.setcc(B, R10); a.movzx8(R10, R10);
                }
                a.mov(RDX, RAX);
                a.movImm(RCX, 0xFFFFFFFFULL);
                a.and_(RDX, RCX);
                St(outSlot, RDX);
                a.shrImm(RAX, 32);
                a.shlImm(R10, 32);
                a.or_(RAX, R10);
                St(sCarry, RAX);
            };

            a.bind("x64_sincos_core");
            a.push(RBP);
            a.mov(RBP, RSP);
            a.subImm(RSP, frame);
            St(sX, RDI);
            a.movImm(RAX, 0x7FFFFFFFFFFFFFFFULL);
            a.mov(RCX, RDI);
            a.and_(RCX, RAX);
            St(sAbs, RCX);
            // constants
            setC(cInvPio2, kInvPio2);
            setC(cPio2_1, kPio2_1);
            setC(cPio2_2, kPio2_2);
            setC(cPio2_3, kPio2_3);
            setC(cPio4, kPio4);
            setC(cNegPio4, kNegPio4);
            setC(cHalf, kHalf);
            setC(cNegHalf, kNegHalf);
            setC(cOne, kOne);
            setC(c2m62, 0x3C10000000000000ULL);
            for (int i = 0; i < 9; ++i) setC(cSin[i], kSin[i]);
            for (int i = 0; i < 9; ++i) setC(cCos[i], kCos[i]);

            const std::string lZero = a.newLabel("sc_zero");
            const std::string lNonFinite = a.newLabel("sc_nonfinite");
            const std::string lNanIn = a.newLabel("sc_nanin");
            const std::string lPh = a.newLabel("sc_ph");
            const std::string lPhB0 = a.newLabel("sc_phb0");
            const std::string lPhShiftDone = a.newLabel("sc_phshift");
            const std::string lPhNoAdj = a.newLabel("sc_phnoadj");
            const std::string lPhAdj = a.newLabel("sc_phadj");
            const std::string lPhNeg = a.newLabel("sc_phneg");
            const std::string lAdj = a.newLabel("sc_adj");
            const std::string lAdjPos = a.newLabel("sc_adjpos");
            const std::string lAdjNeg = a.newLabel("sc_adjneg");
            const std::string lAdjDone = a.newLabel("sc_adjdone");
            const std::string lComputeSC = a.newLabel("sc_compute");
            const std::string lBit1 = a.newLabel("sc_bit1");
            const std::string lDoneSC = a.newLabel("sc_donesc");
            const std::string lEpilogue = a.newLabel("sc_epilogue");

            // zero / nonfinite checks
            Ld(RAX, sAbs);
            a.test(RAX, RAX);
            a.jcc(E, lZero);
            a.movImm(RCX, 0x7FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(AE, lNonFinite);
            a.movImm(RCX, 0x4330000000000000ULL);  // 2^52
            a.cmp(RAX, RCX);
            a.jcc(AE, lPh);

            // ---- Cody-Waite ----
            xld(XMM0, sX);
            xld(XMM1, cInvPio2);
            a.mulsd(XMM0, XMM1);
            xst(sTmpD, XMM0);
            emitFrinta(sTmpD, sK, sKd);
            fmsS(sR, sKd, cPio2_1, sX);
            fmsS(sR, sKd, cPio2_2, sR);
            fmsS(sR, sKd, cPio2_3, sR);
            a.bind(lAdj);
            xld(XMM0, sR); xld(XMM1, cPio4);
            a.ucomisd(XMM0, XMM1); a.jcc(A, lAdjPos);
            xld(XMM0, sR); xld(XMM1, cNegPio4);
            a.ucomisd(XMM1, XMM0); a.jcc(A, lAdjNeg);
            a.jmp(lAdjDone);
            a.bind(lAdjPos);
            subs(sR, sR, cPio2_1);
            subs(sR, sR, cPio2_2);
            Ld(RAX, sK); a.inc(RAX); St(sK, RAX);
            a.jmp(lAdj);
            a.bind(lAdjNeg);
            adds(sR, sR, cPio2_1);
            adds(sR, sR, cPio2_2);
            Ld(RAX, sK); a.dec(RAX); St(sK, RAX);
            a.jmp(lAdj);
            a.bind(lAdjDone);
            Ld(RAX, sK); a.andImm(RAX, 3); St(sQ, RAX);
            a.jmp(lComputeSC);

            // ---- Payne-Hanek (|x| >= 2^52) ----
            a.bind(lPh);
            Ld(RAX, sX); a.shrImm(RAX, 63); St(sSign, RAX);
            Ld(RAX, sAbs); a.shrImm(RAX, 52); a.andImm(RAX, 0x7FF);
            a.subImm(RAX, 1075); St(sE, RAX);
            Ld(RCX, sAbs); a.movImm(RDX, 0x000FFFFFFFFFFFFFULL); a.and_(RCX, RDX);
            a.movImm(RDX, 0x0010000000000000ULL); a.or_(RCX, RDX); St(sM, RCX);
            a.mov(RDX, RCX); a.movImm(RAX, 0xFFFFFFFFULL); a.and_(RDX, RAX); St(sM0, RDX);
            a.shrImm(RCX, 32); St(sM1, RCX);
            // w = E >> 6; b = E & 63
            Ld(RAX, sE); a.mov(RCX, RAX); a.shrImm(RCX, 6);
            a.andImm(RAX, 63); St(sB, RAX);
            a.movAbs(RDX, twoOverPiLabel);
            a.lea(RDX, Mem::indexed(RDX, RCX, 8, 0));
            a.mov(R8, Mem::at(RDX, 0));
            a.mov(R9, Mem::at(RDX, 8));
            a.mov(R10, Mem::at(RDX, 16));
            Ld(RAX, sB); a.test(RAX, RAX); a.jcc(E, lPhB0);
            // Xhi = (A << b) | (B >> (64-b))
            Ld(RAX, sB); a.mov(RCX, RAX);
            a.mov(RDX, R8); a.shlCl(RDX);
            a.movImm(R11, 64); a.sub(R11, RCX); a.mov(RCX, R11);
            a.mov(R11, R9); a.shrCl(R11); a.or_(RDX, R11); St(sXhi, RDX);
            // Xlo = (B << b) | (C >> (64-b))
            Ld(RAX, sB); a.mov(RCX, RAX);
            a.mov(RDX, R9); a.shlCl(RDX);
            a.movImm(R11, 64); a.sub(R11, RCX); a.mov(RCX, R11);
            a.mov(R11, R10); a.shrCl(R11); a.or_(RDX, R11); St(sXlo, RDX);
            a.jmp(lPhShiftDone);
            a.bind(lPhB0);
            St(sXhi, R8);
            St(sXlo, R9);
            a.bind(lPhShiftDone);
            // 32-bit limbs u0..u3
            a.movImm(R9, 0xFFFFFFFFULL);
            Ld(R8, sXlo);
            a.mov(RAX, R8); a.and_(RAX, R9); St(sU0, RAX);
            a.mov(RAX, R8); a.shrImm(RAX, 32); St(sU1, RAX);
            Ld(R8, sXhi);
            a.mov(RAX, R8); a.and_(RAX, R9); St(sU2, RAX);
            a.mov(RAX, R8); a.shrImm(RAX, 32); St(sU3, RAX);
            a.xor_(RAX, RAX); St(sCarry, RAX);
            mulStep(sU0, -1, false, sLimb0);
            mulStep(sU1, sU0, true, sLimb1);
            mulStep(sU2, sU1, true, sLimb2);
            mulStep(sU3, sU2, true, sLimb3);
            // q_raw = (limb3 >> 30) & 3
            Ld(RAX, sLimb3); a.shrImm(RAX, 30); a.andImm(RAX, 3); St(sQraw, RAX);
            // frac = (((limb3 & 0x3FFFFFFF) << 32) | limb2) * 2^-62
            Ld(RAX, sLimb3); a.movImm(RCX, 0x3FFFFFFFULL); a.and_(RAX, RCX);
            a.shlImm(RAX, 32);
            Ld(RCX, sLimb2); a.or_(RAX, RCX);
            a.cvtsi2sd(XMM0, RAX);
            xld(XMM1, c2m62);
            a.mulsd(XMM0, XMM1);
            xld(XMM1, cHalf);  // frac vs 0.5
            a.ucomisd(XMM0, XMM1);
            a.jcc(A, lPhAdj);
            a.jmp(lPhNoAdj);
            a.bind(lPhAdj);
            xld(XMM1, cOne);
            a.subsd(XMM0, XMM1);
            Ld(RAX, sQraw); a.inc(RAX); St(sQraw, RAX);
            a.bind(lPhNoAdj);
            xst(sFrac, XMM0);
            Ld(RAX, sQraw); a.andImm(RAX, 3); St(sQabs, RAX);
            muls(sRabs, sFrac, cPio2_1);
            fmaS(sRabs, sFrac, cPio2_2, sRabs);
            Ld(RAX, sSign); a.test(RAX, RAX); a.jcc(NE, lPhNeg);
            Ld(RAX, sQabs); St(sQ, RAX);
            Ld(RAX, sRabs); St(sR, RAX);
            a.jmp(lComputeSC);
            a.bind(lPhNeg);
            Ld(RAX, sRabs); a.movImm(RCX, kSignBit); a.xor_(RAX, RCX); St(sR, RAX);
            Ld(RAX, sQabs); a.neg(RAX); a.andImm(RAX, 3); St(sQ, RAX);
            a.jmp(lComputeSC);

            // ---- common: sin(r), cos(r), quadrant symmetry ----
            a.bind(lComputeSC);
            muls(sT, sR, sR);
            muls(sV, sR, sT);
            xmov(sPS, cSin[8]);
            for (int i = 7; i >= 0; --i) fmaS(sPS, sPS, sT, cSin[i]);
            fmaS(sS0, sV, sPS, sR);
            xmov(sPC, cCos[8]);
            for (int i = 7; i >= 0; --i) fmaS(sPC, sPC, sT, cCos[i]);
            fmaS(sC0, sT, sPC, cOne);
            // neg_s = s0 ^ signbit; neg_c = c0 ^ signbit
            Ld(RAX, sS0); a.movImm(RCX, kSignBit); a.xor_(RAX, RCX); St(sNegS, RAX);
            Ld(RAX, sC0); a.movImm(RCX, kSignBit); a.xor_(RAX, RCX); St(sNegC, RAX);
            // bit0 select
            xmov(sSin, sS0);
            xmov(sCos, sC0);
            Ld(RAX, sQ); a.andImm(RAX, 1);
            a.test(RAX, RAX);
            a.jcc(E, lBit1);
            xmov(sSin, sC0);
            xmov(sCos, sNegS);
            a.bind(lBit1);
            Ld(RAX, sQ); a.shrImm(RAX, 1); a.andImm(RAX, 1);
            a.test(RAX, RAX);
            a.jcc(E, lDoneSC);
            a.movImm(R8, kSignBit);
            Ld(RAX, sSin); a.xor_(RAX, R8); St(sSin, RAX);
            Ld(RAX, sCos); a.xor_(RAX, R8); St(sCos, RAX);
            a.bind(lDoneSC);
            a.jmp(lEpilogue);

            // ---- special values / epilogue ----
            a.bind(lZero);
            Ld(RAX, sX); St(sSin, RAX);
            a.movImm(RAX, kOne); St(sCos, RAX);
            a.jmp(lEpilogue);
            a.bind(lNonFinite);
            Ld(RAX, sAbs);
            a.movImm(RCX, 0x7FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(NE, lNanIn);
            a.movImm(RAX, 0x7FF8000000000000ULL); St(sSin, RAX); St(sCos, RAX);
            a.jmp(lEpilogue);
            a.bind(lNanIn);
            Ld(RAX, sX); a.movImm(RCX, 0x0008000000000000ULL); a.or_(RAX, RCX);
            St(sSin, RAX); St(sCos, RAX);
            a.bind(lEpilogue);
            Ld(RAX, sSin);
            Ld(RDX, sCos);
            a.mov(RSP, RBP);
            a.pop(RBP);
            a.ret();
        }

        // Public wrappers.
        a.bind("h_rt_sin");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.call("x64_sincos_core");
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind("h_rt_cos");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.call("x64_sincos_core");
        a.mov(RAX, RDX);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.bind("h_rt_tan");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.call("x64_sincos_core");
        a.movqToXmm(XMM0, RAX);
        a.movqToXmm(XMM1, RDX);
        a.divsd(XMM0, XMM1);
        a.movqFromXmm(RAX, XMM0);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();

        // ------------------------------------------------------------------
        // h_rt_log: exact port of the AArch64 reference algorithm.
        // ------------------------------------------------------------------
        {
            const uint64_t kLogCoeffs[11] = {
                0x3FF0000000000000ULL, 0x3FD5555555555555ULL, 0x3FC999999999999AULL,
                0x3FC2492492492492ULL, 0x3FBC71C71C71C71CULL, 0x3FB745D1745D1746ULL,
                0x3FB3B13B13B13B14ULL, 0x3FB1111111111111ULL, 0x3FAE1E1E1E1E1E1EULL,
                0x3FAAF286BCA1AF28ULL, 0x3FA8618618618618ULL};
            int nslots = 0;
            auto S = [&]() { return -8 * (++nslots); };
            const int sX = S(), sAbs = S(), sEf = S(), sE = S(), sEd = S(), sMbits = S();
            const int sU = S(), sT = S(), sP = S(), sLnm = S(), sPhi = S(), sS = S(), sRes = S();
            const int cOne = S(), cSqrt2 = S(), cHalf = S(), cLn2Hi = S(), cLn2Lo = S();
            int cLog[11];
            for (int i = 0; i < 11; ++i) cLog[i] = S();
            const int frame = ((nslots * 8 + 15) / 16) * 16;

            auto Ld = [&](int reg, int sl) { a.mov(reg, Mem::at(RBP, sl)); };
            auto St = [&](int sl, int reg) { a.mov(Mem::at(RBP, sl), reg); };
            auto setC = [&](int sl, uint64_t bits) { a.movImm(RAX, bits); St(sl, RAX); };
            auto xld = [&](int xmm, int sl) { Ld(RAX, sl); a.movqToXmm(xmm, RAX); };
            auto xst = [&](int sl, int xmm) { a.movqFromXmm(RAX, xmm); St(sl, RAX); };
            auto xmov = [&](int dst, int src) { Ld(RAX, src); St(dst, RAX); };
            auto adds = [&](int dst, int x, int y) {
                xld(XMM0, x); xld(XMM1, y); a.addsd(XMM0, XMM1); xst(dst, XMM0);
            };
            auto muls = [&](int dst, int x, int y) {
                xld(XMM0, x); xld(XMM1, y); a.mulsd(XMM0, XMM1); xst(dst, XMM0);
            };
            auto fmaS = [&](int dst, int n, int m, int add) {
                Ld(RDI, n); Ld(RSI, m); Ld(RDX, add); a.call("x64_fma"); St(dst, RAX);
            };

            const std::string lNegInf = a.newLabel("log_neginf");
            const std::string lNan = a.newLabel("log_nan");
            const std::string lNanIn = a.newLabel("log_nanin");
            const std::string lNonFinite = a.newLabel("log_nonfinite");
            const std::string lHaveE = a.newLabel("log_havee");
            const std::string lMOk = a.newLabel("log_mok");
            const std::string lRetRes = a.newLabel("log_retres");
            const std::string lEpilogue = a.newLabel("log_epilogue");

            a.bind("h_rt_log");
            a.push(RBP);
            a.mov(RBP, RSP);
            a.subImm(RSP, frame);
            St(sX, RDI);
            a.movImm(RCX, 0x7FFFFFFFFFFFFFFFULL);
            Ld(RAX, sX);
            a.and_(RAX, RCX);
            St(sAbs, RAX);
            a.test(RAX, RAX);
            a.jcc(E, lNegInf);
            a.movImm(RCX, 0x7FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(AE, lNonFinite);
            Ld(RAX, sX);
            a.shrImm(RAX, 63);
            a.test(RAX, RAX);
            a.jcc(NE, lNan);

            setC(cOne, 0x3FF0000000000000ULL);
            setC(cSqrt2, 0x3FF6A09E667F3BCDULL);
            setC(cHalf, 0x3FE0000000000000ULL);
            setC(cLn2Hi, 0x3FE62E42FEFA3800ULL);
            setC(cLn2Lo, 0x3D2EF35793C76730ULL);
            for (int i = 0; i < 11; ++i) setC(cLog[i], kLogCoeffs[i]);

            Ld(RAX, sX);
            a.shrImm(RAX, 52);
            a.andImm(RAX, 0x7FF);
            St(sEf, RAX);
            a.mov(RCX, RAX);
            a.subImm(RCX, 1023);
            St(sE, RCX);
            a.test(RAX, RAX);
            a.jcc(NE, lHaveE);
            // subnormal: scale by 2^52 (exact), then re-extract
            xld(XMM0, sX);
            a.movImm(R11, 0x4330000000000000ULL);
            a.movqToXmm(XMM1, R11);
            a.mulsd(XMM0, XMM1);
            xst(sX, XMM0);
            Ld(RAX, sX);
            a.shrImm(RAX, 52);
            a.andImm(RAX, 0x7FF);
            a.subImm(RAX, 1075);
            St(sE, RAX);
            a.bind(lHaveE);
            // m bits = 1.frac (normalized)
            Ld(RAX, sX);
            a.movImm(RCX, 0x000FFFFFFFFFFFFFULL);
            a.and_(RAX, RCX);
            a.movImm(RCX, 0x3FF0000000000000ULL);
            a.or_(RAX, RCX);
            St(sMbits, RAX);
            // if m > sqrt2: m *= 0.5, e += 1
            xld(XMM1, sMbits);
            xld(XMM2, cSqrt2);
            a.ucomisd(XMM2, XMM1);
            a.jcc(AE, lMOk);
            xld(XMM1, sMbits);
            xld(XMM2, cHalf);
            a.mulsd(XMM1, XMM2);
            xst(sMbits, XMM1);
            Ld(RAX, sE);
            a.inc(RAX);
            St(sE, RAX);
            a.bind(lMOk);
            // u = (m-1)/(m+1), t = u^2
            xld(XMM0, sMbits);
            xld(XMM1, cOne);
            a.movsd(XMM2, XMM0);
            a.subsd(XMM2, XMM1);
            a.movsd(XMM3, XMM0);
            a.addsd(XMM3, XMM1);
            a.divsd(XMM2, XMM3);
            xst(sU, XMM2);
            a.movsd(XMM3, XMM2);
            a.mulsd(XMM3, XMM2);
            xst(sT, XMM3);
            // P(t) = sum_{k=0..10} t^k/(2k+1)
            xmov(sP, cLog[10]);
            for (int i = 9; i >= 0; --i) fmaS(sP, sP, sT, cLog[i]);
            adds(sLnm, sU, sU);
            muls(sLnm, sLnm, sP);
            Ld(RAX, sE);
            a.cvtsi2sd(XMM0, RAX);
            xst(sEd, XMM0);
            muls(sPhi, sEd, cLn2Hi);
            fmaS(sS, sEd, cLn2Lo, sLnm);
            adds(sRes, sPhi, sS);
            a.jmp(lRetRes);

            a.bind(lNegInf);
            a.movImm(RAX, 0xFFF0000000000000ULL);
            a.jmp(lEpilogue);
            a.bind(lNan);
            a.movImm(RAX, 0x7FF8000000000000ULL);
            a.jmp(lEpilogue);
            a.bind(lNanIn);
            Ld(RAX, sX);
            a.movImm(RCX, 0x0008000000000000ULL);
            a.or_(RAX, RCX);
            a.jmp(lEpilogue);
            a.bind(lNonFinite);
            Ld(RAX, sAbs);
            a.movImm(RCX, 0x000FFFFFFFFFFFFFULL);
            a.and_(RAX, RCX);
            a.test(RAX, RAX);
            a.jcc(NE, lNanIn);
            Ld(RAX, sX);
            a.shrImm(RAX, 63);
            a.test(RAX, RAX);
            a.jcc(NE, lNan);
            a.movImm(RAX, 0x7FF0000000000000ULL);
            a.jmp(lEpilogue);
            a.bind(lRetRes);
            Ld(RAX, sRes);
            a.bind(lEpilogue);
            a.mov(RSP, RBP);
            a.pop(RBP);
            a.ret();
        }

        // ------------------------------------------------------------------
        // h_rt_exp: exact port of the AArch64 reference algorithm.
        // ------------------------------------------------------------------
        {
            const uint64_t kExpCoeffs[15] = {
                0x3FF0000000000000ULL, 0x3FF0000000000000ULL, 0x3FE0000000000000ULL,
                0x3FC5555555555555ULL, 0x3FA5555555555555ULL, 0x3F81111111111111ULL,
                0x3F56C16C16C16C17ULL, 0x3F2A01A01A01A01AULL, 0x3EFA01A01A01A01AULL,
                0x3EC71DE3A556C734ULL, 0x3E927E4FB7789F5CULL, 0x3E5AE64567F544E4ULL,
                0x3E21EED8EFF8D898ULL, 0x3DE6124613A86D09ULL, 0x3DA93974A8C07C9DULL};
            int nslots = 0;
            auto S = [&]() { return -8 * (++nslots); };
            const int sX = S(), sAbs = S(), sY = S(), sK = S(), sKd = S(), sR = S();
            const int sPoly = S(), sRes = S();
            const int c710 = S(), cNeg746 = S(), cLog2E = S(), cLn2Hi = S(), cLn2Lo = S();
            const int cHalf = S(), cNegHalf = S(), c2m1022 = S();
            int cExp[15];
            for (int i = 0; i < 15; ++i) cExp[i] = S();
            const int frame = ((nslots * 8 + 15) / 16) * 16;

            auto Ld = [&](int reg, int sl) { a.mov(reg, Mem::at(RBP, sl)); };
            auto St = [&](int sl, int reg) { a.mov(Mem::at(RBP, sl), reg); };
            auto setC = [&](int sl, uint64_t bits) { a.movImm(RAX, bits); St(sl, RAX); };
            auto xld = [&](int xmm, int sl) { Ld(RAX, sl); a.movqToXmm(xmm, RAX); };
            auto xst = [&](int sl, int xmm) { a.movqFromXmm(RAX, xmm); St(sl, RAX); };
            auto xmov = [&](int dst, int src) { Ld(RAX, src); St(dst, RAX); };
            auto muls = [&](int dst, int x, int y) {
                xld(XMM0, x); xld(XMM1, y); a.mulsd(XMM0, XMM1); xst(dst, XMM0);
            };
            auto fmaS = [&](int dst, int n, int m, int add) {
                Ld(RDI, n); Ld(RSI, m); Ld(RDX, add); a.call("x64_fma"); St(dst, RAX);
            };
            auto fmsS = [&](int dst, int n, int m, int sub) {
                Ld(RDI, n); Ld(RSI, m); Ld(RDX, sub); a.call("x64_fmsub"); St(dst, RAX);
            };
            auto emitFrinta = [&](int ySlot, int kSlot, int kdSlot) {
                std::string lUp = a.newLabel("efr_up"), lDown = a.newLabel("efr_down");
                std::string lDone = a.newLabel("efr_done");
                xld(XMM0, ySlot);
                a.cvttsd2si(RAX, XMM0);
                a.cvtsi2sd(XMM1, RAX);
                a.subsd(XMM0, XMM1);
                // Load the half constants without clobbering RAX (holds t).
                a.movImm(R11, 0x3FE0000000000000ULL);
                a.movqToXmm(XMM2, R11);
                a.ucomisd(XMM0, XMM2);
                a.jcc(AE, lUp);
                a.movImm(R11, 0xBFE0000000000000ULL);
                a.movqToXmm(XMM2, R11);
                a.ucomisd(XMM2, XMM0);
                a.jcc(AE, lDown);
                a.jmp(lDone);
                a.bind(lUp);
                a.inc(RAX);
                a.jmp(lDone);
                a.bind(lDown);
                a.dec(RAX);
                a.bind(lDone);
                St(kSlot, RAX);
                a.cvtsi2sd(XMM1, RAX);
                xst(kdSlot, XMM1);
            };

            const std::string lNonFinite = a.newLabel("exp_nonfinite");
            const std::string lPosInf = a.newLabel("exp_posinf");
            const std::string lZero = a.newLabel("exp_zero");
            const std::string lKBig = a.newLabel("exp_kbig");
            const std::string lKSmall = a.newLabel("exp_ksmall");
            const std::string lNan = a.newLabel("exp_nan");
            const std::string lRet = a.newLabel("exp_ret");

            a.bind("h_rt_exp");
            a.push(RBP);
            a.mov(RBP, RSP);
            a.subImm(RSP, frame);
            St(sX, RDI);
            a.movImm(RCX, 0x7FFFFFFFFFFFFFFFULL);
            Ld(RAX, sX);
            a.and_(RAX, RCX);
            St(sAbs, RAX);
            a.movImm(RCX, 0x7FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(AE, lNonFinite);
            setC(c710, 0x4086300000000000ULL);
            setC(cNeg746, 0xC087500000000000ULL);
            setC(cLog2E, 0x3FF71547652B82FEULL);
            setC(cLn2Hi, 0x3FE62E42FEFA3800ULL);
            setC(cLn2Lo, 0x3D2EF35793C76730ULL);
            setC(cHalf, 0x3FE0000000000000ULL);
            setC(cNegHalf, 0xBFE0000000000000ULL);
            setC(c2m1022, 0x0010000000000000ULL);
            for (int i = 0; i < 15; ++i) setC(cExp[i], kExpCoeffs[i]);

            xld(XMM0, sX);
            xld(XMM1, c710);
            a.ucomisd(XMM0, XMM1);
            a.jcc(A, lPosInf);
            xld(XMM1, cNeg746);
            a.ucomisd(XMM1, XMM0);
            a.jcc(A, lZero);
            // k = frinta(x / ln2), r = x - k*LN2_HI - k*LN2_LO
            muls(sY, sX, cLog2E);
            emitFrinta(sY, sK, sKd);
            fmsS(sR, sKd, cLn2Hi, sX);
            fmsS(sR, sKd, cLn2Lo, sR);
            xmov(sPoly, cExp[14]);
            for (int i = 13; i >= 0; --i) fmaS(sPoly, sPoly, sR, cExp[i]);
            // scale by 2^k
            Ld(RAX, sK);
            a.cmpImm(RAX, 1024);
            a.jcc(GE, lKBig);
            a.cmpImm(RAX, -1022);
            a.jcc(L, lKSmall);
            a.addImm(RAX, 1023);
            a.shlImm(RAX, 52);
            a.movqToXmm(XMM0, RAX);
            xld(XMM1, sPoly);
            a.mulsd(XMM1, XMM0);
            xst(sRes, XMM1);
            a.jmp(lRet);
            a.bind(lKBig);
            Ld(RAX, sK);
            a.cmpImm(RAX, 1024);
            a.jcc(GT, lPosInf);
            // k == 1024: (poly + poly) * 2^1023
            xld(XMM1, sPoly);
            a.addsd(XMM1, XMM1);
            a.movImm(R11, 0x7FE0000000000000ULL);
            a.movqToXmm(XMM0, R11);
            a.mulsd(XMM1, XMM0);
            xst(sRes, XMM1);
            a.jmp(lRet);
            a.bind(lKSmall);
            Ld(RAX, sK);
            a.cmpImm(RAX, -1075);
            a.jcc(L, lZero);
            // (poly * 2^-1022) * 2^(k + 1022)
            xld(XMM1, sPoly);
            xld(XMM2, c2m1022);
            a.mulsd(XMM1, XMM2);
            Ld(RAX, sK);
            a.addImm(RAX, 2045);
            a.shlImm(RAX, 52);
            a.movqToXmm(XMM0, RAX);
            a.mulsd(XMM1, XMM0);
            xst(sRes, XMM1);
            a.jmp(lRet);
            a.bind(lPosInf);
            a.movImm(RAX, 0x7FF0000000000000ULL);
            a.jmp(lRet);
            a.bind(lZero);
            a.xor_(RAX, RAX);
            a.jmp(lRet);
            a.bind(lNonFinite);
            Ld(RAX, sAbs);
            a.movImm(RCX, 0x000FFFFFFFFFFFFFULL);
            a.and_(RAX, RCX);
            a.test(RAX, RAX);
            a.jcc(NE, lNan);
            Ld(RAX, sX);
            a.shrImm(RAX, 63);
            a.test(RAX, RAX);
            a.jcc(NE, lZero);
            a.jmp(lPosInf);
            a.bind(lNan);
            Ld(RAX, sX);
            a.movImm(RCX, 0x0008000000000000ULL);
            a.or_(RAX, RCX);
            a.jmp(lRet);
            a.bind(lRet);
            a.mov(RSP, RBP);
            a.pop(RBP);
            a.ret();
        }

        // ------------------------------------------------------------------
        // h_rt_pow: exact port of the AArch64 reference algorithm.
        // ------------------------------------------------------------------
        {
            int nslots = 0;
            auto S = [&]() { return -8 * (++nslots); };
            const int sX = S(), sY = S(), sAbsX = S(), sAbsY = S(), sSign = S(), sN = S();
            const int sYint = S(), sYodd = S(), sYsmall = S(), sYneg = S();
            const int sNsigned = S(), sNabs = S(), sBase = S(), sRes = S();
            const int cOne = S();
            const int frame = ((nslots * 8 + 15) / 16) * 16;

            auto Ld = [&](int reg, int sl) { a.mov(reg, Mem::at(RBP, sl)); };
            auto St = [&](int sl, int reg) { a.mov(Mem::at(RBP, sl), reg); };
            auto setZero = [&](int sl) { a.xor_(RAX, RAX); St(sl, RAX); };
            auto xld = [&](int xmm, int sl) { Ld(RAX, sl); a.movqToXmm(xmm, RAX); };
            auto xst = [&](int sl, int xmm) { a.movqFromXmm(RAX, xmm); St(sl, RAX); };
            auto xmov = [&](int dst, int src) { Ld(RAX, src); St(dst, RAX); };
            auto muls = [&](int dst, int x, int y) {
                xld(XMM0, x); xld(XMM1, y); a.mulsd(XMM0, XMM1); xst(dst, XMM0);
            };

            const std::string lChkYSnan = a.newLabel("pow_chkysnan");
            const std::string lNotSnan = a.newLabel("pow_notsnan");
            const std::string lOne = a.newLabel("pow_one");
            const std::string lNanX = a.newLabel("pow_nanx");
            const std::string lNanY = a.newLabel("pow_nany");
            const std::string lNan = a.newLabel("pow_nan");
            const std::string lNoM1 = a.newLabel("pow_nom1");
            const std::string lYHuge = a.newLabel("pow_yhuge");
            const std::string lYNonInt = a.newLabel("pow_ynonint");
            const std::string lYDone = a.newLabel("pow_ydone");
            const std::string lXZero = a.newLabel("pow_xzero");
            const std::string lXZeroPos = a.newLabel("pow_xzeropos");
            const std::string lXInf = a.newLabel("pow_xinf");
            const std::string lXInfPos = a.newLabel("pow_xinfpos");
            const std::string lYInf = a.newLabel("pow_yinf");
            const std::string lYInfGt1 = a.newLabel("pow_yinfgt1");
            const std::string lXNegBase = a.newLabel("pow_xneg");
            const std::string lBaseReady = a.newLabel("pow_baseready");
            const std::string lGeneral = a.newLabel("pow_general");
            const std::string lNAbsOk = a.newLabel("pow_nabsok");
            const std::string lIntLoop = a.newLabel("pow_intloop");
            const std::string lSkipMul = a.newLabel("pow_skipmul");
            const std::string lIntDone = a.newLabel("pow_intdone");
            const std::string lIntPos = a.newLabel("pow_intpos");
            const std::string lIntRecip = a.newLabel("pow_intrecip");
            const std::string lIntLoop2 = a.newLabel("pow_intloop2");
            const std::string lSkipMul2 = a.newLabel("pow_skipmul2");
            const std::string lIntDone2 = a.newLabel("pow_intdone2");
            const std::string lApplySign = a.newLabel("pow_applysign");
            const std::string lP0 = a.newLabel("pow_p0");
            const std::string lN0 = a.newLabel("pow_n0");
            const std::string lPInf = a.newLabel("pow_pinf");
            const std::string lNInf = a.newLabel("pow_ninf");
            const std::string lRet = a.newLabel("pow_ret");

            a.bind("h_rt_pow");
            a.push(RBP);
            a.mov(RBP, RSP);
            a.subImm(RSP, frame);
            St(sX, RDI);
            St(sY, RSI);
            a.movImm(RCX, 0x7FFFFFFFFFFFFFFFULL);
            Ld(RAX, sX); a.and_(RAX, RCX); St(sAbsX, RAX);
            Ld(RAX, sY); a.and_(RAX, RCX); St(sAbsY, RAX);
            a.movImm(RAX, 0x3FF0000000000000ULL); St(cOne, RAX);

            // ---- signaling NaN handling (before any special-case shortcut) ----
            Ld(RAX, sAbsX);
            a.movImm(RCX, 0x7FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(LE, lChkYSnan);
            Ld(RAX, sAbsX);
            a.movImm(RDX, 0x0008000000000000ULL);
            a.mov(R8, RAX); a.and_(R8, RDX);
            a.test(R8, R8);
            a.jcc(NE, lChkYSnan);
            Ld(RAX, sX); a.or_(RAX, RDX);
            a.jmp(lRet);
            a.bind(lChkYSnan);
            Ld(RAX, sAbsY);
            a.movImm(RCX, 0x7FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(LE, lNotSnan);
            a.movImm(RDX, 0x0008000000000000ULL);
            a.mov(R8, RAX); a.and_(R8, RDX);
            a.test(R8, R8);
            a.jcc(NE, lNotSnan);
            Ld(RAX, sY); a.or_(RAX, RDX);
            a.jmp(lRet);
            a.bind(lNotSnan);

            // pow(x, ±0) = 1
            Ld(RAX, sAbsY);
            a.test(RAX, RAX);
            a.jcc(E, lOne);
            // pow(1, y) = 1
            Ld(RAX, sX);
            a.movImm(RCX, 0x3FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(E, lOne);
            // quiet NaN propagation: x first, then y
            Ld(RAX, sAbsX);
            a.movImm(RCX, 0x7FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(GT, lNanX);
            Ld(RAX, sAbsY);
            a.movImm(RCX, 0x7FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(GT, lNanY);
            // pow(-1, ±inf) = 1
            Ld(RAX, sX);
            a.movImm(RCX, 0xBFF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(NE, lNoM1);
            Ld(RAX, sAbsY);
            a.movImm(RCX, 0x7FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(E, lOne);
            a.bind(lNoM1);

            // ---- classify y ----
            Ld(RAX, sAbsY);
            a.movImm(RCX, 0x4340000000000000ULL);  // 2^53
            a.cmp(RAX, RCX);
            a.jcc(AE, lYHuge);
            xld(XMM0, sY);
            a.cvttsd2si(RAX, XMM0);
            St(sN, RAX);
            a.cvtsi2sd(XMM1, RAX);
            a.ucomisd(XMM1, XMM0);
            a.jcc(NE, lYNonInt);
            a.movImm(RAX, 1); St(sYint, RAX);
            Ld(RAX, sN); a.andImm(RAX, 1); St(sYodd, RAX);
            a.movImm(RAX, 1); St(sYsmall, RAX);
            a.jmp(lYDone);
            a.bind(lYHuge);
            a.movImm(RAX, 1); St(sYint, RAX);
            setZero(sYodd);
            setZero(sYsmall);
            a.jmp(lYDone);
            a.bind(lYNonInt);
            setZero(sYint);
            setZero(sYodd);
            setZero(sYsmall);
            a.bind(lYDone);
            Ld(RAX, sY); a.shrImm(RAX, 63); St(sYneg, RAX);

            // ---- pow(±0, y) / pow(±inf, y) / pow(x, ±inf) ----
            Ld(RAX, sAbsX);
            a.test(RAX, RAX);
            a.jcc(E, lXZero);
            a.movImm(RCX, 0x7FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(E, lXInf);
            Ld(RAX, sAbsY);
            a.movImm(RCX, 0x7FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(E, lYInf);

            // ---- finite non-zero x, finite y (x != ±1) ----
            Ld(RAX, sX);
            a.movImm(RCX, 0x8000000000000000ULL);
            a.mov(RDX, RAX); a.and_(RDX, RCX);
            a.test(RDX, RDX);
            a.jcc(NE, lXNegBase);
            setZero(sSign);
            a.jmp(lBaseReady);
            a.bind(lXNegBase);
            Ld(RAX, sYint);
            a.test(RAX, RAX);
            a.jcc(E, lNan);
            Ld(RAX, sYodd); St(sSign, RAX);
            Ld(RAX, sX); a.movImm(RCX, 0x7FFFFFFFFFFFFFFFULL); a.and_(RAX, RCX); St(sX, RAX);
            a.bind(lBaseReady);
            Ld(RAX, sYsmall);
            a.test(RAX, RAX);
            a.jcc(E, lGeneral);
            // integer exponent: binary exponentiation
            Ld(RAX, sX); St(sBase, RAX);
            Ld(RAX, cOne); St(sRes, RAX);
            Ld(RAX, sN); St(sNsigned, RAX);
            a.test(RAX, RAX);
            a.jcc(NS, lNAbsOk);
            a.neg(RAX);
            St(sN, RAX);
            a.bind(lNAbsOk);
            Ld(RAX, sN); St(sNabs, RAX);
            a.bind(lIntLoop);
            Ld(RAX, sN);
            a.test(RAX, RAX);
            a.jcc(E, lIntDone);
            a.mov(RCX, RAX); a.andImm(RCX, 1);
            a.test(RCX, RCX);
            a.jcc(E, lSkipMul);
            muls(sRes, sRes, sBase);
            a.bind(lSkipMul);
            Ld(RAX, sN); a.shrImm(RAX, 1); St(sN, RAX);
            a.test(RAX, RAX);
            a.jcc(E, lIntDone);
            muls(sBase, sBase, sBase);
            a.jmp(lIntLoop);
            a.bind(lIntDone);
            Ld(RAX, sNsigned);
            a.test(RAX, RAX);
            a.jcc(NS, lIntPos);
            // negative exponent
            Ld(RAX, sRes);
            a.movImm(RCX, 0x7FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(NE, lIntRecip);
            Ld(RAX, sNabs);
            a.cmpImm(RAX, 4096);
            a.jcc(GT, lGeneral);
            // recompute with base = 1/|x|
            xld(XMM0, sX);
            xld(XMM1, cOne);
            a.divsd(XMM1, XMM0);
            xst(sBase, XMM1);
            xmov(sRes, cOne);
            Ld(RAX, sNabs); St(sN, RAX);
            a.bind(lIntLoop2);
            Ld(RAX, sN);
            a.test(RAX, RAX);
            a.jcc(E, lIntDone2);
            a.mov(RCX, RAX); a.andImm(RCX, 1);
            a.test(RCX, RCX);
            a.jcc(E, lSkipMul2);
            muls(sRes, sRes, sBase);
            a.bind(lSkipMul2);
            Ld(RAX, sN); a.shrImm(RAX, 1); St(sN, RAX);
            a.test(RAX, RAX);
            a.jcc(E, lIntDone2);
            muls(sBase, sBase, sBase);
            a.jmp(lIntLoop2);
            a.bind(lIntDone2);
            a.jmp(lApplySign);
            a.bind(lIntRecip);
            xld(XMM0, sRes);
            xld(XMM1, cOne);
            a.divsd(XMM1, XMM0);
            xst(sRes, XMM1);
            a.jmp(lApplySign);
            a.bind(lIntPos);
            a.jmp(lApplySign);
            a.bind(lGeneral);
            Ld(RDI, sX);
            a.call("h_rt_log");
            a.movqToXmm(XMM0, RAX);
            xld(XMM1, sY);
            a.mulsd(XMM0, XMM1);
            a.movqFromXmm(RDI, XMM0);
            a.call("h_rt_exp");
            St(sRes, RAX);
            a.jmp(lApplySign);
            a.bind(lApplySign);
            Ld(RAX, sRes);
            Ld(RCX, sSign);
            a.test(RCX, RCX);
            a.jcc(E, lRet);
            a.movImm(RDX, 0x8000000000000000ULL);
            a.xor_(RAX, RDX);
            a.jmp(lRet);

            // ---- pow(±0, y) ----
            a.bind(lXZero);
            Ld(RAX, sX);
            a.movImm(RCX, 0x8000000000000000ULL);
            a.mov(RDX, RAX); a.and_(RDX, RCX);
            a.test(RDX, RDX);
            a.jcc(E, lXZeroPos);
            Ld(RAX, sYodd);
            a.test(RAX, RAX);
            a.jcc(E, lXZeroPos);
            Ld(RAX, sYneg);
            a.test(RAX, RAX);
            a.jcc(NE, lNInf);
            a.jmp(lN0);
            a.bind(lXZeroPos);
            Ld(RAX, sYneg);
            a.test(RAX, RAX);
            a.jcc(NE, lPInf);
            a.jmp(lP0);
            // ---- pow(±inf, y) ----
            a.bind(lXInf);
            Ld(RAX, sX);
            a.movImm(RCX, 0x8000000000000000ULL);
            a.mov(RDX, RAX); a.and_(RDX, RCX);
            a.test(RDX, RDX);
            a.jcc(E, lXInfPos);
            Ld(RAX, sYodd);
            a.test(RAX, RAX);
            a.jcc(E, lXInfPos);
            Ld(RAX, sYneg);
            a.test(RAX, RAX);
            a.jcc(NE, lN0);
            a.jmp(lNInf);
            a.bind(lXInfPos);
            Ld(RAX, sYneg);
            a.test(RAX, RAX);
            a.jcc(NE, lP0);
            a.jmp(lPInf);
            // ---- pow(x, ±inf) ----
            a.bind(lYInf);
            Ld(RAX, sAbsX);
            a.movImm(RCX, 0x3FF0000000000000ULL);
            a.cmp(RAX, RCX);
            a.jcc(A, lYInfGt1);
            Ld(RAX, sYneg);
            a.test(RAX, RAX);
            a.jcc(NE, lPInf);
            a.jmp(lP0);
            a.bind(lYInfGt1);
            Ld(RAX, sYneg);
            a.test(RAX, RAX);
            a.jcc(NE, lP0);
            a.jmp(lPInf);

            // ---- special results ----
            a.bind(lOne);
            a.movImm(RAX, 0x3FF0000000000000ULL);
            a.jmp(lRet);
            a.bind(lNan);
            a.movImm(RAX, 0x7FF8000000000000ULL);
            a.jmp(lRet);
            a.bind(lNanX);
            Ld(RAX, sX);
            a.movImm(RCX, 0x0008000000000000ULL);
            a.or_(RAX, RCX);
            a.jmp(lRet);
            a.bind(lNanY);
            Ld(RAX, sY);
            a.movImm(RCX, 0x0008000000000000ULL);
            a.or_(RAX, RCX);
            a.jmp(lRet);
            a.bind(lP0);
            a.xor_(RAX, RAX);
            a.jmp(lRet);
            a.bind(lN0);
            a.movImm(RAX, 0x8000000000000000ULL);
            a.jmp(lRet);
            a.bind(lPInf);
            a.movImm(RAX, 0x7FF0000000000000ULL);
            a.jmp(lRet);
            a.bind(lNInf);
            a.movImm(RAX, 0xFFF0000000000000ULL);
            a.bind(lRet);
            a.mov(RSP, RBP);
            a.pop(RBP);
            a.ret();
        }

    }
    // ------------------------------------------------------------------
    // h_rt_str_parse_float(RDI=String) -> Option<Float>.
    // std::stod semantics (whole string consumed, leading whitespace
    // allowed): decimal, hex-float, inf/infinity, nan/nan(...).
    // Decimal conversion is correctly rounded (round-half-to-even) using
    // exact 32-bit-limb big integers; a non-zero exact value below DBL_MIN
    // or a value rounding to infinity yields None (glibc ERANGE), matching
    // the ARM64 runtime.  Exactly representable subnormal hex values are
    // Some; inexact subnormal hex values are None.
    // ------------------------------------------------------------------
    {
        const int P_S = -48, P_LEN = -56, P_POS = -64, P_SIGN = -72;
        // hex state
        const int H_M = -80, H_K = -88, H_T = -96, H_TAIL = -104, H_AD = -112,
                  H_I = -120, H_FIRST = -128, H_EXP = -136, H_E2 = -144, H_L = -152;
        // decimal state
        const int D_M = -80, D_FLEN = -88, D_SCNT = -96, D_STICKY = -104,
                  D_AD = -112, D_ANY = -120, D_EXP = -128, D_E10 = -136,
                  D_K = -144, D_B = -152, D_MSB = -160, D_T0 = -168,
                  D_T1 = -176, D_T2 = -184, D_T3 = -192, D_T4 = -200,
                  D_T5 = -208, D_T6 = -216, D_L = -224;
        const int N_OFF = -544, D_OFF = -864, R_OFF = -1184, DS_OFF = -1504, PFRAME = 1520;
        auto LD = [&](int reg, int off) { a.mov(reg, Mem::at(RBP, off)); };
        auto ST = [&](int off, int reg) { a.mov(Mem::at(RBP, off), reg); };
        a.bind("h_rt_str_parse_float_core");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, PFRAME);
        a.mov(Mem::at(RBP, -8), RBX);
        a.mov(Mem::at(RBP, -16), R12);
        a.mov(Mem::at(RBP, -24), R13);
        a.mov(Mem::at(RBP, -32), R14);
        a.mov(Mem::at(RBP, -40), R15);
        a.lea(R12, Mem::at(RBP, N_OFF));
        a.lea(R13, Mem::at(RBP, D_OFF));
        a.lea(R14, Mem::at(RBP, R_OFF));
        a.lea(R15, Mem::at(RBP, DS_OFF));

        std::string lInvalid = a.newLabel("pf_invalid");
        std::string lRetSome = a.newLabel("pf_retsome");
        std::string lRetOver = a.newLabel("pf_retover");
        std::string lRetUnder = a.newLabel("pf_retunder");
        std::string lRetUnderZero = a.newLabel("pf_retunderzero");
        std::string lEpilogue = a.newLabel("pf_epilogue");
        std::string lDone = a.newLabel("pf_done");
        a.mov(Mem::at(RBP, P_S), RDI);
        a.mov(R8, Mem::at(RDI, -8));
        ST(P_LEN, R8);
        a.movImm(R9, 0);
        ST(P_POS, R9);
        ST(P_SIGN, R9);

        // ---- leading whitespace ----
        std::string lWs = a.newLabel("pf_ws");
        std::string lWsAdv = a.newLabel("pf_wsadv");
        std::string lWsDone = a.newLabel("pf_wsdone");
        a.bind(lWs);
        LD(R8, P_POS);
        LD(R9, P_LEN);
        a.cmp(R8, R9);
        a.jcc(AE, lInvalid);
        LD(R10, P_S);
        a.ldrb(RAX, Mem::indexed(R10, R8, 1, 0));
        a.cmpImm(RAX, 32);
        a.jcc(E, lWsAdv);
        a.cmpImm(RAX, 9);
        a.jcc(B, lWsDone);
        a.cmpImm(RAX, 13);
        a.jcc(A, lWsDone);
        a.bind(lWsAdv);
        a.inc(R8);
        ST(P_POS, R8);
        a.jmp(lWs);
        a.bind(lWsDone);

        // ---- sign ----
        std::string lPlusChk = a.newLabel("pf_pluschk");
        std::string lAfterSign = a.newLabel("pf_aftersign");
        LD(R10, P_S);
        a.ldrb(RAX, Mem::indexed(R10, R8, 1, 0));
        a.cmpImm(RAX, 45);
        a.jcc(NE, lPlusChk);
        a.movImm(R9, 0x8000000000000000ULL);
        ST(P_SIGN, R9);
        a.inc(R8);
        ST(P_POS, R8);
        a.jmp(lAfterSign);
        a.bind(lPlusChk);
        a.cmpImm(RAX, 43);
        a.jcc(NE, lAfterSign);
        a.inc(R8);
        ST(P_POS, R8);
        a.bind(lAfterSign);
        LD(R9, P_LEN);
        a.cmp(R8, R9);
        a.jcc(AE, lInvalid);
        a.ldrb(RCX, Mem::indexed(R10, R8, 1, 0));
        std::string lLc = a.newLabel("pf_lc");
        a.cmpImm(RCX, 65);
        a.jcc(L, lLc);
        a.cmpImm(RCX, 90);
        a.jcc(G, lLc);
        a.addImm(RCX, 32);
        a.bind(lLc);

        std::string lTryInf = a.newLabel("pf_tryinf");
        std::string lTryNan = a.newLabel("pf_trynan");
        std::string lTryDec = a.newLabel("pf_trydec");
        a.cmpImm(RCX, 105);
        a.jcc(E, lTryInf);
        a.cmpImm(RCX, 110);
        a.jcc(E, lTryNan);
        a.jmp(lTryDec);

        // ---- inf / infinity ----
        auto emitCiCmp = [&](const char* lit, const std::string& failLbl) {
            for (size_t k = 0; lit[k]; ++k) {
                std::string noUp = a.newLabel("pf_ci");
                a.mov(R11, R8);
                a.addImm(R11, static_cast<int32_t>(k));
                LD(R10, P_S);
                a.ldrb(RAX, Mem::indexed(R10, R11, 1, 0));
                a.cmpImm(RAX, 65);
                a.jcc(L, noUp);
                a.cmpImm(RAX, 90);
                a.jcc(G, noUp);
                a.addImm(RAX, 32);
                a.bind(noUp);
                a.cmpImm(RAX, static_cast<int32_t>(static_cast<unsigned char>(lit[k])));
                a.jcc(NE, failLbl);
            }
        };
        {
            std::string lInf3 = a.newLabel("pf_inf3");
            std::string lInf8 = a.newLabel("pf_inf8");
            std::string lInfOk = a.newLabel("pf_infok");
            a.bind(lTryInf);
            LD(R9, P_LEN);
            a.sub(R9, R8);
            a.cmpImm(R9, 3);
            a.jcc(E, lInf3);
            a.cmpImm(R9, 8);
            a.jcc(E, lInf8);
            a.jmp(lInvalid);
            a.bind(lInf3);
            emitCiCmp("inf", lInvalid);
            a.jmp(lInfOk);
            a.bind(lInf8);
            emitCiCmp("infinity", lInvalid);
            a.bind(lInfOk);
            LD(RAX, P_SIGN);
            a.movImm(R9, 0x7FF0000000000000ULL);
            a.or_(RAX, R9);
            a.jmp(lRetSome);
        }

        // ---- nan / nan(...) ----
        {
            std::string lNanPlain = a.newLabel("pf_nanplain");
            std::string lNanPayload = a.newLabel("pf_nanpayload");
            std::string lNanCheck = a.newLabel("pf_nancheck");
            std::string lNanNext = a.newLabel("pf_nannext");
            std::string lNanOk = a.newLabel("pf_nanok");
            a.bind(lTryNan);
            emitCiCmp("nan", lInvalid);
            LD(R9, P_LEN);
            a.mov(R10, R8);
            a.addImm(R10, 3);
            a.cmp(R10, R9);
            a.jcc(E, lNanPlain);
            LD(R10, P_S);
            a.mov(R11, R8);
            a.addImm(R11, 3);
            a.ldrb(RAX, Mem::indexed(R10, R11, 1, 0));
            a.cmpImm(RAX, 40);  // '('
            a.jcc(NE, lInvalid);
            a.mov(R11, R9);
            a.dec(R11);
            a.ldrb(RAX, Mem::indexed(R10, R11, 1, 0));
            a.cmpImm(RAX, 41);  // ')'
            a.jcc(NE, lInvalid);
            a.movImm(R11, 4);  // offset from R8
            a.bind(lNanCheck);
            LD(R9, P_LEN);
            a.dec(R9);  // must stay below len-1 (the ')')
            a.mov(R10, R8);
            a.add(R10, R11);
            a.cmp(R10, R9);
            a.jcc(AE, lNanPayload);
            LD(R9, P_S);
            a.ldrb(RAX, Mem::indexed(R9, R10, 1, 0));
            std::string lCheckDigit = a.newLabel("pf_nandigit");
            a.cmpImm(RAX, 48);
            a.jcc(B, lCheckDigit);
            a.cmpImm(RAX, 57);
            a.jcc(LE, lNanNext);
            a.bind(lCheckDigit);
            a.cmpImm(RAX, 65);
            a.jcc(B, lInvalid);
            a.cmpImm(RAX, 90);
            a.jcc(LE, lNanNext);
            a.cmpImm(RAX, 95);
            a.jcc(E, lNanNext);
            a.cmpImm(RAX, 97);
            a.jcc(B, lInvalid);
            a.cmpImm(RAX, 122);
            a.jcc(G, lInvalid);
            a.bind(lNanNext);
            a.inc(R11);
            a.jmp(lNanCheck);
            a.bind(lNanPayload);
            // at least one payload char: len >= pos + 5
            LD(R9, P_LEN);
            a.mov(R10, R8);
            a.addImm(R10, 5);
            a.cmp(R10, R9);
            a.jcc(A, lInvalid);
            a.jmp(lNanOk);
            a.bind(lNanPlain);
            a.bind(lNanOk);
            LD(RAX, P_SIGN);
            a.movImm(R9, 0x7FF8000000000000ULL);
            a.or_(RAX, R9);
            a.jmp(lRetSome);
        }

        // ---- hex or decimal decision ----
        {
            std::string lHexGo = a.newLabel("pf_hexgo");
            std::string lDecGo = a.newLabel("pf_decgo");
            a.bind(lTryDec);
            LD(R8, P_POS);  // current pos
            LD(R9, P_S);
            a.ldrb(RAX, Mem::indexed(R9, R8, 1, 0));
            a.cmpImm(RAX, 48);
            a.jcc(NE, lDecGo);
            a.mov(R10, R8);
            a.inc(R10);
            LD(R11, P_LEN);
            a.cmp(R10, R11);
            a.jcc(AE, lDecGo);
            a.ldrb(RAX, Mem::indexed(R9, R10, 1, 0));
            a.cmpImm(RAX, 120);  // 'x'
            a.jcc(E, lHexGo);
            a.cmpImm(RAX, 88);   // 'X'
            a.jcc(E, lHexGo);
            a.jmp(lDecGo);

            // ============================ hex path ============================
            a.bind(lHexGo);
            LD(RAX, P_POS);
            a.addImm(RAX, 2);
            ST(P_POS, RAX);
            a.movImm(R9, 0);
            ST(H_M, R9);
            ST(H_K, R9);
            ST(H_T, R9);
            ST(H_TAIL, R9);
            ST(H_AD, R9);
            ST(H_I, R9);
            ST(H_FIRST, R9);
            std::string lHLoop = a.newLabel("hx_loop");
            std::string lHDigit = a.newLabel("hx_digit");
            std::string lHOk = a.newLabel("hx_ok");
            std::string lHNext = a.newLabel("hx_next");
            std::string lHDone = a.newLabel("hx_done");
            std::string lHNotLead = a.newLabel("hx_notlead");
            std::string lHTail = a.newLabel("hx_tail");
            std::string lHHaveI = a.newLabel("hx_havei");
            a.bind(lHLoop);
            LD(R8, P_POS);
            LD(R9, P_LEN);
            a.cmp(R8, R9);
            a.jcc(AE, lHDone);
            LD(R10, P_S);
            a.ldrb(RCX, Mem::indexed(R10, R8, 1, 0));
            a.cmpImm(RCX, 46);
            a.jcc(NE, lHDigit);
            LD(RAX, H_AD);
            a.test(RAX, RAX);
            a.jcc(NE, lHDone);
            a.movImm(RAX, 1);
            ST(H_AD, RAX);
            LD(RAX, H_T);
            ST(H_I, RAX);
            a.inc(R8);
            ST(P_POS, R8);
            a.jmp(lHLoop);
            a.bind(lHDigit);
            a.mov(R11, RCX);
            a.subImm(R11, 48);
            a.cmpImm(R11, 9);
            a.jcc(BE, lHOk);
            a.cmpImm(RCX, 65);
            a.jcc(L, lHDigit + "_low");
            a.cmpImm(RCX, 90);
            a.jcc(G, lHDigit + "_low");
            a.addImm(RCX, 32);
            a.bind(lHDigit + "_low");
            a.mov(R11, RCX);
            a.subImm(R11, 97);
            a.cmpImm(R11, 5);
            a.jcc(A, lHDone);
            a.addImm(R11, 10);
            a.bind(lHOk);
            a.inc(R8);
            ST(P_POS, R8);
            LD(RAX, H_K);
            a.test(RAX, RAX);
            a.jcc(NE, lHNotLead);
            a.test(R11, R11);
            a.jcc(E, lHNext);
            ST(H_M, R11);
            a.movImm(RAX, 1);
            ST(H_K, RAX);
            LD(RAX, H_T);
            ST(H_FIRST, RAX);
            a.jmp(lHNext);
            a.bind(lHNotLead);
            a.cmpImm(RAX, 15);
            a.jcc(GE, lHTail);
            LD(R9, H_M);
            a.shlImm(R9, 4);
            a.add(R9, R11);
            ST(H_M, R9);
            LD(RAX, H_K);
            a.inc(RAX);
            ST(H_K, RAX);
            a.jmp(lHNext);
            a.bind(lHTail);
            a.test(R11, R11);
            a.jcc(E, lHNext);
            a.movImm(RAX, 1);
            ST(H_TAIL, RAX);
            a.bind(lHNext);
            LD(RAX, H_T);
            a.inc(RAX);
            ST(H_T, RAX);
            a.jmp(lHLoop);
            a.bind(lHDone);
            LD(RAX, H_T);
            a.test(RAX, RAX);
            a.jcc(E, lInvalid);
            LD(RAX, H_AD);
            a.test(RAX, RAX);
            a.jcc(NE, lHHaveI);
            LD(RAX, H_T);
            ST(H_I, RAX);
            a.bind(lHHaveI);
            // optional p/P exponent
            a.movImm(R9, 0);   // magnitude
            a.movImm(R10, 0);  // negative flag
            std::string lHNoExp = a.newLabel("hx_noexp");
            std::string lHExpSeen = a.newLabel("hx_expseen");
            std::string lHExpPlus = a.newLabel("hx_expplus");
            std::string lHExpDig = a.newLabel("hx_expdig");
            std::string lHExpLoop = a.newLabel("hx_exploop");
            std::string lHExpDone = a.newLabel("hx_expdone");
            std::string lHExpSkip = a.newLabel("hx_expskip");
            LD(R8, P_POS);
            LD(RAX, P_LEN);
            a.cmp(R8, RAX);
            a.jcc(AE, lHNoExp);
            LD(R11, P_S);
            a.ldrb(RCX, Mem::indexed(R11, R8, 1, 0));
            a.cmpImm(RCX, 112);
            a.jcc(E, lHExpSeen);
            a.cmpImm(RCX, 80);
            a.jcc(NE, lHNoExp);
            a.bind(lHExpSeen);
            a.inc(R8);
            ST(P_POS, R8);
            a.cmp(R8, RAX);
            a.jcc(AE, lInvalid);
            a.ldrb(RCX, Mem::indexed(R11, R8, 1, 0));
            a.cmpImm(RCX, 45);
            a.jcc(NE, lHExpPlus);
            a.movImm(R10, 1);
            a.inc(R8);
            ST(P_POS, R8);
            a.jmp(lHExpDig);
            a.bind(lHExpPlus);
            a.cmpImm(RCX, 43);
            a.jcc(NE, lHExpDig);
            a.inc(R8);
            ST(P_POS, R8);
            a.bind(lHExpDig);
            a.movImm(R11, 0);  // digit count
            a.bind(lHExpLoop);
            LD(R8, P_POS);
            LD(RAX, P_LEN);
            a.cmp(R8, RAX);
            a.jcc(AE, lHExpDone);
            LD(RAX, P_S);
            a.ldrb(RCX, Mem::indexed(RAX, R8, 1, 0));
            a.subImm(RCX, 48);
            a.cmpImm(RCX, 9);
            a.jcc(A, lHExpDone);
            a.cmpImm(R9, 1000000);
            a.jcc(AE, lHExpSkip);
            a.movImm(RAX, 10);
            a.imul(R9, RAX);
            a.add(R9, RCX);
            a.cmpImm(R9, 1000000);
            a.jcc(LE, lHExpSkip);
            a.movImm(R9, 1000000);
            a.bind(lHExpSkip);
            a.inc(R11);
            a.inc(R8);
            ST(P_POS, R8);
            a.jmp(lHExpLoop);
            a.bind(lHExpDone);
            a.test(R11, R11);
            a.jcc(E, lInvalid);
            a.test(R10, R10);
            a.jcc(E, lHNoExp);
            a.neg(R9);
            a.bind(lHNoExp);
            ST(H_EXP, R9);
            LD(R8, P_POS);
            LD(RAX, P_LEN);
            a.cmp(R8, RAX);
            a.jcc(NE, lInvalid);
            // zero significand -> signed zero
            LD(RAX, H_M);
            a.test(RAX, RAX);
            a.jcc(NE, lHNoExp + "_nz");
            LD(RAX, P_SIGN);
            a.jmp(lRetSome);
            a.bind(lHNoExp + "_nz");
            // L = bitlen(m)
            a.mov(R8, RAX);
            a.movImm(R9, 0);
            std::string lHBl = a.newLabel("hx_bl");
            std::string lHBlDone = a.newLabel("hx_bldone");
            a.bind(lHBl);
            a.test(R8, R8);
            a.jcc(E, lHBlDone);
            a.shrImm(R8, 1);
            a.inc(R9);
            a.jmp(lHBl);
            a.bind(lHBlDone);
            ST(H_L, R9);
            // e2 = 4*(I - firstIdx - k) + exp
            LD(R10, H_I);
            LD(R11, H_FIRST);
            a.sub(R10, R11);
            LD(R11, H_K);
            a.sub(R10, R11);
            a.shlImm(R10, 2);
            LD(R11, H_EXP);
            a.add(R10, R11);
            ST(H_E2, R10);
            // msb = L - 1 + e2 -> R11
            LD(R11, H_L);
            a.dec(R11);
            a.add(R11, R10);
            ST(H_E2 + 8, R11);  // NOTE: H_E2+8 = -136 collides with H_EXP; use H_L+8=-144 slot
            // (msb stored in H_E2 + 8 == -136 == H_EXP slot; exponent no longer needed)
            a.cmpImm(R11, 1023);
            a.jcc(G, lRetOver);  // overflow
            a.cmpImm(R11, -1022);
            a.jcc(L, lHNoExp + "_sub");
            // normal: round m (with tail sticky) to 53 significant bits
            std::string lHNormReady = a.newLabel("hx_normready");
            std::string lHNormBig = a.newLabel("hx_normbig");
            a.mov(R8, RAX);  // m (reload; RAX may be stale) -> reload
            LD(R8, H_M);
            LD(R9, H_L);
            a.cmpImm(R9, 53);
            a.jcc(G, lHNormBig);
            // mant = m << (53 - L)
            a.movImm(R10, 53);
            a.sub(R10, R9);
            a.mov(RCX, R10);
            a.shlCl(R8);  // mant
            a.jmp(lHNormReady);
            a.bind(lHNormBig);
            // s = L - 53
            a.mov(R10, R9);
            a.subImm(R10, 53);
            a.mov(RCX, R10);
            a.mov(R8, Mem::at(RBP, H_M));
            a.shrCl(R8);  // mant
            // guard = (m >> (s-1)) & 1 ; low = m & ((1<<(s-1))-1)
            a.mov(R9, R10);
            a.dec(R9);  // s-1
            LD(R11, H_M);
            a.mov(RCX, R9);
            a.mov(RAX, R11);
            a.shrCl(RAX);
            a.andImm(RAX, 1);  // guard
            a.movImm(RCX, 1);
            // compute mask: (1 << (s-1)) - 1 with count R9; shl needs CL
            a.movImm(RDX, 1);
            a.mov(RCX, R9);
            a.shlCl(RDX);
            a.dec(RDX);
            a.and_(R11, RDX);
            a.test(R11, R11);
            a.movImm(RDX, 0);
            a.jcc(E, lHNormBig + "_nz");
            a.movImm(RDX, 1);
            a.bind(lHNormBig + "_nz");
            LD(RCX, H_TAIL);
            a.or_(RDX, RCX);  // sticky
            a.test(RAX, RAX);
            a.jcc(E, lHNormReady);
            a.test(RDX, RDX);
            a.jcc(NE, lHNormBig + "_up");
            a.testImm(R8, 1);
            a.jcc(E, lHNormReady);
            a.bind(lHNormBig + "_up");
            a.inc(R8);
            a.bind(lHNormReady);
            // carry out of 53-bit mantissa
            a.movImm(R10, 1ULL << 53);
            a.cmp(R8, R10);
            a.jcc(NE, lHNormReady + "_nocarry");
            a.shrImm(R8, 1);
            LD(R11, H_E2 + 8);
            a.inc(R11);
            ST(H_E2 + 8, R11);
            a.bind(lHNormReady + "_nocarry");
            LD(R11, H_E2 + 8);  // msb
            a.cmpImm(R11, 1023);
            a.jcc(G, lRetOver);
            a.addImm(R11, 1023);
            a.shlImm(R11, 52);
            a.movImm(R10, 0x000FFFFFFFFFFFFFULL);
            a.and_(R8, R10);
            a.or_(R8, R11);
            LD(RAX, P_SIGN);
            a.or_(R8, RAX);
            a.mov(RAX, R8);
            a.jmp(lRetSome);
            // subnormal / underflow
            a.bind(lHNoExp + "_sub");
            LD(R10, H_E2);       // e2
            a.addImm(R10, 1074);  // shift
            a.test(R10, R10);
            a.jcc(S, lHNoExp + "_subneg");
            // shift >= 0: exact
            LD(R8, H_M);
            a.mov(RCX, R10);
            a.shlCl(R8);
            LD(RAX, P_SIGN);
            a.or_(R8, RAX);
            a.mov(RAX, R8);
            a.jmp(lRetSome);
            a.bind(lHNoExp + "_subneg");
            a.neg(R10);  // sh
            a.cmpImm(R10, 64);
            a.jcc(GE, lHNoExp + "_subzero");  // far below half min subnormal
            LD(R8, H_M);
            a.mov(RCX, R10);
            a.mov(RAX, R8);
            a.shrCl(RAX);  // mant (use RAX)
            // save mant in R8
            a.mov(R8, RAX);
            // rem = m & ((1<<sh)-1)
            a.movImm(RDX, 1);
            a.mov(RCX, R10);
            a.shlCl(RDX);
            a.dec(RDX);
            LD(R11, H_M);
            a.and_(R11, RDX);  // rem
            // half = 1 << (sh-1)
            a.mov(R9, R10);
            a.dec(R9);
            a.movImm(RDX, 1);
            a.mov(RCX, R9);
            a.shlCl(RDX);  // half
            // compare rem vs half
            a.cmp(R11, RDX);
            a.jcc(G, lHNoExp + "_subup");
            a.jcc(L, lHNoExp + "_subdown");
            LD(RAX, H_TAIL);
            a.test(RAX, RAX);
            a.jcc(NE, lHNoExp + "_subup");
            a.testImm(R8, 1);
            a.jcc(E, lHNoExp + "_subdown");
            a.bind(lHNoExp + "_subup");
            a.inc(R8);
            a.bind(lHNoExp + "_subdown");
            LD(RAX, H_TAIL);
            a.test(RAX, RAX);
            a.jcc(NE, lHNoExp + "_subinexact");
            a.test(R11, R11);
            a.jcc(NE, lHNoExp + "_subinexact");
            LD(RAX, P_SIGN);
            a.or_(R8, RAX);
            a.mov(RAX, R8);
            a.jmp(lRetSome);
            a.bind(lHNoExp + "_subinexact");
            LD(RAX, P_SIGN);
            a.or_(R8, RAX);
            a.mov(RAX, R8);
            a.jmp(lRetUnder);
            a.bind(lHNoExp + "_subzero");
            LD(RAX, P_SIGN);
            a.jmp(lRetUnder);

            // ============================ decimal path ============================
            a.bind(lDecGo);
            a.movImm(R9, 0);
            ST(D_M, R9);
            ST(D_FLEN, R9);
            ST(D_SCNT, R9);
            ST(D_STICKY, R9);
            ST(D_AD, R9);
            ST(D_ANY, R9);
            std::string lDLoop = a.newLabel("pf_decloop");
            std::string lDDot = a.newLabel("pf_dot");
            std::string lDDone = a.newLabel("pf_decdone");
            std::string lDNoFrac = a.newLabel("pf_nofrac");
            a.bind(lDLoop);
            LD(R8, P_POS);
            LD(R9, P_LEN);
            a.cmp(R8, R9);
            a.jcc(AE, lDDone);
            LD(R10, P_S);
            a.ldrb(RCX, Mem::indexed(R10, R8, 1, 0));
            a.cmpImm(RCX, 46);
            a.jcc(E, lDDot);
            a.mov(R11, RCX);
            a.subImm(R11, 48);
            a.cmpImm(R11, 9);
            a.jcc(A, lDDone);
            a.inc(R8);
            ST(P_POS, R8);
            a.movImm(RAX, 1);
            ST(D_ANY, RAX);
            LD(RAX, D_AD);
            a.test(RAX, RAX);
            a.jcc(E, lDNoFrac);
            LD(RAX, D_FLEN);
            a.inc(RAX);
            ST(D_FLEN, RAX);
            a.bind(lDNoFrac);
            LD(RAX, D_SCNT);
            a.test(RAX, RAX);
            a.jcc(NE, lDDone + "_acc");
            a.test(R11, R11);
            a.jcc(E, lDLoop);  // leading zero
            a.bind(lDDone + "_acc");
            a.cmpImm(RAX, 19);
            a.jcc(GE, lDDone + "_many");
            LD(R10, D_M);
            a.movImm(RDX, 10);
            a.imul(R10, RDX);
            a.add(R10, R11);
            ST(D_M, R10);
            a.inc(RAX);
            ST(D_SCNT, RAX);
            a.jmp(lDLoop);
            a.bind(lDDone + "_many");
            a.test(R11, R11);
            a.jcc(E, lDDone + "_manyzero");
            a.movImm(R10, 1);
            ST(D_STICKY, R10);
            a.bind(lDDone + "_manyzero");
            a.inc(RAX);
            ST(D_SCNT, RAX);
            a.jmp(lDLoop);
            a.bind(lDDot);
            LD(RAX, D_AD);
            a.test(RAX, RAX);
            a.jcc(NE, lDDone);
            a.movImm(RAX, 1);
            ST(D_AD, RAX);
            a.inc(R8);
            ST(P_POS, R8);
            a.jmp(lDLoop);
            a.bind(lDDone);
            LD(RAX, D_ANY);
            a.test(RAX, RAX);
            a.jcc(E, lInvalid);
            // optional e/E exponent (magnitude saturated at 1e15)
            a.movImm(R9, 0);
            a.movImm(R10, 0);
            std::string lDNoExp = a.newLabel("pf_noexp");
            std::string lDExpSeen = a.newLabel("pf_expseen");
            std::string lDExpPlus = a.newLabel("pf_expplus");
            std::string lDExpDig = a.newLabel("pf_expdigits");
            std::string lDExpLoop = a.newLabel("pf_exploop");
            std::string lDExpDone = a.newLabel("pf_expdone");
            std::string lDExpSkip = a.newLabel("pf_expskip");
            LD(R8, P_POS);
            LD(RAX, P_LEN);
            a.cmp(R8, RAX);
            a.jcc(AE, lDNoExp);
            LD(R11, P_S);
            a.ldrb(RCX, Mem::indexed(R11, R8, 1, 0));
            a.cmpImm(RCX, 101);
            a.jcc(E, lDExpSeen);
            a.cmpImm(RCX, 69);
            a.jcc(NE, lDNoExp);
            a.bind(lDExpSeen);
            a.inc(R8);
            ST(P_POS, R8);
            a.cmp(R8, RAX);
            a.jcc(AE, lInvalid);
            a.ldrb(RCX, Mem::indexed(R11, R8, 1, 0));
            a.cmpImm(RCX, 45);
            a.jcc(NE, lDExpPlus);
            a.movImm(R10, 1);
            a.inc(R8);
            ST(P_POS, R8);
            a.jmp(lDExpDig);
            a.bind(lDExpPlus);
            a.cmpImm(RCX, 43);
            a.jcc(NE, lDExpDig);
            a.inc(R8);
            ST(P_POS, R8);
            a.bind(lDExpDig);
            a.movImm(R11, 0);
            a.bind(lDExpLoop);
            LD(R8, P_POS);
            LD(RAX, P_LEN);
            a.cmp(R8, RAX);
            a.jcc(AE, lDExpDone);
            LD(RAX, P_S);
            a.ldrb(RCX, Mem::indexed(RAX, R8, 1, 0));
            a.subImm(RCX, 48);
            a.cmpImm(RCX, 9);
            a.jcc(A, lDExpDone);
            a.movImm(RAX, 1000000000000000ULL);
            a.cmp(R9, RAX);
            a.jcc(AE, lDExpSkip);
            a.movImm(RAX, 10);
            a.imul(R9, RAX);
            a.add(R9, RCX);
            a.bind(lDExpSkip);
            a.inc(R11);
            a.inc(R8);
            ST(P_POS, R8);
            a.jmp(lDExpLoop);
            a.bind(lDExpDone);
            a.test(R11, R11);
            a.jcc(E, lInvalid);
            a.test(R10, R10);
            a.jcc(E, lDNoExp);
            a.neg(R9);
            a.bind(lDNoExp);
            ST(D_EXP, R9);
            LD(R8, P_POS);
            LD(RAX, P_LEN);
            a.cmp(R8, RAX);
            a.jcc(NE, lInvalid);
            // all-zero significand -> signed zero
            LD(RAX, D_SCNT);
            a.test(RAX, RAX);
            a.jcc(NE, lDNoExp + "_nz");
            LD(RAX, P_SIGN);
            a.jmp(lRetSome);
            a.bind(lDNoExp + "_nz");
            // e10 = exp - fracLen + max(0, sigCount - 19)
            LD(R9, D_EXP);
            LD(R10, D_FLEN);
            a.sub(R9, R10);
            LD(RAX, D_SCNT);
            a.cmpImm(RAX, 19);
            a.jcc(LE, lDNoExp + "_e10ok");
            a.subImm(RAX, 19);
            a.add(R9, RAX);
            a.bind(lDNoExp + "_e10ok");
            ST(D_E10, R9);
            a.test(R9, R9);
            a.jcc(S, lDNoExp + "_negexp");

            // ---- e10 >= 0: value = m * 5^e10 * 2^e10 ----
            a.cmpImm(R9, 308);
            a.jcc(G, lRetOver);
            // N = m * 5^e10
            std::string lPowLoop = a.newLabel("pf_powloop");
            std::string lPowDone = a.newLabel("pf_powdone");
            a.mov(RDI, R12);
            a.movImm(RSI, 40);
            a.call("pf_zero");
            a.mov(RDI, R12);
            LD(RSI, D_M);
            a.call("pf_fromu64");
            a.mov(R9, RAX);
            ST(D_T0, R9);  // nlimbs
            LD(R10, D_E10);
            ST(D_T5, R10);  // counter
            a.bind(lPowLoop);
            LD(R10, D_T5);
            a.test(R10, R10);
            a.jcc(E, lPowDone);
            a.mov(RDI, R12);
            LD(RSI, D_T0);
            a.call("pf_mul5");
            ST(D_T0, RAX);
            LD(R10, D_T5);
            a.dec(R10);
            ST(D_T5, R10);
            a.jmp(lPowLoop);
            a.bind(lPowDone);
            // L = bitlen(N)
            a.mov(RDI, R12);
            LD(RSI, D_T0);
            a.call("pf_bitlen");
            ST(D_L, RAX);
            // msb = L - 1 + e10
            LD(R11, D_E10);
            a.add(RAX, R11);
            a.dec(RAX);
            ST(D_MSB, RAX);
            a.cmpImm(RAX, 1023);
            a.jcc(G, lInvalid);
            // s = L - 53
            LD(R9, D_L);
            a.cmpImm(R9, 53);
            a.jcc(LE, lPowDone + "_noshift");
            a.mov(R10, R9);
            a.subImm(R10, 53);
            ST(D_T1, R10);  // s
            a.mov(RDI, R12);
            a.mov(RSI, R10);
            a.call("pf_extract");
            ST(D_T2, RAX);  // mant
            a.mov(RDI, R12);
            LD(RSI, D_T1);
            a.dec(RSI);
            a.call("pf_bit");
            ST(D_T3, RAX);  // guard
            a.mov(RDI, R12);
            LD(RSI, D_T1);
            a.dec(RSI);
            a.call("pf_anybelow");
            LD(R9, D_STICKY);
            a.or_(RAX, R9);
            ST(D_T4, RAX);  // sticky
            a.jmp(lPowDone + "_round");
            a.bind(lPowDone + "_noshift");
            a.mov(RDI, R12);
            a.movImm(RSI, 0);
            a.call("pf_extract");
            LD(R9, D_L);
            a.movImm(R10, 53);
            a.sub(R10, R9);
            a.mov(RCX, R10);
            a.shlCl(RAX);
            ST(D_T2, RAX);  // mant
            a.movImm(RAX, 0);
            ST(D_T3, RAX);  // guard
            LD(RAX, D_STICKY);
            ST(D_T4, RAX);
            a.bind(lPowDone + "_round");
            LD(RAX, D_T3);
            a.test(RAX, RAX);
            a.jcc(E, lPowDone + "_done");
            LD(R9, D_T4);
            a.test(R9, R9);
            a.jcc(NE, lPowDone + "_up");
            LD(R9, D_T2);
            a.testImm(R9, 1);
            a.jcc(E, lPowDone + "_done");
            a.bind(lPowDone + "_up");
            LD(RAX, D_T2);
            a.inc(RAX);
            ST(D_T2, RAX);
            a.bind(lPowDone + "_done");
            // carry
            a.movImm(R10, 1ULL << 53);
            LD(RAX, D_T2);
            a.cmp(RAX, R10);
            a.jcc(NE, lPowDone + "_nocarry");
            a.shrImm(RAX, 1);
            ST(D_T2, RAX);
            LD(R11, D_MSB);
            a.inc(R11);
            ST(D_MSB, R11);
            a.bind(lPowDone + "_nocarry");
            LD(R11, D_MSB);
            a.cmpImm(R11, 1023);
            a.jcc(G, lRetOver);
            a.addImm(R11, 1023);
            a.shlImm(R11, 52);
            LD(RAX, D_T2);
            a.movImm(R10, 0x000FFFFFFFFFFFFFULL);
            a.and_(RAX, R10);
            a.or_(RAX, R11);
            LD(R9, P_SIGN);
            a.or_(RAX, R9);
            a.jmp(lRetSome);

            // ---- e10 < 0: value = m / (5^k * 2^k) ----
            a.bind(lDNoExp + "_negexp");
            a.neg(R9);  // k
            ST(D_K, R9);
            a.cmpImm(R9, 342);
            a.jcc(G, lRetUnderZero);
            // D = 5^k
            std::string lDLoop5 = a.newLabel("pf_dloop");
            std::string lDDone5 = a.newLabel("pf_ddone");
            a.mov(RDI, R13);
            a.movImm(RSI, 40);
            a.call("pf_zero");
            a.mov(RDI, R13);
            a.movImm(RSI, 1);
            a.call("pf_fromu64");
            ST(D_T0, RAX);  // nlimbs D
            LD(R10, D_K);
            ST(D_T5, R10);
            a.bind(lDLoop5);
            LD(R10, D_T5);
            a.test(R10, R10);
            a.jcc(E, lDDone5);
            a.mov(RDI, R13);
            LD(RSI, D_T0);
            a.call("pf_mul5");
            ST(D_T0, RAX);
            LD(R10, D_T5);
            a.dec(R10);
            ST(D_T5, R10);
            a.jmp(lDLoop5);
            a.bind(lDDone5);
            // LD = bitlen(D)
            a.mov(RDI, R13);
            LD(RSI, D_T0);
            a.call("pf_bitlen");
            ST(D_T1, RAX);  // LD
            // Lm = bitlen(m): m fits in 64 bits
            LD(R8, D_M);
            a.movImm(R9, 0);
            std::string lMBl = a.newLabel("pf_mbl");
            std::string lMBlDone = a.newLabel("pf_mbldone");
            a.bind(lMBl);
            a.test(R8, R8);
            a.jcc(E, lMBlDone);
            a.shrImm(R8, 1);
            a.inc(R9);
            a.jmp(lMBl);
            a.bind(lMBlDone);
            // B = LD + 62 - Lm
            LD(R10, D_T1);
            a.addImm(R10, 62);
            a.sub(R10, R9);
            ST(D_B, R10);
            // N = m << B: build m in R buffer (R14)
            a.mov(RDI, R14);
            a.movImm(RSI, 40);
            a.call("pf_zero");
            a.mov(RDI, R14);
            LD(RSI, D_M);
            a.call("pf_fromu64");
            a.mov(RDI, R12);
            a.movImm(RSI, 40);
            a.call("pf_zero");
            a.mov(RDI, R12);
            a.mov(RSI, R14);
            a.movImm(RDX, 2);
            LD(RCX, D_B);
            a.call("pf_shl");
            ST(D_T2, RAX);  // nN
            // DS = D << 62
            a.mov(RDI, R15);
            a.movImm(RSI, 40);
            a.call("pf_zero");
            a.mov(RDI, R15);
            a.mov(RSI, R13);
            LD(RDX, D_T0);
            a.movImm(RCX, 62);
            a.call("pf_shl");
            // R = N
            a.mov(RDI, R14);
            a.movImm(RSI, 40);
            a.call("pf_zero");
            a.mov(RDI, R14);
            a.mov(RSI, R12);
            LD(RDX, D_T2);
            a.call("pf_copy");
            // long division: Q = 0, bit = 62
            a.movImm(RBX, 0);  // Q
            a.movImm(R10, 62);
            ST(D_T3, R10);  // bit
            std::string lDivLoop = a.newLabel("pf_divloop");
            std::string lDivNoSub = a.newLabel("pf_divnosub");
            std::string lDivDone = a.newLabel("pf_divdone");
            a.bind(lDivLoop);
            a.mov(RDI, R14);
            a.mov(RSI, R15);
            a.movImm(RDX, 40);
            a.call("pf_cmp");
            a.test(RAX, RAX);
            a.jcc(S, lDivNoSub);
            a.mov(RDI, R14);
            a.mov(RSI, R15);
            a.movImm(RDX, 40);
            a.call("pf_sub");
            LD(R10, D_T3);
            a.movImm(R11, 1);
            a.mov(RCX, R10);
            a.shlCl(R11);
            a.or_(RBX, R11);
            a.bind(lDivNoSub);
            LD(R10, D_T3);
            a.test(R10, R10);
            a.jcc(E, lDivDone);
            a.mov(RDI, R15);
            a.movImm(RSI, 40);
            a.call("pf_shr1");
            LD(R10, D_T3);
            a.dec(R10);
            ST(D_T3, R10);
            a.jmp(lDivLoop);
            a.bind(lDivDone);
            // stickyQ = (R != 0) | decimal sticky
            a.mov(RDI, R14);
            a.movImm(RSI, 40);
            a.call("pf_iszero");
            a.movImm(R11, 0);
            a.test(RAX, RAX);
            a.jcc(NE, lDivDone + "_z");
            a.movImm(R11, 1);
            a.bind(lDivDone + "_z");
            LD(R9, D_STICKY);
            a.or_(R11, R9);
            ST(D_T4, R11);  // stickyQ
            // L = (Q >= 2^62) ? 63 : 62
            a.movImm(R9, 1ULL << 62);
            a.movImm(R10, 62);
            a.cmp(RBX, R9);
            a.jcc(B, lDivDone + "_no63");
            a.movImm(R10, 63);
            a.bind(lDivDone + "_no63");
            ST(D_T5, R10);  // L
            // msb = L - 1 - B - k
            a.mov(R11, R10);
            a.dec(R11);
            LD(R9, D_B);
            a.sub(R11, R9);
            LD(R9, D_K);
            a.sub(R11, R9);
            ST(D_MSB, R11);
            a.cmpImm(R11, 1023);
            a.jcc(G, lRetOver);
            a.cmpImm(R11, -1022);
            a.jcc(L, lDivDone + "_sub");
            // normal: s = L - 53 (9 or 10)
            a.mov(R10, R10);
            LD(R10, D_T5);
            a.subImm(R10, 53);
            ST(D_T6, R10);  // s
            a.mov(R8, RBX);
            a.mov(RCX, R10);
            a.shrCl(R8);  // mant
            // guard = (Q >> (s-1)) & 1
            a.mov(R9, R10);
            a.dec(R9);
            a.mov(RAX, RBX);
            a.mov(RCX, R9);
            a.shrCl(RAX);
            a.andImm(RAX, 1);  // guard
            a.movImm(RDX, 1);
            a.mov(RCX, R9);
            a.shlCl(RDX);
            a.dec(RDX);
            a.mov(R11, RBX);
            a.and_(R11, RDX);  // low
            a.movImm(RDX, 0);
            a.test(R11, R11);
            a.jcc(E, lDivDone + "_lowz");
            a.movImm(RDX, 1);
            a.bind(lDivDone + "_lowz");
            LD(R9, D_T4);
            a.or_(RDX, R9);  // sticky
            a.test(RAX, RAX);
            a.jcc(E, lDivDone + "_rounddone");
            a.test(RDX, RDX);
            a.jcc(NE, lDivDone + "_up");
            a.testImm(R8, 1);
            a.jcc(E, lDivDone + "_rounddone");
            a.bind(lDivDone + "_up");
            a.inc(R8);
            a.bind(lDivDone + "_rounddone");
            a.movImm(R10, 1ULL << 53);
            a.cmp(R8, R10);
            a.jcc(NE, lDivDone + "_nocarry");
            a.shrImm(R8, 1);
            LD(R11, D_MSB);
            a.inc(R11);
            ST(D_MSB, R11);
            a.bind(lDivDone + "_nocarry");
            LD(R11, D_MSB);
            a.cmpImm(R11, 1023);
            a.jcc(G, lRetOver);
            a.addImm(R11, 1023);
            a.shlImm(R11, 52);
            a.movImm(R10, 0x000FFFFFFFFFFFFFULL);
            a.and_(R8, R10);
            a.or_(R8, R11);
            LD(RAX, P_SIGN);
            a.or_(R8, RAX);
            a.mov(RAX, R8);
            a.jmp(lRetSome);
            // subnormal: sh = B + k - 1074
            a.bind(lDivDone + "_sub");
            LD(R10, D_B);
            LD(R11, D_K);
            a.add(R10, R11);
            a.subImm(R10, 1074);
            a.cmpImm(R10, 64);
            a.jcc(GE, lDivDone + "_subzero");
            // mant = Q >> sh
            a.mov(R8, RBX);
            a.mov(RCX, R10);
            a.shrCl(R8);
            // rem = Q & ((1<<sh)-1)
            a.movImm(RDX, 1);
            a.mov(RCX, R10);
            a.shlCl(RDX);
            a.dec(RDX);
            a.mov(R11, RBX);
            a.and_(R11, RDX);  // rem
            // half = 1 << (sh-1)
            a.mov(R9, R10);
            a.dec(R9);
            a.movImm(RDX, 1);
            a.mov(RCX, R9);
            a.shlCl(RDX);  // half
            a.cmp(R11, RDX);
            a.jcc(G, lDivDone + "_subup");
            a.jcc(L, lDivDone + "_subdown");
            LD(RAX, D_T4);
            a.test(RAX, RAX);
            a.jcc(NE, lDivDone + "_subup");
            a.testImm(R8, 1);
            a.jcc(E, lDivDone + "_subdown");
            a.bind(lDivDone + "_subup");
            a.inc(R8);
            a.bind(lDivDone + "_subdown");
            LD(RAX, D_T4);
            a.test(RAX, RAX);
            a.jcc(NE, lDivDone + "_subinexact");
            a.test(R11, R11);
            a.jcc(NE, lDivDone + "_subinexact");
            LD(RAX, P_SIGN);
            a.or_(R8, RAX);
            a.mov(RAX, R8);
            a.jmp(lRetSome);
            a.bind(lDivDone + "_subinexact");
            LD(RAX, P_SIGN);
            a.or_(R8, RAX);
            a.mov(RAX, R8);
            a.jmp(lRetUnder);
            a.bind(lDivDone + "_subzero");
            LD(RAX, P_SIGN);
            a.jmp(lRetUnder);
        }

        // ---- returns: RAX = status (0 ok, 1 overflow, 2 underflow/inexact,
        // 3 invalid); RDX = bits for status 0/2 ----
        a.bind(lRetSome);
        a.mov(RDX, RAX);
        a.movImm(RAX, 0);
        a.jmp(lEpilogue);
        a.bind(lRetOver);
        a.movImm(RAX, 1);
        a.movImm(RDX, 0);
        a.jmp(lEpilogue);
        a.bind(lRetUnder);
        a.mov(RDX, RAX);
        a.movImm(RAX, 2);
        a.jmp(lEpilogue);
        a.bind(lRetUnderZero);
        LD(RAX, P_SIGN);
        a.mov(RDX, RAX);
        a.movImm(RAX, 2);
        a.jmp(lEpilogue);
        a.bind(lInvalid);
        a.movImm(RAX, 3);
        a.movImm(RDX, 0);
        a.bind(lEpilogue);
        a.mov(RBX, Mem::at(RBP, -8));
        a.mov(R12, Mem::at(RBP, -16));
        a.mov(R13, Mem::at(RBP, -24));
        a.mov(R14, Mem::at(RBP, -32));
        a.mov(R15, Mem::at(RBP, -40));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();

        // h_rt_str_parse_float(RDI=String) -> Option<Float>.  std::stod/ERANGE
        // semantics: Some(bits) only for status 0 (overflow, underflow/inexact
        // and invalid syntax all yield None).
        {
            std::string lNone = a.newLabel("pfw_none");
            std::string lRet = a.newLabel("pfw_ret");
            a.bind("h_rt_str_parse_float");
            a.push(RBP);
            a.mov(RBP, RSP);
            a.subImm(RSP, 16);
            a.call("h_rt_str_parse_float_core");
            a.test(RAX, RAX);
            a.jcc(NE, lNone);
            a.mov(RDI, RDX);
            a.call("h_rt_option_some");
            a.jmp(lRet);
            a.bind(lNone);
            a.call("h_rt_option_none");
            a.bind(lRet);
            a.mov(RSP, RBP);
            a.pop(RBP);
            a.ret();
        }

        // h_rt_str_parse_float_json(RDI=String) -> Option<Float> for the JSON
        // parser: accepts status 0 and 2 (strtod rounding of subnormals /
        // underflow to zero); overflow and invalid syntax yield None.
        {
            std::string lSome = a.newLabel("pfj_some");
            std::string lNone = a.newLabel("pfj_none");
            std::string lRet = a.newLabel("pfj_ret");
            a.bind("h_rt_str_parse_float_json");
            a.push(RBP);
            a.mov(RBP, RSP);
            a.subImm(RSP, 16);
            a.call("h_rt_str_parse_float_core");
            a.mov(Mem::at(RBP, -8), RDX);
            a.test(RAX, RAX);
            a.jcc(E, lSome);
            a.cmpImm(RAX, 2);
            a.jcc(E, lSome);
            a.call("h_rt_option_none");
            a.jmp(lRet);
            a.bind(lSome);
            a.mov(RDI, Mem::at(RBP, -8));
            a.call("h_rt_option_some");
            a.bind(lRet);
            a.mov(RSP, RBP);
            a.pop(RBP);
            a.ret();
        }

        // ==================================================================
        // Big-integer leaf helpers (32-bit limbs stored in 8-byte slots).
        // Convention: pointers in RDI/RSI, counts in RSI/RDX; clobber only
        // RAX, RCX, RDX, RSI, RDI, R8-R11 (callee-saved untouched).
        // ==================================================================
        // pf_zero(RDI=base, RSI=nslots)
        {
            std::string loop = a.newLabel("bz_loop");
            std::string done = a.newLabel("bz_done");
            a.bind("pf_zero");
            a.movImm(R8, 0);
            a.bind(loop);
            a.cmp(R8, RSI);
            a.jcc(AE, done);
            a.movImm(R9, 0);
            a.mov(Mem::indexed(RDI, R8, 8, 0), R9);
            a.inc(R8);
            a.jmp(loop);
            a.bind(done);
            a.ret();
        }
        // pf_fromu64(RDI=base, RSI=value) -> RAX=2
        a.bind("pf_fromu64");
        a.mov32(RAX, RSI);
        a.mov(Mem::at(RDI, 0), RAX);
        a.mov(RAX, RSI);
        a.shrImm(RAX, 32);
        a.mov(Mem::at(RDI, 8), RAX);
        a.movImm(RAX, 2);
        a.ret();
        // pf_mul5(RDI=base, RSI=nlimbs) -> RAX=new nlimbs
        {
            std::string loop = a.newLabel("bm5_loop");
            std::string done = a.newLabel("bm5_done");
            std::string nocarry = a.newLabel("bm5_nocarry");
            a.bind("pf_mul5");
            a.movImm(R8, 0);
            a.movImm(R9, 0);
            a.bind(loop);
            a.cmp(R8, RSI);
            a.jcc(AE, done);
            a.mov(RAX, Mem::indexed(RDI, R8, 8, 0));
            a.movImm(R10, 5);
            a.imul(RAX, R10);
            a.add(RAX, R9);
            a.mov32(RDX, RAX);
            a.mov(Mem::indexed(RDI, R8, 8, 0), RDX);
            a.shrImm(RAX, 32);
            a.mov(R9, RAX);
            a.inc(R8);
            a.jmp(loop);
            a.bind(done);
            a.test(R9, R9);
            a.jcc(E, nocarry);
            a.mov(Mem::indexed(RDI, RSI, 8, 0), R9);
            a.inc(RSI);
            a.bind(nocarry);
            a.mov(RAX, RSI);
            a.ret();
        }
        // pf_bitlen(RDI=base, RSI=nlimbs) -> RAX
        {
            std::string find = a.newLabel("bbl_find");
            std::string empty = a.newLabel("bbl_empty");
            std::string found = a.newLabel("bbl_found");
            std::string bl = a.newLabel("bbl_bl");
            std::string bldone = a.newLabel("bbl_bldone");
            a.bind("pf_bitlen");
            a.mov(R8, RSI);
            a.bind(find);
            a.test(R8, R8);
            a.jcc(E, empty);
            a.dec(R8);
            a.mov(RAX, Mem::indexed(RDI, R8, 8, 0));
            a.test(RAX, RAX);
            a.jcc(E, find);
            a.bind(found);
            a.movImm(R9, 0);
            a.bind(bl);
            a.test(RAX, RAX);
            a.jcc(E, bldone);
            a.shrImm(RAX, 1);
            a.inc(R9);
            a.jmp(bl);
            a.bind(bldone);
            a.mov(R10, R8);
            a.shlImm(R10, 5);
            a.mov(RAX, R10);
            a.add(RAX, R9);
            a.ret();
            a.bind(empty);
            a.movImm(RAX, 0);
            a.ret();
        }
        // pf_extract(RDI=base, RSI=bitpos) -> RAX = bits [bitpos, bitpos+64)
        {
            a.bind("pf_extract");
            a.mov(R8, RSI);
            a.shrImm(R8, 5);
            a.mov(R9, RSI);
            a.andImm(R9, 31);
            a.movImm(RDX, 32);
            a.sub(RDX, R9);
            a.mov(RAX, Mem::indexed(RDI, R8, 8, 0));   // limb0
            a.mov(R10, Mem::indexed(RDI, R8, 8, 8));   // limb1
            a.mov(R11, Mem::indexed(RDI, R8, 8, 16));  // limb2
            a.mov(RCX, R9);
            a.shrCl(RAX);
            a.mov(RCX, RDX);
            a.shlCl(R10);
            a.or_(RAX, R10);  // low 64
            a.mov(R10, Mem::indexed(RDI, R8, 8, 8));
            a.mov(RCX, R9);
            a.shrCl(R10);
            a.mov(RCX, RDX);
            a.shlCl(R11);
            a.or_(R10, R11);
            a.shlImm(R10, 32);
            a.or_(RAX, R10);
            a.ret();
        }
        // pf_bit(RDI=base, RSI=bitpos) -> RAX 0/1
        {
            a.bind("pf_bit");
            a.mov(R8, RSI);
            a.shrImm(R8, 5);
            a.mov(R9, RSI);
            a.andImm(R9, 31);
            a.mov(RAX, Mem::indexed(RDI, R8, 8, 0));
            a.mov(RCX, R9);
            a.shrCl(RAX);
            a.andImm(RAX, 1);
            a.ret();
        }
        // pf_anybelow(RDI=base, RSI=bitpos) -> RAX 0/1
        {
            std::string loop = a.newLabel("bab_loop");
            std::string partial = a.newLabel("bab_partial");
            std::string yes = a.newLabel("bab_yes");
            a.bind("pf_anybelow");
            a.mov(R8, RSI);
            a.shrImm(R8, 5);  // limb
            a.mov(R9, RSI);
            a.andImm(R9, 31);  // off
            a.movImm(R10, 0);
            a.bind(loop);
            a.cmp(R10, R8);
            a.jcc(AE, partial);
            a.mov(RAX, Mem::indexed(RDI, R10, 8, 0));
            a.test(RAX, RAX);
            a.jcc(NE, yes);
            a.inc(R10);
            a.jmp(loop);
            a.bind(partial);
            a.movImm(RAX, 1);
            a.mov(RCX, R9);
            a.shlCl(RAX);
            a.dec(RAX);
            a.mov(RDX, Mem::indexed(RDI, R8, 8, 0));
            a.and_(RDX, RAX);
            a.test(RDX, RDX);
            a.jcc(NE, yes);
            a.movImm(RAX, 0);
            a.ret();
            a.bind(yes);
            a.movImm(RAX, 1);
            a.ret();
        }
        // pf_cmp(RDI=a, RSI=b, RDX=nslots) -> RAX -1/0/1
        {
            std::string loop = a.newLabel("bcmp_loop");
            std::string eq = a.newLabel("bcmp_eq");
            std::string less = a.newLabel("bcmp_less");
            std::string greater = a.newLabel("bcmp_greater");
            a.bind("pf_cmp");
            a.mov(R8, RDX);
            a.bind(loop);
            a.test(R8, R8);
            a.jcc(E, eq);
            a.dec(R8);
            a.mov(RAX, Mem::indexed(RDI, R8, 8, 0));
            a.mov(RCX, Mem::indexed(RSI, R8, 8, 0));
            a.cmp(RAX, RCX);
            a.jcc(B, less);
            a.jcc(A, greater);
            a.jmp(loop);
            a.bind(eq);
            a.movImm(RAX, 0);
            a.ret();
            a.bind(less);
            a.movImm(RAX, static_cast<uint64_t>(-1));
            a.ret();
            a.bind(greater);
            a.movImm(RAX, 1);
            a.ret();
        }
        // pf_sub(RDI=a, RSI=b, RDX=nslots): a -= b (requires a >= b)
        {
            std::string loop = a.newLabel("bsub_loop");
            std::string done = a.newLabel("bsub_done");
            a.bind("pf_sub");
            a.movImm(R8, 0);
            a.movImm(R9, 0);  // borrow
            a.bind(loop);
            a.cmp(R8, RDX);
            a.jcc(AE, done);
            a.mov(RAX, Mem::indexed(RDI, R8, 8, 0));
            a.mov(RCX, Mem::indexed(RSI, R8, 8, 0));
            a.sub(RAX, RCX);
            a.setcc(B, R10);
            a.movzx8(R10, R10);
            a.sub(RAX, R9);
            a.setcc(B, R11);
            a.movzx8(R11, R11);
            a.or_(R10, R11);
            a.mov(R9, R10);
            a.mov32(RAX, RAX);
            a.mov(Mem::indexed(RDI, R8, 8, 0), RAX);
            a.inc(R8);
            a.jmp(loop);
            a.bind(done);
            a.ret();
        }
        // pf_iszero(RDI=base, RSI=nslots) -> RAX 0/1
        {
            std::string loop = a.newLabel("biz_loop");
            std::string yes = a.newLabel("biz_yes");
            std::string no = a.newLabel("biz_no");
            a.bind("pf_iszero");
            a.movImm(R8, 0);
            a.bind(loop);
            a.cmp(R8, RSI);
            a.jcc(AE, yes);
            a.mov(RAX, Mem::indexed(RDI, R8, 8, 0));
            a.test(RAX, RAX);
            a.jcc(NE, no);
            a.inc(R8);
            a.jmp(loop);
            a.bind(yes);
            a.movImm(RAX, 1);
            a.ret();
            a.bind(no);
            a.movImm(RAX, 0);
            a.ret();
        }
        // pf_shr1(RDI=base, RSI=nlimbs) -> RAX=new nlimbs
        {
            std::string loop = a.newLabel("bshr_loop");
            std::string done = a.newLabel("bshr_done");
            std::string nonext = a.newLabel("bshr_nonext");
            std::string havnext = a.newLabel("bshr_havenext");
            std::string trim = a.newLabel("bshr_trim");
            std::string ret = a.newLabel("bshr_ret");
            a.bind("pf_shr1");
            a.movImm(R8, 0);
            a.bind(loop);
            a.cmp(R8, RSI);
            a.jcc(AE, done);
            a.mov(RAX, Mem::indexed(RDI, R8, 8, 0));
            a.mov(R9, R8);
            a.inc(R9);
            a.cmp(R9, RSI);
            a.jcc(AE, nonext);
            a.mov(R10, Mem::indexed(RDI, R9, 8, 0));
            a.jmp(havnext);
            a.bind(nonext);
            a.movImm(R10, 0);
            a.bind(havnext);
            a.shrImm(RAX, 1);
            a.shlImm(R10, 31);
            a.or_(RAX, R10);
            a.mov32(RAX, RAX);
            a.mov(Mem::indexed(RDI, R8, 8, 0), RAX);
            a.inc(R8);
            a.jmp(loop);
            a.bind(done);
            a.mov(RAX, RSI);
            a.bind(trim);
            a.cmpImm(RAX, 1);
            a.jcc(L, ret);
            a.mov(R8, RAX);
            a.dec(R8);
            a.mov(R9, Mem::indexed(RDI, R8, 8, 0));
            a.test(R9, R9);
            a.jcc(NE, ret);
            a.dec(RAX);
            a.jmp(trim);
            a.bind(ret);
            a.ret();
        }
        // pf_shl(RDI=dst, RSI=src, RDX=nlimbs, RCX=shift) -> RAX=new nlimbs
        // dst must be pre-zeroed and have room for nlimbs + (shift>>5) + 2.
        {
            std::string bs0 = a.newLabel("bshl_bs0");
            std::string loop0 = a.newLabel("bshl_loop0");
            std::string done0 = a.newLabel("bshl_done0");
            std::string loop = a.newLabel("bshl_loop");
            std::string done = a.newLabel("bshl_done");
            std::string trim = a.newLabel("bshl_trim");
            std::string ret = a.newLabel("bshl_ret");
            a.bind("pf_shl");
            a.push(RDX);
            a.mov(R8, RCX);
            a.andImm(R8, 31);  // bitShift
            a.mov(R9, RCX);
            a.shrImm(R9, 5);   // wordShift
            a.movImm(R10, 0);  // i
            a.test(R8, R8);
            a.jcc(E, bs0);
            a.bind(loop);
            a.mov(RDX, Mem::at(RSP, 0));
            a.cmp(R10, RDX);
            a.jcc(AE, done);
            a.mov(R11, Mem::indexed(RSI, R10, 8, 0));  // v
            a.mov(RAX, R11);
            a.mov(RCX, R8);
            a.shlCl(RAX);
            a.mov32(RAX, RAX);  // low
            a.mov(RDX, R10);
            a.add(RDX, R9);
            a.mov(RCX, Mem::indexed(RDI, RDX, 8, 0));
            a.or_(RCX, RAX);
            a.mov(Mem::indexed(RDI, RDX, 8, 0), RCX);
            a.mov(RAX, R11);
            a.movImm(RCX, 32);
            a.sub(RCX, R8);
            a.shrCl(RAX);  // high
            a.mov(RCX, Mem::indexed(RDI, RDX, 8, 8));
            a.or_(RCX, RAX);
            a.mov(Mem::indexed(RDI, RDX, 8, 8), RCX);
            a.inc(R10);
            a.jmp(loop);
            a.bind(done);
            a.pop(RDX);
            a.mov(RAX, RDX);
            a.add(RAX, R9);
            a.inc(RAX);
            a.jmp(trim);
            a.bind(bs0);
            a.bind(loop0);
            a.mov(RDX, Mem::at(RSP, 0));
            a.cmp(R10, RDX);
            a.jcc(AE, done0);
            a.mov(RAX, Mem::indexed(RSI, R10, 8, 0));
            a.mov(RDX, R10);
            a.add(RDX, R9);
            a.mov(Mem::indexed(RDI, RDX, 8, 0), RAX);
            a.inc(R10);
            a.jmp(loop0);
            a.bind(done0);
            a.pop(RDX);
            a.mov(RAX, RDX);
            a.add(RAX, R9);
            a.bind(trim);
            a.cmpImm(RAX, 1);
            a.jcc(L, ret);
            a.mov(R8, RAX);
            a.dec(R8);
            a.mov(R9, Mem::indexed(RDI, R8, 8, 0));
            a.test(R9, R9);
            a.jcc(NE, ret);
            a.dec(RAX);
            a.jmp(trim);
            a.bind(ret);
            a.ret();
        }
        // pf_copy(RDI=dst, RSI=src, RDX=nlimbs)
        {
            std::string loop = a.newLabel("bcp_loop");
            std::string done = a.newLabel("bcp_done");
            a.bind("pf_copy");
            a.movImm(R8, 0);
            a.bind(loop);
            a.cmp(R8, RDX);
            a.jcc(AE, done);
            a.mov(RAX, Mem::indexed(RSI, R8, 8, 0));
            a.mov(Mem::indexed(RDI, R8, 8, 0), RAX);
            a.inc(R8);
            a.jmp(loop);
            a.bind(done);
            a.ret();
        }
    }

    // Map<K, V> runtime helpers (see emitX64MapRuntime above).
    emitX64MapRuntime(a, data);

    // Set<T> runtime helpers (see emitX64SetRuntime above).
    emitX64SetRuntime(a, data);

    // IO / time / process runtime helpers.  emitX64IoRuntime emits the
    // portable helpers plus the machine-specific public functions: the
    // kernel32/shell32 implementations (W1) on Windows, the syscall runtime
    // on Linux.
    emitX64IoRuntime(a, target, hooks);

    // JSON runtime helpers (see emitX64JsonRuntime above).
    emitX64JsonRuntime(a);

    // Thread / JoinHandle / Channel runtime helpers.  Linux emits the
    // clone/mmap/futex syscall runtime; Windows (W2) emits the CreateThread /
    // TLS / SRWLOCK+CONDITION_VARIABLE runtime (emitX64WinThreadRuntime).
    if (target == X64Target::Windows) {
        emitX64WinThreadRuntime(a);
    } else {
        emitX64ThreadRuntime(a, data);
    }

    // TCP / DNS / IPv6 networking helpers.  Linux emits the syscall-only
    // resolver/DNS runtime (emitX64NetRuntime); Windows (W3) emits the
    // Winsock 2 runtime (emitX64WinNetRuntime) sharing the portable host
    // classification/error-text helpers above.
    if (target == X64Target::Windows) {
        emitX64WinNetRuntime(a);
    } else {
        emitX64NetRuntime(a);
    }
}

void emitX64Start(Asm& a, X64Target target, const X64RuntimeHooks& hooks) {
    if (target == X64Target::Windows) {
        // PE entry point.  The Windows loader calls the entry point like a
        // function: RSP%16==8 on entry.  `and rsp, -16` aligns it to 0 so the
        // H call to h_main sees the expected RSP%16==0 while h_main itself
        // enters with RSP%16==8 (and its prologue/calls follow the H ABI).
        // After h_main returns, RSP%16==0 again; sub 0x20 reserves the 32-byte
        // Win64 shadow space without changing the alignment, then ExitProcess
        // receives h_main's Int result as the process exit code.
        a.bind("h_entry");
        a.andImm(RSP, -16);
        // GC root bound: everything from any later RSP up to here is the main
        // thread stack that a collection conservatively scans.
        a.movSymbolStore("h_stack_top", RSP);
        a.call("h_main");
        a.subImm(RSP, 0x20);
        a.mov32(RCX, RAX);
        a.call("__imp_ExitProcess");
        a.ud2();
        return;
    }
    a.bind("_start");
    // Linux x86-64 process entry: [RSP] = argc, RSP+8 = argv. Capture them in
    // globals for args() before normalising RSP; the ELF ABI guarantees RSP is
    // 16-byte aligned at entry, and `and rsp, -16` preserves that alignment.
    a.mov(R8, Mem::at(RSP, 0));
    a.lea(R9, Mem::at(RSP, 8));
    a.movSymbolStore("h_argc", R8);
    a.movSymbolStore("h_argv", R9);
    a.andImm(RSP, -16);
    // GC root bound: [RSP, h_stack_top) is the main thread stack scanned by
    // every collection; capture it before any call frame is pushed.
    a.movSymbolStore("h_stack_top", RSP);
    // Clear the FS base: h_rt_panic reads it (arch_prctl ARCH_GET_FS) to
    // distinguish the main thread (FS base 0) from spawned workers, whose
    // clone(CLONE_SETTLS) installs their ThreadState* as the FS base.
    a.movImm(RDI, X64_ARCH_SET_FS);
    a.movImm(RSI, 0);
    a.movImm(RAX, X64_SYS_ARCH_PRCTL);
    a.syscall();
    if (!hooks.allocatorFactory.empty()) {
        // Construct the #[global_allocator] value once, before h_main. Until
        // h_alloc_ready is set, allocations made by the factory (the
        // allocator struct itself, its Atomic* cells, any captured values)
        // use the bootstrap bump allocator; every allocation after this point
        // (including worker-thread and runtime allocations) goes through the
        // user allocator hooks (SPEC §14.7).
        a.call(hooks.allocatorFactory);
        a.movSymbolStore("h_alloc_self", RAX);
        a.movImm(RAX, 1);
        a.movSymbolStore("h_alloc_ready", RAX);
    }
    a.call("h_main");
    a.mov(RDI, RAX);
    a.call("h_rt_exit");
    a.ud2();
}
