#include "native_rt_io.hpp"

#include <initializer_list>
#include <vector>

// Native AArch64 runtime extensions for Hydrogen: environment, stdin line
// reading, file I/O, clocks/sleep, and subprocess capture.  See
// native_rt_io.hpp for the full interface contract, calling convention, data
// layouts, envp derivation, and error message texts.
//
// Only the core runtime helpers are used: h_rt_alloc, h_rt_realloc,
// h_rt_write, h_rt_cstr_to_str, h_rt_str_concat, h_rt_i64_to_str, the globals
// h_argc/h_argv, and the Linux syscall ABI for AArch64.  No libc, no external
// runtime, no symbols from the other extension modules.

namespace {

using namespace a64;

// Stack helpers.  Push X29/X30 first, then pairs of registers (an odd final
// register is paired with XZR, which STP stores harmlessly and LDP discards).
// SP stays 16-byte aligned throughout.
void saveRegs(Asm& a, std::initializer_list<int> regs) {
    a.stpPre(X29, X30, SP, -16);
    auto it = regs.begin();
    while (it != regs.end()) {
        int r1 = *it++;
        int r2 = (it != regs.end()) ? *it++ : XZR;
        a.stpPre(r1, r2, SP, -16);
    }
}

void restoreRegs(Asm& a, std::initializer_list<int> regs) {
    std::vector<int> v(regs.begin(), regs.end());
    size_t n = v.size();
    if (n % 2 == 1) {
        a.ldpPost(v[n - 1], XZR, SP, 16);
        --n;
    }
    for (size_t i = n; i >= 2; i -= 2) a.ldpPost(v[i - 2], v[i - 1], SP, 16);
    a.ldpPost(X29, X30, SP, 16);
}

}  // namespace

void emitNativeIoRuntime(Asm& a) {
    // -----------------------------------------------------------------------
    // Static data: H strings (len header + bytes + NUL) and globals.
    // -----------------------------------------------------------------------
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
    a.addGlobal("h_io_envp", 0);        // cached envp; 0 = derive lazily
    a.addGlobal("h_io_empty_envp", 0);  // NULL envp entry for empty environment
    // h_rt_clock() epoch: CLOCK_MONOTONIC nanoseconds captured on the first
    // call (0 = not yet captured).  Matches the C++ reference, whose
    // clock_seconds() starts its steady_clock epoch at first call.
    a.addGlobal("h_io_clock_start_ns", 0);

    // Loads an H-string pointer (header label + 8) into reg.
    auto hstr = [&](int reg, const std::string& header) {
        a.movAbs(reg, header);
        a.addi(reg, reg, 8);
    };

    // =======================================================================
    // Internal helpers
    // =======================================================================

    // h_rt_io_make_block(x0=tag, x1=payload) -> x0=16-byte Option/Result block
    {
        a.bind("h_rt_io_make_block");
        a.stpPre(X29, X30, SP, -16);
        a.stpPre(X19, X20, SP, -16);
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.movz(X0, 16);
        a.bl("h_rt_alloc");
        a.str(X19, X0, 0);
        a.str(X20, X0, 8);
        a.ldpPost(X19, X20, SP, 16);
        a.ldpPost(X29, X30, SP, 16);
        a.ret();
    }

    // h_rt_io_make_err1(x0=msg String) -> x0=Result Err(msg)
    {
        a.bind("h_rt_io_make_err1");
        a.mov(X1, X0);
        a.movz(X0, 1);
        a.b("h_rt_io_make_block");
    }

    // h_rt_io_make_err2(x0=prefix String, x1=arg String) -> Result Err(prefix+arg)
    {
        a.bind("h_rt_io_make_err2");
        saveRegs(a, {X19, X20});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.bl("h_rt_str_concat");
        a.mov(X1, X0);
        a.movz(X0, 1);
        a.bl("h_rt_io_make_block");
        restoreRegs(a, {X19, X20});
        a.ret();
    }

    // h_rt_io_err_num(x0=prefix String, x1=Int) -> Result Err(prefix+decimal(x1))
    {
        a.bind("h_rt_io_err_num");
        saveRegs(a, {X19, X20});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X0, X20);
        a.bl("h_rt_i64_to_str");
        a.mov(X1, X0);
        a.mov(X0, X19);
        a.bl("h_rt_str_concat");
        a.mov(X1, X0);
        a.movz(X0, 1);
        a.bl("h_rt_io_make_block");
        restoreRegs(a, {X19, X20});
        a.ret();
    }

    // h_rt_io_to_cstr(x0=String) -> x0=heap char* with trailing NUL
    {
        a.bind("h_rt_io_to_cstr");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.ldur(X20, X19, -8);  // len
        a.addi(X0, X20, 1);
        a.bl("h_rt_alloc");
        a.mov(X21, X0);  // dst
        a.movz(X22, 0);  // i
        std::string cpLoop = a.newLabel("c2s_loop");
        std::string cpDone = a.newLabel("c2s_done");
        a.bind(cpLoop);
        a.cmp(X22, X20);
        a.bcond(GE, cpDone);
        a.add(X9, X19, X22);
        a.ldrb(X10, X9, 0);
        a.add(X11, X21, X22);
        a.strb(X10, X11, 0);
        a.addi(X22, X22, 1);
        a.b(cpLoop);
        a.bind(cpDone);
        a.add(X11, X21, X20);
        a.strb(XZR, X11, 0);
        a.mov(X0, X21);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_io_str_from_buf(x0=src, x1=len) -> x0=H String (copies bytes)
    {
        a.bind("h_rt_io_str_from_buf");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.addi(X0, X20, 8);
        a.bl("h_rt_alloc");
        a.mov(X21, X0);       // header base
        a.str(X20, X21, 0);   // [base] = len
        a.movz(X22, 0);
        std::string cpLoop = a.newLabel("b2s_loop");
        std::string cpDone = a.newLabel("b2s_done");
        a.bind(cpLoop);
        a.cmp(X22, X20);
        a.bcond(GE, cpDone);
        a.add(X9, X19, X22);
        a.ldrb(X10, X9, 0);
        a.addi(X11, X21, 8);
        a.add(X11, X11, X22);
        a.strb(X10, X11, 0);
        a.addi(X22, X22, 1);
        a.b(cpLoop);
        a.bind(cpDone);
        a.addi(X0, X21, 8);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_io_get_envp() -> x0=envp (lazy derivation from h_argc/h_argv)
    {
        a.bind("h_rt_io_get_envp");
        a.movAbs(X9, "h_io_envp");
        a.ldr(X0, X9, 0);
        std::string have = a.newLabel("ge_have");
        std::string empty = a.newLabel("ge_empty");
        a.cbnz(X0, have);
        a.movAbs(X10, "h_argc");
        a.ldr(X11, X10, 0);
        a.movAbs(X12, "h_argv");
        a.ldr(X13, X12, 0);
        a.cbz(X13, empty);
        a.addi(X11, X11, 1);
        a.movz(X14, 8);
        a.mul(X11, X11, X14);
        a.add(X0, X13, X11);
        a.str(X0, X9, 0);
        a.ret();
        a.bind(empty);
        a.movAbs(X0, "h_io_empty_envp");
        a.ret();
        a.bind(have);
        a.ret();
    }

    // h_rt_io_env_value_cstr(x0=name C string) -> x0=value C string or 0
    {
        a.bind("h_rt_io_env_value_cstr");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.bl("h_rt_io_get_envp");
        a.mov(X20, X0);  // envp cursor
        std::string loop = a.newLabel("ev_loop");
        std::string cmpLoop = a.newLabel("ev_cmp");
        std::string checkEq = a.newLabel("ev_eq");
        std::string next = a.newLabel("ev_next");
        std::string notFound = a.newLabel("ev_none");
        a.bind(loop);
        a.ldr(X21, X20, 0);
        a.cbz(X21, notFound);
        a.movz(X22, 0);
        a.bind(cmpLoop);
        a.add(X9, X19, X22);
        a.ldrb(X10, X9, 0);
        a.cbz(X10, checkEq);
        a.add(X11, X21, X22);
        a.ldrb(X12, X11, 0);
        a.cmp(X10, X12);
        a.bcond(NE, next);
        a.addi(X22, X22, 1);
        a.b(cmpLoop);
        a.bind(checkEq);
        a.add(X11, X21, X22);
        a.ldrb(X12, X11, 0);
        a.cmpi(X12, 61);  // '='
        a.bcond(NE, next);
        a.addi(X0, X11, 1);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
        a.bind(next);
        a.addi(X20, X20, 8);
        a.b(loop);
        a.bind(notFound);
        a.movz(X0, 0);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_io_build_candidates(x0=cmd C string, x1=cmdLen) -> x0=NULL-terminated
    // char* array of execve candidate paths.  Single candidate when cmd has a
    // '/', otherwise one candidate per PATH component (empty -> "."; default
    // "/bin:/usr/bin" when PATH is unset).
    {
        a.bind("h_rt_io_build_candidates");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.mov(X19, X0);  // cmdCstr
        a.mov(X20, X1);  // cmdLen

        std::string slashLoop = a.newLabel("bc_slash");
        std::string hasSlash = a.newLabel("bc_hasslash");
        std::string noSlash = a.newLabel("bc_noslash");
        std::string done = a.newLabel("bc_done");
        a.movz(X9, 0);
        a.bind(slashLoop);
        a.cmp(X9, X20);
        a.bcond(GE, noSlash);
        a.add(X10, X19, X9);
        a.ldrb(X11, X10, 0);
        a.cmpi(X11, 47);  // '/'
        a.bcond(EQ, hasSlash);
        a.addi(X9, X9, 1);
        a.b(slashLoop);

        a.bind(hasSlash);
        a.movz(X0, 16);
        a.bl("h_rt_alloc");
        a.str(X19, X0, 0);
        a.str(XZR, X0, 8);
        a.b(done);

        a.bind(noSlash);
        hstr(X0, sPath);
        a.bl("h_rt_io_env_value_cstr");
        std::string pathOk = a.newLabel("bc_pathok");
        a.cbnz(X0, pathOk);
        hstr(X0, sDefaultPath);
        a.bind(pathOk);
        a.mov(X21, X0);  // PATH string (or default)

        // Count ':' separated components.
        a.movz(X22, 1);
        a.mov(X9, X21);
        std::string cntLoop = a.newLabel("bc_cnt");
        std::string cntNext = a.newLabel("bc_cntnext");
        std::string cntDone = a.newLabel("bc_cntdone");
        a.bind(cntLoop);
        a.ldrb(X10, X9, 0);
        a.cbz(X10, cntDone);
        a.cmpi(X10, 58);  // ':'
        a.bcond(NE, cntNext);
        a.addi(X22, X22, 1);
        a.bind(cntNext);
        a.addi(X9, X9, 1);
        a.b(cntLoop);
        a.bind(cntDone);

        // Allocate (count + 1) pointer slots.
        a.addi(X0, X22, 1);
        a.movz(X9, 8);
        a.mul(X0, X0, X9);
        a.bl("h_rt_alloc");
        a.mov(X23, X0);   // array
        a.movz(X24, 0);   // out count
        a.mov(X25, X21);  // component cursor

        std::string compLoop = a.newLabel("bc_comp");
        std::string scanLoop = a.newLabel("bc_scan");
        std::string scanEnd = a.newLabel("bc_scanend");
        std::string haveLen = a.newLabel("bc_havelen");
        std::string copyComp = a.newLabel("bc_copycomp");
        std::string copyCompLoop = a.newLabel("bc_copycomploop");
        std::string copyCompDone = a.newLabel("bc_copycompdone");
        std::string copySep = a.newLabel("bc_copysep");
        std::string cmdCopyLoop = a.newLabel("bc_cmdloop");
        std::string cmdCopyDone = a.newLabel("bc_cmddone");
        std::string compDone = a.newLabel("bc_compdone");
        a.bind(compLoop);
        a.mov(X9, X25);
        a.bind(scanLoop);
        a.ldrb(X10, X9, 0);
        a.cbz(X10, scanEnd);
        a.cmpi(X10, 58);  // ':'
        a.bcond(EQ, scanEnd);
        a.addi(X9, X9, 1);
        a.b(scanLoop);
        a.bind(scanEnd);
        a.sub(X26, X9, X25);  // component length
        a.mov(X27, X9);       // next cursor (at ':' or NUL)

        // Candidate allocation: max(compLen,1) + '/' + cmd + NUL.
        a.mov(X28, X26);
        a.cbnz(X28, haveLen);
        a.movz(X28, 1);
        a.bind(haveLen);
        a.addi(X0, X28, 1);
        a.add(X0, X0, X20);
        a.bl("h_rt_alloc");
        a.mov(X14, X0);  // candidate buffer (no calls until next iteration)
        a.cbnz(X26, copyComp);
        // Empty component -> ".".
        a.movz(X10, 46);  // '.'
        a.strb(X10, X14, 0);
        a.addi(X15, X14, 1);
        a.b(copySep);
        a.bind(copyComp);
        a.movz(X11, 0);
        a.bind(copyCompLoop);
        a.cmp(X11, X26);
        a.bcond(GE, copyCompDone);
        a.add(X12, X25, X11);
        a.ldrb(X13, X12, 0);
        a.add(X9, X14, X11);
        a.strb(X13, X9, 0);
        a.addi(X11, X11, 1);
        a.b(copyCompLoop);
        a.bind(copyCompDone);
        a.add(X15, X14, X26);
        a.bind(copySep);
        a.movz(X10, 47);  // '/'
        a.strb(X10, X15, 0);
        a.addi(X15, X15, 1);
        a.movz(X11, 0);
        a.bind(cmdCopyLoop);
        a.cmp(X11, X20);
        a.bcond(GE, cmdCopyDone);
        a.add(X12, X19, X11);
        a.ldrb(X13, X12, 0);
        a.add(X9, X15, X11);
        a.strb(X13, X9, 0);
        a.addi(X11, X11, 1);
        a.b(cmdCopyLoop);
        a.bind(cmdCopyDone);
        a.add(X9, X15, X20);
        a.strb(XZR, X9, 0);
        a.strReg(X14, X23, X24);
        a.addi(X24, X24, 1);
        a.ldrb(X10, X27, 0);
        a.cbz(X10, compDone);
        a.addi(X25, X27, 1);
        a.b(compLoop);
        a.bind(compDone);
        a.strReg(XZR, X23, X24);
        a.mov(X0, X23);

        a.bind(done);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // h_rt_io_errno_str(x0=positive errno) -> x0=H String (glibc strerror text)
    // Covers the errnos that pipe2/clone can return (and a few common ones);
    // unknown values become "Unknown error <N>" like glibc strerror.
    {
        a.bind("h_rt_io_errno_str");
        a.stpPre(X29, X30, SP, -16);
        a.stpPre(X19, X20, SP, -16);
        a.mov(X19, X0);
        struct ErrEnt {
            int code;
            const std::string* text;
        };
        ErrEnt ents[] = {
            {1, &sErrPerm},    {2, &sErrNoent},  {9, &sErrBadf},   {11, &sErrAgain},
            {12, &sErrNomem},  {13, &sErrAcces}, {22, &sErrInval}, {23, &sErrNfile},
            {24, &sErrMfile},  {38, &sErrNosys},
        };
        std::string done = a.newLabel("ees_done");
        for (const auto& e : ents) {
            std::string next = a.newLabel("ees_next");
            a.cmpi(X19, static_cast<uint32_t>(e.code));
            a.bcond(NE, next);
            hstr(X0, *e.text);
            a.b(done);
            a.bind(next);
        }
        a.mov(X0, X19);
        a.bl("h_rt_i64_to_str");
        a.mov(X1, X0);
        hstr(X0, sUnknownErr);
        a.bl("h_rt_str_concat");
        a.bind(done);
        a.ldpPost(X19, X20, SP, 16);
        a.ldpPost(X29, X30, SP, 16);
        a.ret();
    }

    // h_rt_io_clock_ms(x0=clockid) -> x0=ms since clock epoch (0 on syscall error)
    {
        a.bind("h_rt_io_clock_ms");
        a.subi(SP, SP, 16);
        a.addi(X1, SP, 0);
        a.movz(X8, 113);  // clock_gettime
        a.svc(0);
        a.cmpi(X0, 0);
        std::string err = a.newLabel("ck_err");
        a.bcond(LT, err);
        a.ldr(X9, SP, 0);    // tv_sec
        a.ldr(X10, SP, 8);   // tv_nsec
        a.movz(X11, 1000);
        a.mul(X9, X9, X11);
        a.movImm(X12, 1000000);
        a.udiv(X10, X10, X12);
        a.add(X0, X9, X10);
        a.addi(SP, SP, 16);
        a.ret();
        a.bind(err);
        a.movz(X0, 0);
        a.addi(SP, SP, 16);
        a.ret();
    }

    // =======================================================================
    // Public: environment
    // =======================================================================

    // h_rt_env(x0=name String) -> x0=Option<String>
    {
        a.bind("h_rt_env");
        saveRegs(a, {X19, X20, X21, X22, X23});
        a.mov(X19, X0);
        a.ldur(X20, X19, -8);  // nameLen
        a.bl("h_rt_io_get_envp");
        a.mov(X21, X0);  // envp cursor

        std::string loop = a.newLabel("env_loop");
        std::string cmpLoop = a.newLabel("env_cmp");
        std::string checkEq = a.newLabel("env_eq");
        std::string next = a.newLabel("env_next");
        std::string none = a.newLabel("env_none");
        a.bind(loop);
        a.ldr(X22, X21, 0);
        a.cbz(X22, none);
        a.movz(X23, 0);
        a.bind(cmpLoop);
        a.cmp(X23, X20);
        a.bcond(GE, checkEq);
        a.add(X9, X19, X23);
        a.ldrb(X10, X9, 0);
        a.add(X11, X22, X23);
        a.ldrb(X12, X11, 0);
        a.cmp(X10, X12);
        a.bcond(NE, next);
        a.addi(X23, X23, 1);
        a.b(cmpLoop);
        a.bind(checkEq);
        a.add(X11, X22, X20);
        a.ldrb(X12, X11, 0);
        a.cmpi(X12, 61);  // '='
        a.bcond(NE, next);
        a.addi(X0, X11, 1);  // value C string
        a.bl("h_rt_cstr_to_str");
        a.mov(X1, X0);
        a.movz(X0, 0);  // Some
        a.bl("h_rt_io_make_block");
        std::string ret = a.newLabel("env_ret");
        a.b(ret);
        a.bind(next);
        a.addi(X21, X21, 8);
        a.b(loop);
        a.bind(none);
        a.movz(X0, 1);  // None
        a.movz(X1, 0);
        a.bl("h_rt_io_make_block");
        a.bind(ret);
        restoreRegs(a, {X19, X20, X21, X22, X23});
        a.ret();
    }

    // h_rt_init_env(x0=argc, x1=argv): explicit startup init for custom _start.
    {
        a.bind("h_rt_init_env");
        a.movAbs(X9, "h_argc");
        a.str(X0, X9, 0);
        a.movAbs(X10, "h_argv");
        a.str(X1, X10, 0);
        a.movAbs(X11, "h_io_envp");
        std::string clear = a.newLabel("ie_clear");
        a.cbz(X1, clear);
        a.addi(X0, X0, 1);
        a.movz(X12, 8);
        a.mul(X0, X0, X12);
        a.add(X0, X1, X0);
        a.str(X0, X11, 0);
        a.ret();
        a.bind(clear);
        a.str(XZR, X11, 0);
        a.ret();
    }

    // =======================================================================
    // Public: read_line
    // =======================================================================

    // h_rt_read_line() -> x0=Option<String>
    {
        a.bind("h_rt_read_line");
        saveRegs(a, {X19, X20, X21, X22});
        a.subi(SP, SP, 16);  // 1-byte read buffer at [SP]

        a.movz(X0, 64);
        a.bl("h_rt_alloc");
        a.mov(X19, X0);   // buffer
        a.movz(X20, 64);  // capacity
        a.movz(X21, 0);   // length

        std::string loop = a.newLabel("rl_loop");
        std::string gotByte = a.newLabel("rl_got");
        std::string eof = a.newLabel("rl_eof");
        std::string doneSome = a.newLabel("rl_some");
        std::string doneNone = a.newLabel("rl_none");
        std::string doneRet = a.newLabel("rl_ret");
        std::string noGrow = a.newLabel("rl_nogrow");

        a.bind(loop);
        a.movz(X0, 0);   // fd 0
        a.addi(X1, SP, 0);
        a.movz(X2, 1);
        a.movz(X8, 63);  // read
        a.svc(0);
        a.cmpi(X0, 1);
        a.bcond(EQ, gotByte);
        a.cmpi(X0, 0);
        a.bcond(EQ, eof);
        a.movImm(X9, static_cast<uint64_t>(-4));  // EINTR
        a.cmp(X0, X9);
        a.bcond(EQ, loop);
        a.b(doneNone);

        a.bind(gotByte);
        a.ldrb(X22, SP, 0);
        a.cmpi(X22, 10);  // '\n'
        a.bcond(EQ, doneSome);
        a.cmp(X21, X20);
        a.bcond(LT, noGrow);
        a.add(X20, X20, X20);
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.bl("h_rt_realloc");
        a.mov(X19, X0);
        a.bind(noGrow);
        a.add(X9, X19, X21);
        a.strb(X22, X9, 0);
        a.addi(X21, X21, 1);
        a.b(loop);

        a.bind(eof);
        a.cbz(X21, doneNone);

        a.bind(doneSome);
        a.mov(X0, X19);
        a.mov(X1, X21);
        a.bl("h_rt_io_str_from_buf");
        a.mov(X1, X0);
        a.movz(X0, 0);  // Some
        a.bl("h_rt_io_make_block");
        a.b(doneRet);

        a.bind(doneNone);
        a.movz(X0, 1);  // None
        a.movz(X1, 0);
        a.bl("h_rt_io_make_block");

        a.bind(doneRet);
        a.addi(SP, SP, 16);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // =======================================================================
    // Public: files
    // =======================================================================

    // h_rt_read_file(x0=path String) -> x0=Result<String,String>
    {
        a.bind("h_rt_read_file");
        saveRegs(a, {X19, X20, X21, X22, X23, X24});
        a.mov(X19, X0);  // path String
        a.bl("h_rt_io_to_cstr");
        a.mov(X24, X0);  // path C string

        a.movImm(X0, static_cast<uint64_t>(-100));  // AT_FDCWD
        a.mov(X1, X24);
        a.movz(X2, 0);   // O_RDONLY
        a.movz(X3, 0);
        a.movz(X8, 56);  // openat
        a.svc(0);
        a.cmpi(X0, 0);
        std::string openFail = a.newLabel("rf_openfail");
        a.bcond(LT, openFail);
        a.mov(X20, X0);  // fd

        a.movz(X0, 4096);
        a.bl("h_rt_alloc");
        a.mov(X21, X0);   // buffer
        a.movz(X22, 0);   // length
        a.movz(X23, 4096);  // capacity

        std::string readLoop = a.newLabel("rf_loop");
        std::string haveSpace = a.newLabel("rf_space");
        std::string readPos = a.newLabel("rf_pos");
        std::string readOk = a.newLabel("rf_ok");
        std::string readFail = a.newLabel("rf_fail");
        std::string ret = a.newLabel("rf_ret");

        a.bind(readLoop);
        a.cmp(X22, X23);
        a.bcond(LT, haveSpace);
        a.add(X23, X23, X23);
        a.mov(X0, X21);
        a.mov(X1, X23);
        a.bl("h_rt_realloc");
        a.mov(X21, X0);
        a.bind(haveSpace);
        a.mov(X0, X20);
        a.add(X1, X21, X22);
        a.sub(X2, X23, X22);
        a.movz(X8, 63);  // read
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GT, readPos);
        a.bcond(EQ, readOk);
        a.movImm(X9, static_cast<uint64_t>(-21));  // EISDIR
        a.cmp(X0, X9);
        a.bcond(EQ, readOk);  // a directory reads as Ok(""), like std::ifstream
        a.movImm(X9, static_cast<uint64_t>(-4));
        a.cmp(X0, X9);
        a.bcond(EQ, readLoop);
        a.b(readFail);

        a.bind(readPos);
        a.add(X22, X22, X0);
        a.b(readLoop);

        a.bind(readOk);
        a.mov(X0, X20);
        a.movz(X8, 57);  // close
        a.svc(0);
        a.mov(X0, X21);
        a.mov(X1, X22);
        a.bl("h_rt_io_str_from_buf");
        a.mov(X1, X0);
        a.movz(X0, 0);  // Ok
        a.bl("h_rt_io_make_block");
        a.b(ret);

        a.bind(readFail);
        a.mov(X0, X20);
        a.movz(X8, 57);
        a.svc(0);
        hstr(X0, sReadFail);
        a.mov(X1, X19);
        a.bl("h_rt_io_make_err2");
        a.b(ret);

        a.bind(openFail);
        hstr(X0, sReadOpen);
        a.mov(X1, X19);
        a.bl("h_rt_io_make_err2");

        a.bind(ret);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24});
        a.ret();
    }

    // h_rt_write_file(x0=path String, x1=content String) -> Result<Unit,String>
    {
        a.bind("h_rt_write_file");
        saveRegs(a, {X19, X20, X21, X22, X23, X24});
        a.mov(X19, X0);  // path String
        a.mov(X20, X1);  // content String
        a.bl("h_rt_io_to_cstr");
        a.mov(X21, X0);  // path C string

        a.movImm(X0, static_cast<uint64_t>(-100));  // AT_FDCWD
        a.mov(X1, X21);
        a.movImm(X2, 577);  // O_WRONLY|O_CREAT|O_TRUNC
        a.movImm(X3, 438);  // 0666 (same as std::ofstream/fopen; umask applies)
        a.movz(X8, 56);     // openat
        a.svc(0);
        a.cmpi(X0, 0);
        std::string openFail = a.newLabel("wf_openfail");
        a.bcond(LT, openFail);
        a.mov(X22, X0);  // fd
        a.ldur(X23, X20, -8);  // content length
        a.movz(X24, 0);        // written

        std::string writeLoop = a.newLabel("wf_loop");
        std::string writePos = a.newLabel("wf_pos");
        std::string writeDone = a.newLabel("wf_done");
        std::string writeFail = a.newLabel("wf_fail");
        std::string ret = a.newLabel("wf_ret");

        a.bind(writeLoop);
        a.cmp(X24, X23);
        a.bcond(GE, writeDone);
        a.mov(X0, X22);
        a.add(X1, X20, X24);
        a.sub(X2, X23, X24);
        a.movz(X8, 64);  // write
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GT, writePos);
        a.movImm(X9, static_cast<uint64_t>(-4));
        a.cmp(X0, X9);
        a.bcond(EQ, writeLoop);
        a.b(writeFail);

        a.bind(writePos);
        a.add(X24, X24, X0);
        a.b(writeLoop);

        a.bind(writeDone);
        a.mov(X0, X22);
        a.movz(X8, 57);  // close
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, writeFail);
        a.movz(X0, 0);  // Ok(Unit)
        a.movz(X1, 0);
        a.bl("h_rt_io_make_block");
        a.b(ret);

        a.bind(writeFail);
        a.mov(X0, X22);
        a.movz(X8, 57);
        a.svc(0);
        hstr(X0, sWriteFail);
        a.mov(X1, X19);
        a.bl("h_rt_io_make_err2");
        a.b(ret);

        a.bind(openFail);
        hstr(X0, sWriteOpen);
        a.mov(X1, X19);
        a.bl("h_rt_io_make_err2");

        a.bind(ret);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24});
        a.ret();
    }

    // =======================================================================
    // Public: time
    // =======================================================================

    // h_rt_now_ms() -> x0=CLOCK_REALTIME milliseconds
    {
        a.bind("h_rt_now_ms");
        a.movz(X0, 0);
        a.b("h_rt_io_clock_ms");
    }

    // h_rt_monotonic_ms() -> x0=CLOCK_MONOTONIC milliseconds
    {
        a.bind("h_rt_monotonic_ms");
        a.movz(X0, 1);
        a.b("h_rt_io_clock_ms");
    }

    // h_rt_io_clock_ns(x0=clockid) -> x0=ns since clock epoch (0 on error)
    {
        a.bind("h_rt_io_clock_ns");
        a.subi(SP, SP, 16);
        a.addi(X1, SP, 0);
        a.movz(X8, 113);  // clock_gettime
        a.svc(0);
        a.cmpi(X0, 0);
        std::string err = a.newLabel("ckn_err");
        a.bcond(LT, err);
        a.ldr(X9, SP, 0);   // tv_sec
        a.ldr(X10, SP, 8);  // tv_nsec
        a.movImm(X11, 1000000000ULL);
        a.mul(X9, X9, X11);
        a.add(X0, X9, X10);
        a.addi(SP, SP, 16);
        a.ret();
        a.bind(err);
        a.movz(X0, 0);
        a.addi(SP, SP, 16);
        a.ret();
    }

    // h_rt_clock() -> x0=Float bits
    // Seconds of CLOCK_MONOTONIC elapsed since the first call to h_rt_clock
    // (the first call lazily captures the epoch and returns ~0.0), matching
    // runtime/h_runtime.hpp clock_seconds().  CLOCK_MONOTONIC nanoseconds are
    // converted to double seconds after subtracting the stored start.
    {
        a.bind("h_rt_clock");
        a.stpPre(X29, X30, SP, -16);
        a.movz(X0, 1);  // CLOCK_MONOTONIC
        a.bl("h_rt_io_clock_ns");
        a.movAbs(X9, "h_io_clock_start_ns");
        a.ldr(X10, X9, 0);
        std::string haveStart = a.newLabel("clk_have");
        a.cbnz(X10, haveStart);
        a.str(X0, X9, 0);
        a.mov(X10, X0);
        a.bind(haveStart);
        a.sub(X0, X0, X10);  // elapsed ns (unsigned, non-negative)
        a.scvtf(D0, X0);
        a.movImm(X9, 0x41CDCD6500000000ULL);  // 1e9
        a.fmovDX(D1, X9);
        a.fdiv(D0, D0, D1);
        a.fmovXD(X0, D0);
        a.ldpPost(X29, X30, SP, 16);
        a.ret();
    }

    // h_rt_sleep_ms(x0=ms) -> x0=0 (Unit)
    {
        a.bind("h_rt_sleep_ms");
        a.stpPre(X29, X30, SP, -16);
        a.mov(X9, X0);
        a.cmpi(X9, 0);
        std::string retZero = a.newLabel("sl_zero");
        std::string loop = a.newLabel("sl_loop");
        a.bcond(LE, retZero);

        a.subi(SP, SP, 16);
        a.movz(X10, 1000);
        a.udiv(X11, X9, X10);          // tv_sec = ms / 1000
        a.msub(X12, X11, X10, X9);     // ms % 1000
        a.movImm(X13, 1000000);
        a.mul(X12, X12, X13);          // tv_nsec
        a.str(X11, SP, 0);
        a.str(X12, SP, 8);

        a.bind(loop);
        a.addi(X0, SP, 0);
        a.movz(X1, 0);
        a.movz(X8, 101);  // nanosleep
        a.svc(0);
        a.movImm(X9, static_cast<uint64_t>(-4));  // EINTR
        a.cmp(X0, X9);
        a.bcond(EQ, loop);
        a.addi(SP, SP, 16);
        a.movz(X0, 0);
        a.ldpPost(X29, X30, SP, 16);
        a.ret();

        a.bind(retZero);
        a.movz(X0, 0);
        a.ldpPost(X29, X30, SP, 16);
        a.ret();
    }

    // =======================================================================
    // Public: exec (fork + execvp semantics, capture stdout)
    // =======================================================================

    // Layout of the 96-byte local frame (SP-relative):
    //   0  : pipe2 fds (two u32: read, write)
    //   8  : readFd
    //   16 : writeFd
    //   24 : child pid
    //   32 : wait4 status
    //   40 : cmd C string
    //   48 : argv C array
    //   56 : execve candidates C array
    //   64 : envp
    //   72 : cmd length
    {
        a.bind("h_rt_exec");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.subi(SP, SP, 96);

        a.mov(X19, X0);  // cmd String
        a.mov(X20, X1);  // args Array<String>
        a.ldur(X9, X19, -8);
        a.str(X9, SP, 72);  // cmd length

        // envp
        a.bl("h_rt_io_get_envp");
        a.str(X0, SP, 64);

        // cmd C string
        a.mov(X0, X19);
        a.bl("h_rt_io_to_cstr");
        a.str(X0, SP, 40);

        // argv = [cmd, args..., NULL]
        a.ldr(X22, X20, 0);  // n = args.len
        a.addi(X0, X22, 2);
        a.movz(X9, 8);
        a.mul(X0, X0, X9);
        a.bl("h_rt_alloc");
        a.mov(X23, X0);  // argv
        a.ldr(X9, SP, 40);
        a.str(X9, X23, 0);  // argv[0] = cmd
        a.movz(X24, 0);     // i
        a.addi(X25, X20, 16);
        std::string argvLoop = a.newLabel("ex_argv");
        std::string argvDone = a.newLabel("ex_argvdone");
        a.bind(argvLoop);
        a.cmp(X24, X22);
        a.bcond(GE, argvDone);
        a.ldrReg(X0, X25, X24);  // args[i]
        a.bl("h_rt_io_to_cstr");
        a.addi(X9, X24, 1);
        a.strReg(X0, X23, X9);  // argv[i + 1]
        a.addi(X24, X24, 1);
        a.b(argvLoop);
        a.bind(argvDone);
        a.addi(X9, X22, 1);
        a.strReg(XZR, X23, X9);  // argv[n + 1] = NULL
        a.str(X23, SP, 48);

        // ENOEXEC fallback argv: ["/bin/sh", candidate, args..., NULL].
        // glibc execvp runs /bin/sh with the script path as argv[1] and the
        // caller's args after it; slot 1 is filled in the child per candidate.
        a.addi(X0, X22, 3);
        a.movz(X9, 8);
        a.mul(X0, X0, X9);
        a.bl("h_rt_alloc");
        a.mov(X26, X0);
        hstr(X9, sShell);
        a.str(X9, X26, 0);   // fallback[0] = "/bin/sh" (NUL-terminated)
        a.str(XZR, X26, 8);  // fallback[1] = candidate placeholder
        a.movz(X24, 0);
        std::string fbLoop = a.newLabel("ex_fbloop");
        std::string fbDone = a.newLabel("ex_fbdone");
        a.bind(fbLoop);
        a.cmp(X24, X22);
        a.bcond(GE, fbDone);
        a.addi(X9, X24, 1);
        a.ldrReg(X10, X23, X9);   // argv[i + 1] = args[i] C string
        a.addi(X11, X24, 2);
        a.strReg(X10, X26, X11);  // fallback[i + 2]
        a.addi(X24, X24, 1);
        a.b(fbLoop);
        a.bind(fbDone);
        a.addi(X9, X22, 2);
        a.strReg(XZR, X26, X9);   // fallback[n + 2] = NULL
        a.str(X26, SP, 80);

        // execve candidates (PATH search when cmd has no '/')
        a.ldr(X0, SP, 40);
        a.ldr(X1, SP, 72);
        a.bl("h_rt_io_build_candidates");
        a.str(X0, SP, 56);

        // pipe2(fds, 0)
        a.addi(X0, SP, 0);
        a.movz(X1, 0);
        a.movz(X8, 59);
        a.svc(0);
        a.cmpi(X0, 0);
        std::string pipeFail = a.newLabel("ex_pipefail");
        a.bcond(LT, pipeFail);
        a.ldr(X9, SP, 0);
        a.movImm(X10, 0xFFFFFFFFULL);
        a.and_(X11, X9, X10);  // readFd (low u32)
        a.movz(X12, 32);
        a.lsrv(X13, X9, X12);  // writeFd (high u32)
        a.str(X11, SP, 8);
        a.str(X13, SP, 16);

        // clone(SIGCHLD, 0, 0, 0, 0) -- fork semantics
        a.movz(X0, 17);  // SIGCHLD
        a.movz(X1, 0);
        a.movz(X2, 0);
        a.movz(X3, 0);
        a.movz(X4, 0);
        a.movz(X8, 220);  // clone
        a.svc(0);
        a.cmpi(X0, 0);
        std::string forkFail = a.newLabel("ex_forkfail");
        std::string child = a.newLabel("ex_child");
        a.bcond(LT, forkFail);
        a.cbz(X0, child);

        // ---------------- parent ----------------
        a.str(X0, SP, 24);  // pid
        a.ldr(X0, SP, 16);  // close write end
        a.movz(X8, 57);
        a.svc(0);

        a.movz(X21, 4096);  // capacity
        a.movz(X0, 4096);
        a.bl("h_rt_alloc");
        a.mov(X22, X0);  // output buffer
        a.movz(X23, 0);  // output length
        a.ldr(X24, SP, 8);  // readFd

        std::string pReadLoop = a.newLabel("ex_pread");
        std::string pSpace = a.newLabel("ex_pspace");
        std::string pReadPos = a.newLabel("ex_ppos");
        std::string pReadDone = a.newLabel("ex_pdone");
        a.bind(pReadLoop);
        a.cmp(X23, X21);
        a.bcond(LT, pSpace);
        a.add(X21, X21, X21);
        a.mov(X0, X22);
        a.mov(X1, X21);
        a.bl("h_rt_realloc");
        a.mov(X22, X0);
        a.bind(pSpace);
        a.mov(X0, X24);
        a.add(X1, X22, X23);
        a.sub(X2, X21, X23);
        a.movz(X8, 63);  // read
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GT, pReadPos);
        a.bcond(EQ, pReadDone);
        a.movImm(X9, static_cast<uint64_t>(-4));
        a.cmp(X0, X9);
        a.bcond(EQ, pReadLoop);
        a.b(pReadDone);
        a.bind(pReadPos);
        a.add(X23, X23, X0);
        a.b(pReadLoop);
        a.bind(pReadDone);
        a.mov(X0, X24);
        a.movz(X8, 57);  // close read end
        a.svc(0);

        // wait4(pid, &status, 0, NULL)
        a.ldr(X25, SP, 24);
        a.str(XZR, SP, 32);
        std::string waitLoop = a.newLabel("ex_wait");
        std::string waitDone = a.newLabel("ex_waitdone");
        a.bind(waitLoop);
        a.mov(X0, X25);
        a.addi(X1, SP, 32);
        a.movz(X2, 0);
        a.movz(X3, 0);
        a.movz(X8, 260);  // wait4
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GE, waitDone);
        a.movImm(X9, static_cast<uint64_t>(-4));
        a.cmp(X0, X9);
        a.bcond(EQ, waitLoop);
        // Any other wait4 failure: the C++ reference leaves status == 0
        // (WIFEXITED(0) is true, exit code 0) and returns Ok(output); match it.
        std::string epilogue = a.newLabel("ex_ret");
        a.b(waitDone);

        a.bind(waitDone);
        a.ldr(X9, SP, 32);
        a.movImm(X10, 0x7f);
        a.and_(X11, X9, X10);  // low 7 bits of status
        std::string signaled = a.newLabel("ex_sig");
        a.cbnz(X11, signaled);
        // WIFEXITED: exit code = (status >> 8) & 0xff
        a.movz(X12, 8);
        a.lsrv(X13, X9, X12);
        a.movImm(X10, 0xff);
        a.and_(X13, X13, X10);
        std::string exitNonzero = a.newLabel("ex_exitnz");
        a.cbnz(X13, exitNonzero);
        // exit 0 -> Ok(output)
        a.mov(X0, X22);
        a.mov(X1, X23);
        a.bl("h_rt_io_str_from_buf");
        a.mov(X1, X0);
        a.movz(X0, 0);  // Ok
        a.bl("h_rt_io_make_block");
        a.b(epilogue);

        a.bind(exitNonzero);
        hstr(X0, sExitPrefix);
        a.mov(X1, X13);
        a.bl("h_rt_io_err_num");
        a.b(epilogue);

        a.bind(signaled);
        a.cmpi(X11, 0x7f);
        std::string sigMsg = a.newLabel("ex_sigmsg");
        a.bcond(NE, sigMsg);
        hstr(X0, sCmdFailed);
        a.bl("h_rt_io_make_err1");
        a.b(epilogue);
        a.bind(sigMsg);
        hstr(X0, sSigPrefix);
        a.mov(X1, X11);
        a.bl("h_rt_io_err_num");
        a.b(epilogue);

        // pipe2 / clone failures: "pipe: <strerror>" / "fork: <strerror>"
        // (same texts as runtime/h_runtime.hpp exec_capture).
        a.bind(pipeFail);
        a.neg(X0, X0);
        a.bl("h_rt_io_errno_str");
        a.mov(X1, X0);
        hstr(X0, sPipeErr);
        a.bl("h_rt_str_concat");
        a.mov(X1, X0);
        a.movz(X0, 1);
        a.bl("h_rt_io_make_block");
        a.b(epilogue);

        a.bind(forkFail);
        a.mov(X25, X0);  // save negative errno across close calls
        a.ldr(X0, SP, 8);
        a.movz(X8, 57);
        a.svc(0);
        a.ldr(X0, SP, 16);
        a.movz(X8, 57);
        a.svc(0);
        a.neg(X0, X25);
        a.bl("h_rt_io_errno_str");
        a.mov(X1, X0);
        hstr(X0, sForkErr);
        a.bl("h_rt_str_concat");
        a.mov(X1, X0);
        a.movz(X0, 1);
        a.bl("h_rt_io_make_block");
        a.b(epilogue);

        // ---------------- child ----------------
        // Child sees the same stack frame copy; it never returns to the parent
        // epilogue.  Redirect stdout to the pipe, then try each candidate with
        // execve; if all fail, exit_group(127).
        a.bind(child);
        a.ldr(X19, SP, 16);  // writeFd
        a.ldr(X20, SP, 8);   // readFd
        a.cmpi(X19, 1);
        std::string childNoDup = a.newLabel("ex_child_nodup");
        a.bcond(EQ, childNoDup);
        a.mov(X0, X19);
        a.movz(X1, 1);
        a.movz(X2, 0);
        a.movz(X8, 24);  // dup3(writeFd, 1, 0)
        a.svc(0);
        std::string childFail = a.newLabel("ex_child_fail");
        a.cmpi(X0, 0);
        a.bcond(LT, childFail);
        a.mov(X0, X19);
        a.movz(X8, 57);  // close writeFd
        a.svc(0);
        a.bind(childNoDup);
        a.cmpi(X20, 1);
        std::string childNoClose = a.newLabel("ex_child_noclose");
        a.bcond(EQ, childNoClose);
        a.mov(X0, X20);
        a.movz(X8, 57);  // close readFd
        a.svc(0);
        a.bind(childNoClose);
        a.ldr(X19, SP, 56);  // candidates
        a.ldr(X20, SP, 48);  // argv
        a.ldr(X21, SP, 64);  // envp
        a.ldr(X22, SP, 80);  // ENOEXEC fallback argv
        std::string execLoop = a.newLabel("ex_cexec");
        std::string execNext = a.newLabel("ex_cnext");
        std::string execShell = a.newLabel("ex_cshell");
        a.bind(execLoop);
        a.ldr(X0, X19, 0);
        a.cbz(X0, childFail);
        a.mov(X1, X20);
        a.mov(X2, X21);
        a.movz(X8, 221);  // execve
        a.svc(0);
        a.movImm(X9, static_cast<uint64_t>(-8));  // -ENOEXEC
        a.cmp(X0, X9);
        a.bcond(NE, execNext);
        // execvp shell fallback: /bin/sh <candidate> <args...>
        a.ldr(X9, X19, 0);
        a.str(X9, X22, 8);
        a.ldr(X0, X22, 0);
        a.mov(X1, X22);
        a.mov(X2, X21);
        a.movz(X8, 221);
        a.svc(0);
        a.bind(execNext);
        a.addi(X19, X19, 8);
        a.b(execLoop);
        a.bind(childFail);
        a.movz(X0, 127);
        a.movz(X8, 94);  // exit_group
        a.svc(0);
        a.b(childFail);

        a.bind(epilogue);
        a.addi(SP, SP, 96);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }
}
