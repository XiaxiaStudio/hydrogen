#include "native_rt_ffi.hpp"

#include <initializer_list>

namespace {

using namespace a64;

// Same frame convention as the other native runtime modules (x29/x30 saved,
// 16-byte aligned stack).
void saveRegs(Asm& a, std::initializer_list<int> regs) {
    a.stpPre(X29, X30, SP, -16);
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    if (bytes) a.subi(SP, SP, static_cast<uint32_t>(bytes));
    size_t i = 0;
    for (int r : regs) {
        a.str(r, SP, static_cast<uint32_t>(i * 8));
        ++i;
    }
}

void restoreRegs(Asm& a, std::initializer_list<int> regs) {
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    size_t i = 0;
    for (int r : regs) {
        a.ldr(r, SP, static_cast<uint32_t>(i * 8));
        ++i;
    }
    if (bytes) a.addi(SP, SP, static_cast<uint32_t>(bytes));
    a.ldpPost(X29, X30, SP, 16);
}

}  // namespace

void emitNativeFfiRuntime(Asm& a) {
    // h_rt_str_to_cstr(x0 = H String ptr) -> x0 = NUL-terminated copy.
    // Layout of an H String: length at [ptr-8]; bytes follow at ptr. No NUL
    // terminator is guaranteed, so always copy to len+1 fresh bytes.
    a.bind("h_rt_str_to_cstr");
    saveRegs(a, {X19, X20, X21, X22});
    a.mov(X19, X0);        // source H string pointer
    a.movz(X20, 0);        // length = 0
    std::string haveLen = a.newLabel("ffi_cstr_len");
    a.cbz(X19, haveLen);   // defensive: null H pointer behaves like ""
    a.ldur(X20, X19, -8);  // len at [ptr-8]
    a.bind(haveLen);
    a.addi(X0, X20, 1);    // len + 1 (NUL)
    a.bl("h_rt_alloc");    // bump allocator; OOM panics via h_rt_panic
    a.mov(X21, X0);        // destination buffer
    a.movz(X22, 0);        // copy index
    std::string loop = a.newLabel("ffi_cstr_loop");
    std::string done = a.newLabel("ffi_cstr_done");
    a.bind(loop);
    a.cmp(X22, X20);
    a.bcond(GE, done);
    a.add(X9, X19, X22);
    a.ldrb(X10, X9, 0);
    a.add(X11, X21, X22);
    a.strb(X10, X11, 0);
    a.addi(X22, X22, 1);
    a.b(loop);
    a.bind(done);
    a.add(X9, X21, X20);
    a.strb(XZR, X9, 0);    // NUL terminator
    a.mov(X0, X21);
    restoreRegs(a, {X19, X20, X21, X22});
    a.ret();
}
