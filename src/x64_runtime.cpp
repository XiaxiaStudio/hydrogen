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

}  // namespace

void emitX64Runtime(Asm& a, X64RuntimeData& data) {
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
    a.addGlobal("h_heap_ptr", 0);
    a.addGlobal("h_heap_end", 0);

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

    // h_rt_build_args is optional in the MVP and intentionally not emitted yet.
}

void emitX64Start(Asm& a) {
    a.bind("_start");
    // Linux x86-64 process entry: RSP is 16-byte aligned and points at argc;
    // no arguments are passed to main in the MVP. Normalise RSP and call the
    // generated main; its RAX result (0 for Unit) becomes the exit status.
    a.andImm(RSP, -16);
    a.call("h_main");
    a.mov(RDI, RAX);
    a.call("h_rt_exit");
    a.ud2();
}
