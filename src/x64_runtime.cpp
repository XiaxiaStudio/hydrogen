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
    data.msgStrOob = a.addString("string index out of bounds");
    data.msgFmtNotEnough = a.addString("not enough arguments for format string");
    data.msgFmtTooMany = a.addString("too many arguments for format string");
    data.msgFmtUnmatchedOpen = a.addString("invalid format string: unmatched '{'");
    data.msgFmtUnmatchedClose = a.addString("invalid format string: unmatched '}'");
    data.invalidFloatPrefix = a.addString("invalid Float string: \"");
    data.msgInsertOob = a.addString("insert index out of bounds");
    data.msgRemoveOob = a.addString("remove index out of bounds");
    data.msgRepeat = a.addString("repeat count must be non-negative");
    a.addGlobal("h_heap_ptr", 0);
    a.addGlobal("h_heap_end", 0);
    // Process arguments captured from the initial stack pointer in _start.
    a.addGlobal("h_argc", 0);
    a.addGlobal("h_argv", 0);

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
        auto loadD = [&](int xmm, uint64_t bits) {
            a.movImm(R11, bits);
            a.movqToXmm(xmm, R11);
        };
        // sin/cos core: RDI = bits -> RAX = sin bits, RDX = cos bits.
        const uint64_t kSin[9] = {
            0xBFC5555555555555ULL, 0x3F81111111111111ULL, 0xBF2A01A01A01A01AULL,
            0x3EC71DE3A556C734ULL, 0xBE5AE64567F544E4ULL, 0x3DE6124613A86D09ULL,
            0xBD6AE7F3E733B81FULL, 0x3CE952C77030AD4AULL, 0xBC62F49B46814157ULL};
        const uint64_t kCos[9] = {
            0xBFE0000000000000ULL, 0x3FA5555555555555ULL, 0xBF56C16C16C16C17ULL,
            0x3EFA01A01A01A01AULL, 0xBE927E4FB7789F5CULL, 0x3E21EED8EFF8D898ULL,
            0xBDA93974A8C07C9DULL, 0x3D2AE7F3E733B81FULL, 0xBCA6827863B97D97ULL};
        {
            std::string lZero = a.newLabel("sc_zero");
            std::string lNonFinite = a.newLabel("sc_nonfinite");
            std::string lInf = a.newLabel("sc_inf");
            std::string lq0 = a.newLabel("sc_q0");
            std::string lq1 = a.newLabel("sc_q1");
            std::string lq2 = a.newLabel("sc_q2");
            std::string lqdone = a.newLabel("sc_qdone");
            a.bind("x64_sincos_core");
            a.mov(R8, RDI);  // bits
            a.mov(R9, R8);
            a.shrImm(R9, 63);
            a.movImm(R10, 0x7FFFFFFFFFFFFFFFULL);
            a.mov(R11, R8);
            a.and_(R11, R10);  // abs
            a.test(R11, R11);
            a.jcc(E, lZero);
            a.movImm(R10, 0x7FF0000000000000ULL);
            a.cmp(R11, R10);
            a.jcc(AE, lNonFinite);
            a.movqToXmm(XMM0, R8);
            loadD(XMM1, 0x3FE45F306DC9C883ULL);  // 2/pi
            a.mulsd(XMM1, XMM0);
            a.roundsd(XMM1, XMM1, RoundMode::Nearest);
            a.cvttsd2si(R8, XMM1);  // k
            a.cvtsi2sd(XMM2, R8);   // kd
            loadD(XMM3, 0x3FF921FB54442D18ULL);
            a.mulsd(XMM3, XMM2);
            a.subsd(XMM0, XMM3);
            loadD(XMM3, 0x3C91A62633145C07ULL);
            a.mulsd(XMM3, XMM2);
            a.subsd(XMM0, XMM3);
            loadD(XMM3, 0xB91F1976B7ED8FBCULL);
            a.mulsd(XMM3, XMM2);
            a.subsd(XMM0, XMM3);  // r in XMM0
            a.movsd(XMM6, XMM0);
            a.mulsd(XMM6, XMM0);  // r2
            loadD(XMM7, kSin[8]);
            for (int i = 7; i >= 0; --i) {
                loadD(XMM3, kSin[i]);
                a.mulsd(XMM7, XMM6);
                a.addsd(XMM7, XMM3);
            }
            a.movsd(XMM4, XMM0);  // r
            a.movsd(XMM3, XMM0);
            a.mulsd(XMM3, XMM6);
            a.mulsd(XMM3, XMM7);
            a.addsd(XMM4, XMM3);  // sinr
            loadD(XMM7, kCos[8]);
            for (int i = 7; i >= 0; --i) {
                loadD(XMM3, kCos[i]);
                a.mulsd(XMM7, XMM6);
                a.addsd(XMM7, XMM3);
            }
            loadD(XMM5, 0x3FF0000000000000ULL);
            a.movsd(XMM3, XMM6);
            a.mulsd(XMM3, XMM7);
            a.addsd(XMM5, XMM3);  // cosr
            a.mov(R9, R8);
            a.andImm(R9, 3);
            a.cmpImm(R9, 0);
            a.jcc(E, lq0);
            a.cmpImm(R9, 1);
            a.jcc(E, lq1);
            a.cmpImm(R9, 2);
            a.jcc(E, lq2);
            // q3: sin = -cosr, cos = sinr
            loadD(XMM2, 0x8000000000000000ULL);
            a.movsd(XMM0, XMM5);
            a.xorpd(XMM0, XMM2);
            a.movsd(XMM1, XMM4);
            a.jmp(lqdone);
            a.bind(lq0);
            a.movsd(XMM0, XMM4);
            a.movsd(XMM1, XMM5);
            a.jmp(lqdone);
            a.bind(lq1);
            loadD(XMM2, 0x8000000000000000ULL);
            a.movsd(XMM0, XMM5);
            a.movsd(XMM1, XMM4);
            a.xorpd(XMM1, XMM2);
            a.jmp(lqdone);
            a.bind(lq2);
            loadD(XMM2, 0x8000000000000000ULL);
            a.movsd(XMM0, XMM4);
            a.xorpd(XMM0, XMM2);
            a.movsd(XMM1, XMM5);
            a.xorpd(XMM1, XMM2);
            a.bind(lqdone);
            a.movqFromXmm(RAX, XMM0);
            a.movqFromXmm(RDX, XMM1);
            a.ret();
            a.bind(lZero);
            a.mov(RAX, R8);
            a.movImm(R11, 0x3FF0000000000000ULL);
            a.mov(RDX, R11);
            a.ret();
            a.bind(lNonFinite);
            a.movImm(R10, 0x7FF0000000000000ULL);
            a.cmp(R11, R10);
            a.jcc(E, lInf);
            a.movImm(R11, 0x0008000000000000ULL);
            a.mov(RAX, R8);
            a.or_(RAX, R11);
            a.mov(RDX, RAX);
            a.ret();
            a.bind(lInf);
            a.movImm(RAX, 0x7FF8000000000000ULL);
            a.mov(RDX, RAX);
            a.ret();
        }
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
        a.subImm(RSP, 16);
        a.call("x64_sincos_core");
        a.movqToXmm(XMM0, RAX);
        a.movqToXmm(XMM1, RDX);
        a.divsd(XMM0, XMM1);
        a.movqFromXmm(RAX, XMM0);
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();

        // ---- h_rt_log ----
        {
            const uint64_t kLogC[10] = {
                0x3FF0000000000000ULL, 0x3FD5555555555555ULL, 0x3FC999999999999AULL,
                0x3FC2492492492492ULL, 0x3FBC71C71C71C71CULL, 0x3FB745D1745D1746ULL,
                0x3FB3B13B13B13B14ULL, 0x3FB1111111111111ULL, 0x3FAE1E1E1E1E1E1EULL,
                0x3FAAF286BCA1AF28ULL};
            std::string lZero = a.newLabel("log_zero");
            std::string lNeg = a.newLabel("log_neg");
            std::string lPosInf = a.newLabel("log_posinf");
            std::string lNanIn = a.newLabel("log_nanin");
            std::string lNonFinite = a.newLabel("log_nonfinite");
            std::string lNormal = a.newLabel("log_normal");
            std::string lHaveE = a.newLabel("log_havee");
            std::string lBigM = a.newLabel("log_bigm");
            std::string lMulOk = a.newLabel("log_mulok");
            a.bind("h_rt_log");
            a.mov(R8, RDI);
            a.mov(R9, R8);
            a.shrImm(R9, 63);  // sign
            a.movImm(R10, 0x7FFFFFFFFFFFFFFFULL);
            a.mov(R11, R8);
            a.and_(R11, R10);  // abs
            a.test(R11, R11);
            a.jcc(E, lZero);
            a.movImm(R10, 0x7FF0000000000000ULL);
            a.cmp(R11, R10);
            a.jcc(AE, lNonFinite);
            a.test(R9, R9);
            a.jcc(NE, lNeg);
            a.movqToXmm(XMM0, R8);
            a.mov(RSI, R8);
            a.shrImm(RSI, 52);
            a.andImm(RSI, 0x7ff);
            a.test(RSI, RSI);
            a.jcc(NE, lNormal);
            loadD(XMM1, 0x4330000000000000ULL);  // 2^52
            a.mulsd(XMM0, XMM1);
            a.movqFromXmm(R8, XMM0);
            a.mov(RSI, R8);
            a.shrImm(RSI, 52);
            a.andImm(RSI, 0x7ff);
            a.mov(RAX, RSI);
            a.subImm(RAX, 1075);
            a.jmp(lHaveE);
            a.bind(lNormal);
            a.mov(RAX, RSI);
            a.subImm(RAX, 1023);
            a.bind(lHaveE);
            // build m = mantissa with exponent field 1023
            a.movImm(RDX, 0x000FFFFFFFFFFFFFULL);
            a.mov(R9, R8);
            a.and_(R9, RDX);
            a.movImm(RDX, 0x3FF0000000000000ULL);
            a.or_(R9, RDX);
            a.movqToXmm(XMM1, R9);               // m
            loadD(XMM2, 0x3FF6A09E667F3BCDULL);  // sqrt(2)
            a.ucomisd(XMM1, XMM2);
            a.jcc(A, lBigM);
            a.jmp(lMulOk);
            a.bind(lBigM);
            loadD(XMM2, 0x3FE0000000000000ULL);
            a.mulsd(XMM1, XMM2);
            a.inc(RAX);
            a.bind(lMulOk);
            loadD(XMM2, 0x3FF0000000000000ULL);
            a.movsd(XMM3, XMM1);
            a.subsd(XMM3, XMM2);  // m - 1
            a.addsd(XMM1, XMM2);  // m + 1
            a.divsd(XMM3, XMM1);  // t
            a.movsd(XMM4, XMM3);
            a.mulsd(XMM4, XMM3);  // t2
            loadD(XMM6, kLogC[9]);
            for (int i = 8; i >= 0; --i) {
                loadD(XMM5, kLogC[i]);
                a.mulsd(XMM6, XMM4);
                a.addsd(XMM6, XMM5);
            }
            a.mulsd(XMM3, XMM6);
            a.addsd(XMM3, XMM3);    // logm
            a.cvtsi2sd(XMM5, RAX);  // e
            loadD(XMM6, 0x3D2EF35793C76730ULL);  // ln2_lo
            a.movsd(XMM7, XMM5);
            a.mulsd(XMM7, XMM6);
            a.addsd(XMM3, XMM7);
            loadD(XMM6, 0x3FE62E42FEFA3800ULL);  // ln2_hi
            a.mulsd(XMM5, XMM6);
            a.addsd(XMM5, XMM3);
            a.movqFromXmm(RAX, XMM5);
            a.ret();
            a.bind(lZero);
            a.movImm(RAX, 0xFFF0000000000000ULL);
            a.ret();
            a.bind(lNeg);
            a.movImm(RAX, 0x7FF8000000000000ULL);
            a.ret();
            a.bind(lPosInf);
            a.movImm(RAX, 0x7FF0000000000000ULL);
            a.ret();
            a.bind(lNanIn);
            a.mov(RAX, R8);
            a.movImm(R11, 0x0008000000000000ULL);
            a.or_(RAX, R11);
            a.ret();
            a.bind(lNonFinite);
            a.movImm(R10, 0x7FF0000000000000ULL);
            a.cmp(R11, R10);
            a.jcc(E, lPosInf);
            a.jmp(lNanIn);
        }

        // ---- h_rt_exp ----
        {
            const uint64_t kExpC[17] = {
                0x3FF0000000000000ULL, 0x3FF0000000000000ULL, 0x3FE0000000000000ULL,
                0x3FC5555555555555ULL, 0x3FA5555555555555ULL, 0x3F81111111111111ULL,
                0x3F56C16C16C16C17ULL, 0x3F2A01A01A01A01AULL, 0x3EFA01A01A01A01AULL,
                0x3EC71DE3A556C734ULL, 0x3E927E4FB7789F5CULL, 0x3E5AE64567F544E4ULL,
                0x3E21EED8EFF8D898ULL, 0x3DE6124613A86D09ULL, 0x3DA93974A8C07C9DULL,
                0x3D6AE7F3E733B81FULL, 0x3D2AE7F3E733B81FULL};
            std::string lNanIn = a.newLabel("exp_nanin");
            std::string lInfPath = a.newLabel("exp_infpath");
            std::string lInf = a.newLabel("exp_inf");
            std::string lZero = a.newLabel("exp_zero");
            std::string lSubScale = a.newLabel("exp_subscale");
            std::string lPowOk = a.newLabel("exp_powok");
            a.bind("h_rt_exp");
            a.mov(R8, RDI);
            a.mov(R9, R8);
            a.shrImm(R9, 63);
            a.movImm(R10, 0x7FFFFFFFFFFFFFFFULL);
            a.mov(R11, R8);
            a.and_(R11, R10);
            a.movImm(R10, 0x7FF0000000000000ULL);
            a.cmp(R11, R10);
            a.jcc(A, lNanIn);
            a.jcc(E, lInfPath);
            a.movqToXmm(XMM0, R8);
            loadD(XMM1, 0x40862E42FEFA39EFULL);  // ~709.78
            a.ucomisd(XMM0, XMM1);
            a.jcc(A, lInf);
            loadD(XMM1, 0xC0874910D52D3051ULL);  // ~-745.13
            a.ucomisd(XMM0, XMM1);
            a.jcc(B, lZero);
            loadD(XMM1, 0x3FF71547652B82FEULL);  // 1/ln2
            a.mulsd(XMM1, XMM0);
            a.roundsd(XMM1, XMM1, RoundMode::Nearest);
            a.cvttsd2si(R10, XMM1);  // k
            a.cvtsi2sd(XMM2, R10);   // kd
            loadD(XMM3, 0x3FE62E42FEFA3800ULL);  // ln2_hi
            a.mulsd(XMM3, XMM2);
            a.subsd(XMM0, XMM3);
            loadD(XMM3, 0x3D2EF35793C76730ULL);  // ln2_lo
            a.mulsd(XMM3, XMM2);
            a.subsd(XMM0, XMM3);  // r
            loadD(XMM6, kExpC[16]);
            for (int i = 15; i >= 0; --i) {
                loadD(XMM5, kExpC[i]);
                a.mulsd(XMM6, XMM0);
                a.addsd(XMM6, XMM5);
            }
            a.cmpImm(R10, 1024);
            a.jcc(G, lInf);
            a.cmpImm(R10, -1075);
            a.jcc(L, lZero);
            a.mov(RDX, R10);
            a.addImm(RDX, 1023);
            a.cmpImm(R10, -1022);
            a.jcc(L, lSubScale);
            a.bind(lPowOk);
            a.shlImm(RDX, 52);
            a.movqToXmm(XMM4, RDX);
            a.mulsd(XMM6, XMM4);
            a.movqFromXmm(RAX, XMM6);
            a.ret();
            a.bind(lSubScale);
            a.mov(RDX, R10);
            a.addImm(RDX, 2023);
            a.shlImm(RDX, 52);
            a.movqToXmm(XMM4, RDX);
            a.mulsd(XMM6, XMM4);
            loadD(XMM4, 0x0170000000000000ULL);  // 2^-1000
            a.mulsd(XMM6, XMM4);
            a.movqFromXmm(RAX, XMM6);
            a.ret();
            a.bind(lInf);
            a.movImm(RAX, 0x7FF0000000000000ULL);
            a.ret();
            a.bind(lZero);
            a.movImm(RAX, 0);
            a.ret();
            a.bind(lNanIn);
            a.mov(RAX, R8);
            a.movImm(R11, 0x0008000000000000ULL);
            a.or_(RAX, R11);
            a.ret();
            a.bind(lInfPath);
            a.test(R9, R9);
            a.jcc(NE, lZero);
            a.jmp(lInf);
        }

        // ---- h_rt_pow ----
        {
            std::string lYNotZero = a.newLabel("pow_ynz");
            std::string lXNotOne = a.newLabel("pow_xno");
            std::string lSqrt = a.newLabel("pow_sqrt");
            std::string lInvSqrt = a.newLabel("pow_invsqrt");
            std::string lNotInt = a.newLabel("pow_notint");
            std::string lPosN = a.newLabel("pow_posn");
            std::string lIntLoop = a.newLabel("pow_intloop");
            std::string lSkipMul = a.newLabel("pow_skipmul");
            std::string lIntDone = a.newLabel("pow_intdone");
            std::string lIntRet = a.newLabel("pow_intret");
            std::string lNan = a.newLabel("pow_nan");
            std::string lZeroBase = a.newLabel("pow_zerobase");
            std::string lInfRet = a.newLabel("pow_infret");
            a.bind("h_rt_pow");
            a.push(RBP);
            a.mov(RBP, RSP);
            a.subImm(RSP, 48);
            a.mov(Mem::at(RBP, -8), RDI);
            a.mov(Mem::at(RBP, -16), RSI);
            auto finish = [&]() {
                a.mov(RSP, RBP);
                a.pop(RBP);
                a.ret();
            };
            // y == 0 -> 1
            a.mov(R8, RSI);
            a.shlImm(R8, 1);
            a.test(R8, R8);
            a.jcc(NE, lYNotZero);
            a.movImm(RAX, 0x3FF0000000000000ULL);
            finish();
            a.bind(lYNotZero);
            // x == 1 -> 1
            a.movImm(R8, 0x3FF0000000000000ULL);
            a.cmp(RDI, R8);
            a.jcc(NE, lXNotOne);
            a.movImm(RAX, 0x3FF0000000000000ULL);
            finish();
            a.bind(lXNotOne);
            // y == +-0.5
            a.movImm(R8, 0x3FE0000000000000ULL);
            a.cmp(RSI, R8);
            a.jcc(E, lSqrt);
            a.movImm(R8, 0xBFE0000000000000ULL);
            a.cmp(RSI, R8);
            a.jcc(E, lInvSqrt);
            // integer y (|y| < 2^53, y == trunc(y))
            a.movqToXmm(XMM0, RSI);
            loadD(XMM1, 0x4340000000000000ULL);  // 2^53
            a.movsd(XMM2, XMM0);
            loadD(XMM3, 0x7FFFFFFFFFFFFFFFULL);
            a.andpd(XMM2, XMM3);
            a.ucomisd(XMM2, XMM1);
            a.jcc(AE, lNotInt);
            a.roundsd(XMM3, XMM0, RoundMode::Trunc);
            a.ucomisd(XMM3, XMM0);
            a.jcc(NE, lNotInt);
            a.cvttsd2si(R10, XMM0);
            a.movImm(RDI, 0);  // negative exponent flag (R11 is loadD scratch)
            a.test(R10, R10);
            a.jcc(NS, lPosN);
            a.movImm(RDI, 1);
            a.neg(R10);
            a.bind(lPosN);
            a.mov(R8, Mem::at(RBP, -8));
            a.movqToXmm(XMM4, R8);  // base
            loadD(XMM5, 0x3FF0000000000000ULL);
            a.bind(lIntLoop);
            a.test(R10, R10);
            a.jcc(E, lIntDone);
            a.testImm(R10, 1);
            a.jcc(E, lSkipMul);
            a.mulsd(XMM5, XMM4);
            a.bind(lSkipMul);
            a.mulsd(XMM4, XMM4);
            a.shrImm(R10, 1);
            a.jmp(lIntLoop);
            a.bind(lIntDone);
            a.test(RDI, RDI);
            a.jcc(E, lIntRet);
            loadD(XMM6, 0x3FF0000000000000ULL);
            a.divsd(XMM6, XMM5);
            a.movsd(XMM5, XMM6);
            a.bind(lIntRet);
            a.movqFromXmm(RAX, XMM5);
            finish();
            a.bind(lNotInt);
            // NaN inputs?
            a.mov(R8, Mem::at(RBP, -8));
            a.mov(R9, R8);
            a.shlImm(R9, 1);
            a.movImm(R10, 0xFFE0000000000000ULL);
            a.cmp(R9, R10);
            a.jcc(A, lNan);
            a.mov(R9, Mem::at(RBP, -16));
            a.shlImm(R9, 1);
            a.cmp(R9, R10);
            a.jcc(A, lNan);
            // x == 0?
            a.mov(R9, R8);
            a.shlImm(R9, 1);
            a.test(R9, R9);
            a.jcc(E, lZeroBase);
            // x < 0 -> NaN
            a.test(R8, R8);
            a.jcc(S, lNan);
            // general: exp(y * log(x))
            a.mov(RDI, R8);
            a.call("h_rt_log");
            a.movqToXmm(XMM0, RAX);
            a.mov(R8, Mem::at(RBP, -16));
            a.movqToXmm(XMM1, R8);
            a.mulsd(XMM0, XMM1);
            a.movqFromXmm(RDI, XMM0);
            a.call("h_rt_exp");
            finish();
            a.bind(lZeroBase);
            a.mov(R8, Mem::at(RBP, -16));
            a.test(R8, R8);
            a.jcc(S, lInfRet);
            a.movImm(RAX, 0);
            finish();
            a.bind(lNan);
            a.movImm(RAX, 0x7FF8000000000000ULL);
            finish();
            a.bind(lInfRet);
            a.movImm(RAX, 0x7FF0000000000000ULL);
            finish();
            a.bind(lSqrt);
            a.mov(R8, Mem::at(RBP, -8));
            a.movqToXmm(XMM0, R8);
            a.sqrtsd(XMM0, XMM0);
            a.movqFromXmm(RAX, XMM0);
            finish();
            a.bind(lInvSqrt);
            a.mov(R8, Mem::at(RBP, -8));
            a.movqToXmm(XMM0, R8);
            a.sqrtsd(XMM0, XMM0);
            loadD(XMM1, 0x3FF0000000000000ULL);
            a.divsd(XMM1, XMM0);
            a.movqFromXmm(RAX, XMM1);
            finish();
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
}

void emitX64Start(Asm& a) {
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
