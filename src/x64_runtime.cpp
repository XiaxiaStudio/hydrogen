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
    // cap >= needed (0 -> 4, then doubling).  Copies the live entries into a
    // freshly allocated buffer; the old buffer is not freed.
    {
        a.bind("h_rt_map__reserve");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 96);
        // -8 map, -16 needed, -24 cap, -32 old, -40 new, -48 len, -56 i, -64 bytes
        St(-8, RDI);
        St(-16, RSI);
        a.mov(RAX, Mem::at(RDI, 8));
        St(-24, RAX);
        a.cmp(RAX, RSI);
        std::string done = a.newLabel("mapres_done");
        std::string have = a.newLabel("mapres_have");
        std::string loop = a.newLabel("mapres_loop");
        std::string grow = a.newLabel("mapres_grow");
        std::string copyLoop = a.newLabel("mapres_copy");
        std::string copyDone = a.newLabel("mapres_copydone");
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
        St(-24, RAX);
        a.mov(RDX, RAX);
        a.shlImm(RDX, 4);
        St(-64, RDX);
        Ld(RCX, -8);
        a.mov(R8, Mem::at(RCX, 16));
        St(-32, R8);
        a.mov(R9, Mem::at(RCX, 0));
        St(-48, R9);
        a.mov(RDI, RDX);
        a.call("h_rt_alloc");
        St(-40, RAX);
        a.movImm(RAX, 0);
        St(-56, RAX);
        a.bind(copyLoop);
        Ld(R8, -56);
        Ld(R9, -48);
        a.cmp(R8, R9);
        a.jcc(AE, copyDone);
        Ld(R10, -32);
        a.test(R10, R10);
        a.jcc(E, copyDone);
        a.mov(R11, R8);
        a.shlImm(R11, 4);
        a.add(R10, R11);
        Ld(R11, -40);
        a.mov(RDX, R8);
        a.shlImm(RDX, 4);
        a.add(R11, RDX);
        a.mov(RAX, Mem::at(R10, 0));
        a.mov(Mem::at(R11, 0), RAX);
        a.mov(RAX, Mem::at(R10, 8));
        a.mov(Mem::at(R11, 8), RAX);
        Ld(R8, -56);
        a.inc(R8);
        St(-56, R8);
        a.jmp(copyLoop);
        a.bind(copyDone);
        Ld(RCX, -8);
        Ld(RAX, -40);
        a.mov(Mem::at(RCX, 16), RAX);
        Ld(RAX, -24);
        a.mov(Mem::at(RCX, 8), RAX);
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

// h_rt_alloc(size=RDI) -> RAX: 16-byte aligned bump allocator backed by
// VirtualAlloc.  Same block layout and OOM semantics as the Linux version:
// 16-byte header with the total size at [ret-8], size limit and overflow
// checks, OOM (including a failed VirtualAlloc) panics with "out of memory".
void emitX64WinAlloc(Asm& a, X64RuntimeData& data) {
    a.bind("h_rt_alloc");
    std::string have = a.newLabel("alloc_have");
    std::string lenOk = a.newLabel("alloc_lenok");
    std::string lenOk2 = a.newLabel("alloc_lenok2");
    std::string oom = a.newLabel("alloc_oom");
    std::string oomSaved = a.newLabel("alloc_oomsaved");
    a.movImm(RAX, kAllocSizeLimit);
    a.cmp(RDI, RAX);
    a.jcc(A, oom);  // unsigned: negative or huge size
    // total = (size + 16-byte header + 15) & ~15; always >= 16
    a.addImm(RDI, 31);
    a.andImm(RDI, -16);
    a.mov(R8, RDI);  // total
    a.movSymbol(R9, "h_heap_ptr");
    a.movSymbol(R10, "h_heap_end");
    a.mov(RAX, R9);
    a.add(RAX, R8);
    a.cmp(RAX, R9);
    a.jcc(B, oom);  // wrapped
    a.cmp(RAX, R10);
    a.jcc(BE, have);
    // Expand: VirtualAlloc(NULL, max(total, 16 MiB),
    //                      MEM_COMMIT|MEM_RESERVE (0x3000), PAGE_READWRITE (4)).
    // Entry RSP%16==8; push rbx -> 0; sub 0x20 -> 0 (32-byte shadow space).
    a.push(RBX);
    a.subImm(RSP, 0x20);
    a.mov(RBX, R8);  // total (RBX is H callee-saved; restored below)
    a.mov(RDX, RBX);
    a.movImm(RAX, kMmapThreshold);
    a.cmp(RDX, RAX);
    a.jcc(AE, lenOk);
    a.mov(RDX, RAX);
    a.bind(lenOk);
    a.movImm(RCX, 0);      // lpAddress = NULL
    a.movImm(R8, 0x3000);  // MEM_COMMIT | MEM_RESERVE
    a.movImm(R9, 4);       // PAGE_READWRITE
    a.call("__imp_VirtualAlloc");
    a.test(RAX, RAX);
    a.jcc(E, oomSaved);
    a.mov(R9, RAX);  // chunk base
    // region length = max(total, 16 MiB), recomputed now that RAX holds base
    a.mov(RDX, RBX);
    a.movImm(RCX, kMmapThreshold);
    a.cmp(RDX, RCX);
    a.jcc(AE, lenOk2);
    a.mov(RDX, RCX);
    a.bind(lenOk2);
    a.mov(R10, R9);
    a.add(R10, RDX);  // end = base + region length
    a.movSymbolStore("h_heap_end", R10);
    a.mov(R8, RBX);  // total
    a.add(RAX, R8);  // new = base + total
    a.addImm(RSP, 0x20);
    a.pop(RBX);
    a.jmp(have);
    a.bind(oomSaved);
    a.addImm(RSP, 0x20);
    a.pop(RBX);
    a.jmp(oom);
    a.bind(have);
    a.movSymbolStore("h_heap_ptr", RAX);  // bump top
    a.mov(Mem::at(R9, 8), R8);            // chunk header: total at [chunk+8]
    a.lea(RAX, Mem::at(R9, 16));          // return chunk+16 (16-byte aligned)
    a.ret();
    a.bind(oom);
    loadStrChars(a, RDI, data.msgOom);
    a.jmp("h_rt_panic");
}

}  // namespace

void emitX64Runtime(Asm& a, X64RuntimeData& data, X64Target target) {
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
    a.addGlobal("h_heap_ptr", 0);
    a.addGlobal("h_heap_end", 0);
    // Process arguments captured from the initial stack pointer in _start.
    a.addGlobal("h_argc", 0);
    a.addGlobal("h_argv", 0);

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
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_panic");
        a.push(RDI);  // entry RSP%16 == 8 -> aligned for calls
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

    if (target == X64Target::Windows) {
        emitX64WinAlloc(a, data);
    } else {
    // ------------------------------------------------------------------
    // h_rt_alloc(size=RDI) -> RAX: 16-byte aligned bump allocator backed by
    // anonymous mmap. 16-byte block header; total size at [ret-8]; OOM (or a
    // negative / huge / overflowing size) panics with "out of memory".
    // No calls; only caller-saved registers are touched.
    // ------------------------------------------------------------------
    {
        a.bind("h_rt_alloc");
        std::string have = a.newLabel("alloc_have");
        std::string expand = a.newLabel("alloc_expand");
        std::string lenOk = a.newLabel("alloc_lenok");
        std::string oom = a.newLabel("alloc_oom");
        a.movImm(RAX, kAllocSizeLimit);
        a.cmp(RDI, RAX);
        a.jcc(A, oom);  // unsigned: negative or huge size
        // total = (size + 16-byte header + 15) & ~15; always >= 16
        a.addImm(RDI, 31);
        a.andImm(RDI, -16);
        a.mov(R8, RDI);  // total
        a.movSymbol(R9, "h_heap_ptr");
        a.movSymbol(R10, "h_heap_end");
        a.mov(RAX, R9);
        a.add(RAX, R8);
        a.cmp(RAX, R9);
        a.jcc(B, oom);  // wrapped
        a.cmp(RAX, R10);
        a.jcc(BE, have);
        a.bind(expand);
        a.push(R8);  // save total across mmap
        a.movImm(RSI, kMmapThreshold);
        a.cmp(R8, RSI);
        a.jcc(BE, lenOk);
        a.mov(RSI, R8);  // region length = max(total, 16 MiB)
        a.bind(lenOk);
        a.movImm(RDI, 0);
        a.movImm(RDX, 3);  // PROT_READ | PROT_WRITE
        a.movImm(R10, 0x22);  // MAP_PRIVATE | MAP_ANONYMOUS
        a.movImm(R8, 0xFFFFFFFFFFFFFFFFULL);  // fd = -1
        a.movImm(R9, 0);  // offset = 0
        a.movImm(RAX, 9);  // mmap
        a.syscall();
        a.pop(R8);
        a.movImm(RCX, kMmapErrorLimit);
        a.cmp(RAX, RCX);
        a.jcc(AE, oom);  // kernel error (-errno)
        a.mov(R9, RAX);  // base
        a.mov(R10, RAX);
        a.add(R10, RSI);  // end = base + region length (RSI preserved by syscall)
        a.movSymbolStore("h_heap_end", R10);
        a.add(RAX, R8);  // new = base + total
        a.bind(have);
        a.movSymbolStore("h_heap_ptr", RAX);  // bump top
        a.mov(Mem::at(R9, 8), R8);            // chunk header: total at [chunk+8]
        a.lea(RAX, Mem::at(R9, 16));          // return chunk+16 (16-byte aligned)
        a.ret();
        a.bind(oom);
        loadStrChars(a, RDI, data.msgOom);
        a.jmp("h_rt_panic");
    }
    }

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
        std::string copyLoop = a.newLabel("push_copy");
        std::string copied = a.newLabel("push_copied");
        std::string oom = a.newLabel("push_oom");
        a.mov(RCX, Mem::at(RDI, 0));  // len
        a.mov(RDX, Mem::at(RDI, 8));  // cap
        a.cmp(RCX, RDX);
        a.jcc(B, fast);
        a.push(RBP);
        a.mov(RBP, RSP);
        a.subImm(RSP, 48);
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
        a.imul(RDI, R8, 8);
        a.addImm(RDI, 16);
        a.call("h_rt_alloc");
        a.mov(Mem::at(RBP, -40), RAX);  // newarr
        a.mov(RDX, Mem::at(RBP, -32));
        a.mov(Mem::at(RAX, 8), RDX);  // cap = newcap
        a.mov(RCX, Mem::at(RBP, -24));
        a.mov(RDX, RCX);
        a.addImm(RDX, 1);
        a.mov(Mem::at(RAX, 0), RDX);  // len = len+1
        // copy old elements (len qwords)
        a.mov(RSI, Mem::at(RBP, -8));
        a.addImm(RSI, 16);
        a.mov(RDI, Mem::at(RBP, -40));
        a.addImm(RDI, 16);
        a.mov(RCX, Mem::at(RBP, -24));
        a.test(RCX, RCX);
        a.jcc(E, copied);
        a.bind(copyLoop);
        a.mov(RDX, Mem::at(RSI, 0));
        a.mov(Mem::at(RDI, 0), RDX);
        a.addImm(RSI, 8);
        a.addImm(RDI, 8);
        a.dec(RCX);
        a.jcc(NE, copyLoop);
        a.bind(copied);
        // newarr[16 + 8*len] = value
        a.mov(R8, Mem::at(RBP, -40));
        a.lea(R9, Mem::at(R8, 16));
        a.mov(RCX, Mem::at(RBP, -24));
        a.mov(RDX, Mem::at(RBP, -16));
        a.mov(Mem::indexed(R9, RCX, 8, 0), RDX);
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
        a.bind("h_rt_str_parse_float");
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
            a.jcc(G, lInvalid);  // overflow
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
            a.jcc(G, lInvalid);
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
            a.jcc(GE, lInvalid);  // far below half min subnormal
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
            a.jcc(NE, lInvalid);
            a.test(R11, R11);
            a.jcc(NE, lInvalid);
            LD(RAX, P_SIGN);
            a.or_(R8, RAX);
            a.mov(RAX, R8);
            a.jmp(lRetSome);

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
            a.jcc(G, lInvalid);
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
            a.jcc(G, lInvalid);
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
            a.jcc(G, lInvalid);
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
            a.jcc(G, lInvalid);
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
            a.jcc(G, lInvalid);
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
            a.jcc(GE, lInvalid);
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
            a.jcc(NE, lInvalid);
            a.test(R11, R11);
            a.jcc(NE, lInvalid);
            LD(RAX, P_SIGN);
            a.or_(R8, RAX);
            a.mov(RAX, R8);
            a.jmp(lRetSome);
        }

        // ---- returns ----
        a.bind(lRetSome);
        a.mov(RDI, RAX);
        a.call("h_rt_option_some");
        a.jmp(lEpilogue);
        a.bind(lInvalid);
        a.call("h_rt_option_none");
        a.bind(lEpilogue);
        a.mov(RBX, Mem::at(RBP, -8));
        a.mov(R12, Mem::at(RBP, -16));
        a.mov(R13, Mem::at(RBP, -24));
        a.mov(R14, Mem::at(RBP, -32));
        a.mov(R15, Mem::at(RBP, -40));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();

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
}

void emitX64Start(Asm& a, X64Target target) {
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
    a.call("h_main");
    a.mov(RDI, RAX);
    a.call("h_rt_exit");
    a.ud2();
}
