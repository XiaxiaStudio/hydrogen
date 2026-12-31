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

// Host filesystem/process builtins; defined at the end of this file.
static void emitNativeHostRuntime(a64::Asm& a);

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
            {12, &sErrNomem},  {13, &sErrAcces}, {14, &sErrFault}, {16, &sErrBusy},
            {17, &sErrExist},  {20, &sErrNotdir}, {21, &sErrIsdir}, {22, &sErrInval},
            {23, &sErrNfile},  {24, &sErrMfile},  {28, &sErrNospc}, {30, &sErrRofs},
            {34, &sErrRange},  {36, &sErrNametoolong}, {38, &sErrNosys},
            {39, &sErrNotempty}, {40, &sErrLoop},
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

    emitNativeHostRuntime(a);
}

// ---------------------------------------------------------------------------
// Host filesystem / process / stdin builtins (aarch64-linux)
//
// Public labels (all follow the H AArch64 ABI described in native_rt_io.hpp):
//   h_rt_read_dir(x0=path String) -> Result<Array<String>,String>
//   h_rt_is_file(x0=path) -> Bool (0/1), h_rt_is_dir(x0=path) -> Bool (0/1)
//   h_rt_create_dir_all(x0=path) -> Result<Unit,String>
//   h_rt_remove_dir_all(x0=path) -> Result<Unit,String>
//   h_rt_cwd() -> String
//   h_rt_canonical_path(x0=path) -> Result<String,String>
//   h_rt_self_exe_path() -> String
//   h_rt_read_stdin(x0=max Int) -> String
//   h_rt_run_inherit(x0=cmd,x1=args) -> Result<Int,String>
//   h_rt_capture_process(x0=cmd,x1=args,x2=cwd,x3=stdin,x4=timeoutMs)
//       -> Result<ProcessOutput,String>
//   h_rt_chmod(x0=path,x1=mode) -> Result<Unit,String>
//   h_rt_temp_dir() -> String, h_rt_process_id() -> Int
//   h_rt_remove_file(x0=path) -> Result<Unit,String>
//   h_rt_create_dir(x0=path) -> Result<Unit,String>
//
// See docs/SPEC.md §Host OS builtins for the exact observable semantics.
// ---------------------------------------------------------------------------
static void emitNativeHostRuntime(a64::Asm& a) {
    using namespace a64;
    auto hstr = [&](int reg, const std::string& header) {
        a.movAbs(reg, header);
        a.addi(reg, reg, 8);
    };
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

    // h_rt_io_make_errno1(x0=prefix String, x1=positive errno) ->
    //     Result Err(prefix + strerror(errno))
    {
        a.bind("h_rt_io_make_errno1");
        saveRegs(a, {X19, X20});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X0, X20);
        a.bl("h_rt_io_errno_str");
        a.mov(X1, X0);
        a.mov(X0, X19);
        a.bl("h_rt_str_concat");
        a.mov(X1, X0);
        a.movz(X0, 1);
        a.bl("h_rt_io_make_block");
        restoreRegs(a, {X19, X20});
        a.ret();
    }

    // h_rt_io_err_errno(x0=prefix String, x1=arg String, x2=positive errno) ->
    //     Result Err(prefix + arg + ": " + strerror(errno))
    {
        a.bind("h_rt_io_err_errno");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X21, X2);
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.bl("h_rt_str_concat");
        a.mov(X22, X0);
        a.mov(X0, X22);
        hstr(X1, sColonSpace);
        a.bl("h_rt_str_concat");
        a.mov(X22, X0);
        a.mov(X0, X21);
        a.bl("h_rt_io_errno_str");
        a.mov(X1, X0);
        a.mov(X0, X22);
        a.bl("h_rt_str_concat");
        a.mov(X22, X0);
        a.mov(X1, X22);
        a.movz(X0, 1);
        a.bl("h_rt_io_make_block");
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_io_strcmp(x0=a, x1=b) -> -1 / 0 / 1 (unsigned bytewise, shorter
    // prefix sorts first)
    {
        a.bind("h_rt_io_strcmp");
        a.ldur(X9, X0, -8);
        a.ldur(X10, X1, -8);
        a.cmp(X9, X10);
        a.csel(X11, X9, X10, LS);  // min(la, lb)
        a.movz(X12, 0);
        std::string loop = newLbl("hsc_loop");
        std::string tail = newLbl("hsc_tail");
        std::string less = newLbl("hsc_less");
        std::string greater = newLbl("hsc_greater");
        a.bind(loop);
        a.cmp(X12, X11);
        a.bcond(GE, tail);
        a.add(X13, X0, X12);
        a.ldrb(X14, X13, 0);
        a.add(X15, X1, X12);
        a.ldrb(X16, X15, 0);
        a.cmp(X14, X16);
        a.bcond(LT, less);
        a.bcond(GT, greater);
        a.addi(X12, X12, 1);
        a.b(loop);
        a.bind(tail);
        a.cmp(X9, X10);
        a.bcond(LT, less);
        a.bcond(GT, greater);
        a.movz(X0, 0);
        a.ret();
        a.bind(less);
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.ret();
        a.bind(greater);
        a.movz(X0, 1);
        a.ret();
    }

    // h_rt_io_sort_strings(x0=Array<String>): in-place shell sort, ascending
    // bytewise order.
    {
        a.bind("h_rt_io_sort_strings");
        saveRegs(a, {X19, X20, X21, X22, X23, X24});
        a.mov(X19, X0);
        a.ldr(X20, X19, 0);  // len
        a.movz(X10, 2);
        a.udiv(X21, X20, X10);  // gap = len / 2
        std::string gapLoop = newLbl("hss_gap");
        std::string gapDone = newLbl("hss_gapdone");
        std::string outer = newLbl("hss_outer");
        std::string outerDone = newLbl("hss_outerdone");
        std::string inner = newLbl("hss_inner");
        std::string innerDone = newLbl("hss_innerdone");
        a.bind(gapLoop);
        a.cbz(X21, gapDone);
        a.mov(X22, X21);  // i = gap
        a.bind(outer);
        a.cmp(X22, X20);
        a.bcond(GE, outerDone);
        a.addi(X9, X19, 16);
        a.ldrReg(X23, X9, X22);  // key = arr[i]
        a.mov(X24, X22);         // j = i
        a.bind(inner);
        a.cmp(X24, X21);
        a.bcond(LT, innerDone);
        a.sub(X10, X24, X21);  // j - gap
        a.addi(X9, X19, 16);
        a.ldrReg(X0, X9, X10);
        a.mov(X1, X23);
        a.bl("h_rt_io_strcmp");
        a.cmpi(X0, 0);
        a.bcond(LE, innerDone);
        a.sub(X10, X24, X21);
        a.addi(X9, X19, 16);
        a.ldrReg(X11, X9, X10);
        a.strReg(X11, X9, X24);
        a.mov(X24, X10);
        a.b(inner);
        a.bind(innerDone);
        a.addi(X9, X19, 16);
        a.strReg(X23, X9, X24);
        a.addi(X22, X22, 1);
        a.b(outer);
        a.bind(outerDone);
        a.movz(X10, 2);
        a.udiv(X21, X21, X10);
        a.b(gapLoop);
        a.bind(gapDone);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24});
        a.ret();
    }

    // h_rt_io_join_path(x0=dir String, x1=name String) -> String
    // dir + "/" + name, unless dir already ends in '/' or is empty.
    {
        a.bind("h_rt_io_join_path");
        saveRegs(a, {X19, X20});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.ldur(X9, X19, -8);
        std::string direct = newLbl("hjp_direct");
        std::string done = newLbl("hjp_done");
        a.cbz(X9, direct);
        a.add(X10, X19, X9);
        a.subi(X10, X10, 1);
        a.ldrb(X11, X10, 0);
        a.cmpi(X11, 47);
        a.bcond(EQ, direct);
        a.mov(X0, X19);
        hstr(X1, sSlash);
        a.bl("h_rt_str_concat");
        a.mov(X1, X20);
        a.bl("h_rt_str_concat");
        a.b(done);
        a.bind(direct);
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.bl("h_rt_str_concat");
        a.bind(done);
        restoreRegs(a, {X19, X20});
        a.ret();
    }

    // h_rt_io_build_argv(x0=cmd C string, x1=args Array<String>) ->
    //     x0 = NULL-terminated char* argv array [cmd, args..., NULL]
    {
        a.bind("h_rt_io_build_argv");
        saveRegs(a, {X19, X20, X21, X22, X23});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.ldr(X21, X20, 0);  // n
        a.addi(X0, X21, 2);
        a.movz(X9, 8);
        a.mul(X0, X0, X9);
        a.bl("h_rt_alloc");
        a.mov(X22, X0);
        a.str(X19, X22, 0);
        a.movz(X23, 0);
        std::string loop = newLbl("hba_loop");
        std::string done = newLbl("hba_done");
        a.bind(loop);
        a.cmp(X23, X21);
        a.bcond(GE, done);
        a.addi(X9, X20, 16);
        a.ldrReg(X0, X9, X23);
        a.bl("h_rt_io_to_cstr");
        a.addi(X9, X23, 1);
        a.strReg(X0, X22, X9);
        a.addi(X23, X23, 1);
        a.b(loop);
        a.bind(done);
        a.addi(X9, X21, 1);
        a.strReg(XZR, X22, X9);
        a.mov(X0, X22);
        restoreRegs(a, {X19, X20, X21, X22, X23});
        a.ret();
    }

    // h_rt_io_build_shell_argv(x0=argv, x1=argc) -> fallback = ["/bin/sh",
    // candidate placeholder, args..., NULL] (argv[0] is the command; argv[1..]
    // are the arguments).
    {
        a.bind("h_rt_io_build_shell_argv");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.addi(X0, X20, 3);
        a.movz(X9, 8);
        a.mul(X0, X0, X9);
        a.bl("h_rt_alloc");
        a.mov(X21, X0);
        hstr(X9, sShell);
        a.str(X9, X21, 0);
        a.str(XZR, X21, 8);
        a.movz(X22, 0);
        std::string loop = newLbl("hbs_loop");
        std::string done = newLbl("hbs_done");
        a.bind(loop);
        a.cmp(X22, X20);
        a.bcond(GE, done);
        a.addi(X9, X22, 1);
        a.ldrReg(X10, X19, X9);
        a.addi(X9, X22, 2);
        a.strReg(X10, X21, X9);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(done);
        a.addi(X9, X20, 2);
        a.strReg(XZR, X21, X9);
        a.mov(X0, X21);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_io_is_type(x0=path String, x1=wanted S_IFMT bits) -> Bool
    // newfstatat(AT_FDCWD, path, &st, 0): follows symlinks.
    {
        a.bind("h_rt_io_is_type");
        saveRegs(a, {X19, X20, X21});
        a.subi(SP, SP, 160);
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.bl("h_rt_io_to_cstr");
        a.mov(X21, X0);
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X21);
        a.addi(X2, SP, 0);
        a.movz(X3, 0);
        a.movz(X8, 79);  // newfstatat
        a.svc(0);
        std::string fail = newLbl("hit_fail");
        std::string done = newLbl("hit_done");
        a.cmpi(X0, 0);
        a.bcond(LT, fail);
        a.ldrW(X9, SP, 16);  // st_mode (aarch64 struct stat offset 16)
        a.movz(X10, 0xF000);
        a.and_(X9, X9, X10);
        a.cmp(X9, X20);
        a.cset(X0, EQ);
        a.b(done);
        a.bind(fail);
        a.movz(X0, 0);
        a.bind(done);
        a.addi(SP, SP, 160);
        restoreRegs(a, {X19, X20, X21});
        a.ret();
    }

    // =======================================================================
    // Public: directory listing and predicates
    // =======================================================================

    // h_rt_is_file(x0=path String) -> Bool
    {
        a.bind("h_rt_is_file");
        a.movz(X1, 0x8000);  // S_IFREG
        a.b("h_rt_io_is_type");
    }

    // h_rt_is_dir(x0=path String) -> Bool
    {
        a.bind("h_rt_is_dir");
        a.movz(X1, 0x4000);  // S_IFDIR
        a.b("h_rt_io_is_type");
    }

    // h_rt_read_dir(x0=path String) -> Result<Array<String>,String>
    {
        a.bind("h_rt_read_dir");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27});
        a.subi(SP, SP, 32);
        a.mov(X19, X0);
        a.bl("h_rt_io_to_cstr");
        a.mov(X20, X0);
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X20);
        a.movImm(X2, 0x84000);  // O_RDONLY|O_DIRECTORY|O_CLOEXEC (aarch64: O_DIRECTORY=0x4000)
        a.movz(X3, 0);
        a.movz(X8, 56);  // openat
        a.svc(0);
        std::string openFail = newLbl("rd_openfail");
        std::string mainLoop = newLbl("rd_loop");
        std::string getdentFail = newLbl("rd_getfail");
        std::string parseLoop = newLbl("rd_parse");
        std::string skipEntry = newLbl("rd_skip");
        std::string nextEntry = newLbl("rd_next");
        std::string done = newLbl("rd_done");
        std::string epilogue = newLbl("rd_ret");
        a.cmpi(X0, 0);
        a.bcond(LT, openFail);
        a.mov(X21, X0);
        a.movz(X0, 16);
        a.bl("h_rt_arr_new");
        a.mov(X22, X0);
        a.movImm(X0, 16384);
        a.bl("h_rt_alloc");
        a.mov(X23, X0);
        a.bind(mainLoop);
        a.mov(X0, X21);
        a.mov(X1, X23);
        a.movImm(X2, 16384);
        a.movz(X8, 61);  // getdents64
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, getdentFail);
        a.cbz(X0, done);
        a.mov(X24, X0);  // n bytes
        a.movz(X25, 0);  // pos
        a.bind(parseLoop);
        a.cmp(X25, X24);
        a.bcond(GE, mainLoop);
        a.add(X26, X23, X25);  // struct linux_dirent64*
        a.ldrh(X27, X26, 16);  // d_reclen
        a.addi(X9, X26, 19);   // d_name
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 46);  // '.'
        a.bcond(NE, nextEntry);
        a.ldrb(X10, X9, 1);
        a.cbz(X10, skipEntry);  // "."
        a.cmpi(X10, 46);
        a.bcond(NE, nextEntry);
        a.ldrb(X10, X9, 2);
        a.cbz(X10, skipEntry);  // ".."
        a.b(nextEntry);
        a.bind(skipEntry);
        a.add(X25, X25, X27);
        a.b(parseLoop);
        a.bind(nextEntry);
        a.mov(X0, X9);
        a.bl("h_rt_cstr_to_str");
        a.mov(X1, X0);
        a.mov(X0, X22);
        a.bl("h_rt_arr_push");
        a.mov(X22, X0);
        a.add(X25, X25, X27);
        a.b(parseLoop);
        a.bind(getdentFail);
        a.neg(X24, X0);
        a.movImm(X9, 4);  // EINTR
        a.cmp(X24, X9);
        a.bcond(EQ, mainLoop);
        a.mov(X0, X21);
        a.movz(X8, 57);
        a.svc(0);
        hstr(X0, sReadDirFail);
        a.mov(X1, X19);
        a.mov(X2, X24);
        a.bl("h_rt_io_err_errno");
        a.b(epilogue);
        a.bind(done);
        a.mov(X0, X21);
        a.movz(X8, 57);
        a.svc(0);
        a.mov(X0, X22);
        a.bl("h_rt_io_sort_strings");
        a.mov(X1, X22);
        a.movz(X0, 0);
        a.bl("h_rt_io_make_block");
        a.b(epilogue);
        a.bind(openFail);
        a.neg(X24, X0);
        hstr(X0, sCannotOpenDir);
        a.mov(X1, X19);
        a.mov(X2, X24);
        a.bl("h_rt_io_err_errno");
        a.bind(epilogue);
        a.addi(SP, SP, 32);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27});
        a.ret();
    }

    // =======================================================================
    // Public: directory mutation
    // =======================================================================

    // h_rt_create_dir_all(x0=path String) -> Result<Unit,String>
    {
        a.bind("h_rt_create_dir_all");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27});
        a.subi(SP, SP, 160);
        a.mov(X19, X0);
        a.ldur(X9, X19, -8);
        std::string emptyFail = newLbl("cda_empty");
        std::string loop = newLbl("cda_loop");
        std::string isSlash = newLbl("cda_slash");
        std::string next = newLbl("cda_next");
        std::string process = newLbl("cda_proc");
        std::string done = newLbl("cda_done");
        std::string fail = newLbl("cda_fail");
        std::string statFail = newLbl("cda_statfail");
        std::string epilogue = newLbl("cda_ret");
        a.cbz(X9, emptyFail);
        a.bl("h_rt_io_to_cstr");
        a.mov(X20, X0);
        a.ldur(X21, X19, -8);  // len
        a.movz(X22, 0);        // i
        a.bind(loop);
        a.cmp(X22, X21);
        a.bcond(GE, done);
        a.add(X9, X19, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 47);  // '/'
        a.bcond(EQ, isSlash);
        a.addi(X11, X22, 1);
        a.cmp(X11, X21);
        a.bcond(NE, next);
        a.mov(X23, X21);  // final component
        a.b(process);
        a.bind(isSlash);
        a.mov(X23, X22);
        a.bind(process);
        a.cbz(X23, next);
        a.add(X9, X20, X23);
        a.ldrb(X24, X9, 0);
        a.strb(XZR, X9, 0);
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X20);
        a.movz(X2, 511);  // 0777
        a.movz(X8, 34);   // mkdirat
        a.svc(0);
        std::string mkOk = newLbl("cda_mkok");
        std::string mkDone = newLbl("cda_mkdone");
        a.cmpi(X0, 0);
        a.bcond(GE, mkOk);
        a.neg(X25, X0);
        a.movImm(X9, 17);  // EEXIST
        a.cmp(X25, X9);
        a.bcond(NE, mkDone);
        // Existing path: accept only if it is a directory (follow symlinks).
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X20);
        a.addi(X2, SP, 0);
        a.movz(X3, 0);
        a.movz(X8, 79);  // newfstatat
        a.svc(0);
        a.add(X9, X20, X23);
        a.strb(X24, X9, 0);
        a.cmpi(X0, 0);
        a.bcond(LT, statFail);
        a.ldrW(X9, SP, 16);
        a.movz(X10, 0xF000);
        a.and_(X9, X9, X10);
        a.movz(X11, 0x4000);
        a.cmp(X9, X11);
        a.bcond(EQ, next);
        a.movz(X25, 17);
        a.b(fail);
        a.bind(mkOk);
        a.add(X9, X20, X23);
        a.strb(X24, X9, 0);
        a.b(next);
        a.bind(mkDone);
        a.add(X9, X20, X23);
        a.strb(X24, X9, 0);
        a.b(fail);
        a.bind(statFail);
        a.neg(X25, X0);
        a.b(fail);
        a.bind(next);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(done);
        a.movz(X0, 0);
        a.movz(X1, 0);
        a.bl("h_rt_io_make_block");
        a.b(epilogue);
        a.bind(emptyFail);
        a.movz(X25, 2);  // ENOENT
        a.bind(fail);
        hstr(X0, sCreateDirFail);
        a.mov(X1, X19);
        a.mov(X2, X25);
        a.bl("h_rt_io_err_errno");
        a.bind(epilogue);
        a.addi(SP, SP, 160);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27});
        a.ret();
    }

    // h_rt_remove_dir_all(x0=path String) -> Result<Unit,String>
    // Nonexistent paths (including "") return Ok(Unit). Symlinks are removed
    // themselves (never followed). A non-directory path is unlinked.
    {
        a.bind("h_rt_remove_dir_all");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27});
        a.subi(SP, SP, 32);
        a.mov(X19, X0);
        {
            // Strip trailing '/' characters (except for the root itself) so
            // a symlink path like "link/" is not resolved through the trailing
            // slash and the symlink itself is unlinked (never followed).
            std::string trimLoop = newLbl("rda_trim");
            std::string trimDone = newLbl("rda_trimdone");
            std::string trimUse = newLbl("rda_trimuse");
            a.ldur(X9, X19, -8);
            a.cmpi(X9, 1);
            a.bcond(LE, trimUse);
            a.mov(X20, X9);
            a.bind(trimLoop);
            a.cmpi(X20, 1);
            a.bcond(LE, trimDone);
            a.add(X9, X19, X20);
            a.subi(X9, X9, 1);
            a.ldrb(X10, X9, 0);
            a.cmpi(X10, 47);
            a.bcond(NE, trimDone);
            a.subi(X20, X20, 1);
            a.b(trimLoop);
            a.bind(trimDone);
            a.ldur(X9, X19, -8);
            a.cmp(X20, X9);
            a.bcond(EQ, trimUse);
            a.mov(X0, X19);
            a.mov(X1, X20);
            a.bl("h_rt_io_str_from_buf");
            a.mov(X19, X0);
            a.bind(trimUse);
        }
        a.ldur(X9, X19, -8);
        std::string okLabel = newLbl("rda_ok");
        std::string openFail = newLbl("rda_openfail");
        std::string unlinkFile = newLbl("rda_unlinkfile");
        std::string failRemove = newLbl("rda_fail");
        std::string retResult = newLbl("rda_retres");
        std::string epilogue = newLbl("rda_ret");
        std::string loop = newLbl("rda_loop");
        std::string afterLoop = newLbl("rda_after");
        std::string recursive = newLbl("rda_rec");
        a.cbz(X9, okLabel);
        a.bl("h_rt_io_to_cstr");
        a.mov(X20, X0);
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X20);
        a.movImm(X2, 0x8C000);  // O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW (aarch64)
        a.movz(X3, 0);
        a.movz(X8, 56);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, openFail);
        a.mov(X0, X0);
        a.movz(X8, 57);
        a.svc(0);  // close the probe fd; read_dir reopens
        a.mov(X0, X19);
        a.bl("h_rt_read_dir");
        a.ldr(X9, X0, 0);
        a.cbnz(X9, retResult);
        a.ldr(X22, X0, 8);  // array
        a.ldr(X23, X22, 0);  // len
        a.movz(X24, 0);      // i
        a.bind(loop);
        a.cmp(X24, X23);
        a.bcond(GE, afterLoop);
        a.addi(X9, X22, 16);
        a.ldrReg(X25, X9, X24);  // entry name
        a.mov(X0, X19);
        a.mov(X1, X25);
        a.bl("h_rt_io_join_path");
        a.bind(recursive);
        a.bl("h_rt_remove_dir_all");
        a.ldr(X9, X0, 0);
        a.cbnz(X9, retResult);
        a.addi(X24, X24, 1);
        a.b(loop);
        a.bind(afterLoop);
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X20);
        a.movImm(X2, 0x200);  // AT_REMOVEDIR
        a.movz(X8, 35);       // unlinkat
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GE, okLabel);
        a.neg(X25, X0);
        a.movImm(X9, 2);
        a.cmp(X25, X9);
        a.bcond(EQ, okLabel);
        a.b(failRemove);
        a.bind(openFail);
        a.neg(X25, X0);
        a.movImm(X9, 2);  // ENOENT -> Ok
        a.cmp(X25, X9);
        a.bcond(EQ, okLabel);
        a.movImm(X9, 20);  // ENOTDIR -> regular file / symlink
        a.cmp(X25, X9);
        a.bcond(EQ, unlinkFile);
        a.movImm(X9, 40);  // ELOOP -> symlink with O_NOFOLLOW|O_DIRECTORY
        a.cmp(X25, X9);
        a.bcond(EQ, unlinkFile);
        a.b(failRemove);
        a.bind(unlinkFile);
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X20);
        a.movz(X2, 0);
        a.movz(X8, 35);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GE, okLabel);
        a.neg(X25, X0);
        a.movImm(X9, 2);
        a.cmp(X25, X9);
        a.bcond(EQ, okLabel);
        a.bind(failRemove);
        hstr(X0, sRemoveFail);
        a.mov(X1, X19);
        a.mov(X2, X25);
        a.bl("h_rt_io_err_errno");
        a.b(epilogue);
        a.bind(okLabel);
        a.movz(X0, 0);
        a.movz(X1, 0);
        a.bl("h_rt_io_make_block");
        a.b(epilogue);
        a.bind(retResult);
        a.bind(epilogue);
        a.addi(SP, SP, 32);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27});
        a.ret();
    }

    // h_rt_remove_file(x0=path String) -> Result<Unit,String>
    {
        a.bind("h_rt_remove_file");
        saveRegs(a, {X19, X20});
        a.mov(X19, X0);
        a.bl("h_rt_io_to_cstr");
        a.mov(X20, X0);
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X20);
        a.movz(X2, 0);
        a.movz(X8, 35);  // unlinkat
        a.svc(0);
        std::string ok = newLbl("rmf_ok");
        std::string done = newLbl("rmf_done");
        a.cmpi(X0, 0);
        a.bcond(GE, ok);
        a.neg(X20, X0);
        hstr(X0, sRemoveFileFail);
        a.mov(X1, X19);
        a.mov(X2, X20);
        a.bl("h_rt_io_err_errno");
        a.b(done);
        a.bind(ok);
        a.movz(X0, 0);
        a.movz(X1, 0);
        a.bl("h_rt_io_make_block");
        a.bind(done);
        restoreRegs(a, {X19, X20});
        a.ret();
    }

    // h_rt_create_dir(x0=path String) -> Result<Unit,String>
    {
        a.bind("h_rt_create_dir");
        saveRegs(a, {X19, X20});
        a.mov(X19, X0);
        a.bl("h_rt_io_to_cstr");
        a.mov(X20, X0);
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X20);
        a.movz(X2, 511);
        a.movz(X8, 34);  // mkdirat
        a.svc(0);
        std::string ok = newLbl("mkd_ok");
        std::string done = newLbl("mkd_done");
        a.cmpi(X0, 0);
        a.bcond(GE, ok);
        a.neg(X20, X0);
        hstr(X0, sCreateDirFail);
        a.mov(X1, X19);
        a.mov(X2, X20);
        a.bl("h_rt_io_err_errno");
        a.b(done);
        a.bind(ok);
        a.movz(X0, 0);
        a.movz(X1, 0);
        a.bl("h_rt_io_make_block");
        a.bind(done);
        restoreRegs(a, {X19, X20});
        a.ret();
    }

    // h_rt_chmod(x0=path String, x1=mode Int) -> Result<Unit,String>
    {
        a.bind("h_rt_chmod");
        saveRegs(a, {X19, X20, X21});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.bl("h_rt_io_to_cstr");
        a.mov(X21, X0);
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X21);
        a.mov(X2, X20);
        a.movz(X3, 0);
        a.movz(X8, 53);  // fchmodat
        a.svc(0);
        std::string ok = newLbl("chm_ok");
        std::string done = newLbl("chm_done");
        a.cmpi(X0, 0);
        a.bcond(GE, ok);
        a.neg(X20, X0);
        hstr(X0, sChmodFail);
        a.mov(X1, X19);
        a.mov(X2, X20);
        a.bl("h_rt_io_err_errno");
        a.b(done);
        a.bind(ok);
        a.movz(X0, 0);
        a.movz(X1, 0);
        a.bl("h_rt_io_make_block");
        a.bind(done);
        restoreRegs(a, {X19, X20, X21});
        a.ret();
    }

    // =======================================================================
    // Public: working directory, canonical paths, executable, misc
    // =======================================================================

    // h_rt_cwd() -> String (empty string if getcwd fails)
    {
        a.bind("h_rt_cwd");
        saveRegs(a, {X19, X20, X21, X22});
        a.movz(X0, 4096);
        a.bl("h_rt_alloc");
        a.mov(X19, X0);  // buffer
        a.movz(X21, 4096);
        std::string loop = newLbl("cwd_loop");
        std::string success = newLbl("cwd_ok");
        std::string fail = newLbl("cwd_fail");
        std::string scan = newLbl("cwd_scan");
        std::string done = newLbl("cwd_done");
        a.bind(loop);
        a.mov(X0, X19);
        a.mov(X1, X21);
        a.movz(X8, 17);  // getcwd
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GE, success);
        a.neg(X22, X0);
        a.movImm(X9, 34);  // ERANGE
        a.cmp(X22, X9);
        a.bcond(NE, fail);
        a.movImm(X9, 0x100000);
        a.cmp(X21, X9);
        a.bcond(CS, fail);
        a.add(X21, X21, X21);
        a.mov(X0, X19);
        a.mov(X1, X21);
        a.bl("h_rt_realloc");
        a.mov(X19, X0);
        a.b(loop);
        a.bind(success);
        a.movz(X20, 0);
        a.bind(scan);
        a.add(X9, X19, X20);
        a.ldrb(X10, X9, 0);
        a.cbz(X10, done);
        a.addi(X20, X20, 1);
        a.b(scan);
        a.bind(done);
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.bl("h_rt_io_str_from_buf");
        a.b(fail);  // fallthrough to epilogue is via fail label (x0 set)
        a.bind(fail);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_canonical_path(x0=path String) -> Result<String,String>
    // Resolves symlinks / "." / ".." by opening the path with O_PATH and
    // reading /proc/self/fd/<fd>. Path must exist; requires /proc.
    {
        a.bind("h_rt_canonical_path");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27});
        a.mov(X19, X0);
        a.bl("h_rt_io_to_cstr");
        a.mov(X20, X0);
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X20);
        a.movImm(X2, 0x280000);  // O_PATH|O_CLOEXEC
        a.movz(X3, 0);
        a.movz(X8, 56);
        a.svc(0);
        std::string openFail = newLbl("can_openfail");
        std::string readFail = newLbl("can_readfail");
        std::string tooLong = newLbl("can_toolong");
        std::string loop = newLbl("can_loop");
        std::string gotLen = newLbl("can_gotlen");
        std::string fail = newLbl("can_fail");
        std::string done = newLbl("can_done");
        std::string epilogue = newLbl("can_ret");
        a.cmpi(X0, 0);
        a.bcond(LT, openFail);
        a.mov(X21, X0);  // fd
        hstr(X22, sProcFd);
        a.mov(X0, X21);
        a.bl("h_rt_i64_to_str");
        a.mov(X1, X0);
        a.mov(X0, X22);
        a.bl("h_rt_str_concat");
        a.mov(X0, X0);
        a.bl("h_rt_io_to_cstr");
        a.mov(X23, X0);  // link cstr
        a.movImm(X24, 4096);  // cap
        a.mov(X0, X24);
        a.bl("h_rt_alloc");
        a.mov(X25, X0);  // buffer
        a.bind(loop);
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X23);
        a.mov(X2, X25);
        a.mov(X3, X24);
        a.movz(X8, 78);  // readlinkat
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, readFail);
        a.cmp(X0, X24);
        a.bcond(LT, gotLen);
        a.movImm(X9, 0x100000);
        a.cmp(X24, X9);
        a.bcond(CS, tooLong);
        a.add(X24, X24, X24);
        a.mov(X0, X25);
        a.mov(X1, X24);
        a.bl("h_rt_realloc");
        a.mov(X25, X0);
        a.b(loop);
        a.bind(gotLen);
        a.mov(X26, X0);
        a.mov(X0, X21);
        a.movz(X8, 57);
        a.svc(0);
        a.mov(X0, X25);
        a.mov(X1, X26);
        a.bl("h_rt_io_str_from_buf");
        a.mov(X1, X0);
        a.movz(X0, 0);
        a.bl("h_rt_io_make_block");
        a.b(epilogue);
        a.bind(readFail);
        a.neg(X27, X0);
        a.mov(X0, X21);
        a.movz(X8, 57);
        a.svc(0);
        a.b(fail);
        a.bind(tooLong);
        a.mov(X0, X21);
        a.movz(X8, 57);
        a.svc(0);
        a.movz(X27, 36);  // ENAMETOOLONG
        a.b(fail);
        a.bind(openFail);
        a.neg(X27, X0);
        a.bind(fail);
        hstr(X0, sResolveFail);
        a.mov(X1, X19);
        a.mov(X2, X27);
        a.bl("h_rt_io_err_errno");
        a.bind(epilogue);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27});
        a.ret();
    }

    // h_rt_self_exe_path() -> String (empty string on failure)
    {
        a.bind("h_rt_self_exe_path");
        saveRegs(a, {X19, X20, X21, X22});
        hstr(X19, sProcExe);
        a.movImm(X20, 4096);
        a.mov(X0, X20);
        a.bl("h_rt_alloc");
        a.mov(X21, X0);
        std::string loop = newLbl("sep_loop");
        std::string got = newLbl("sep_got");
        std::string fail = newLbl("sep_fail");
        std::string done = newLbl("sep_done");
        a.bind(loop);
        a.movImm(X0, static_cast<uint64_t>(-100));
        a.mov(X1, X19);
        a.mov(X2, X21);
        a.mov(X3, X20);
        a.movz(X8, 78);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, fail);
        a.cmp(X0, X20);
        a.bcond(LT, got);
        a.movImm(X9, 0x100000);
        a.cmp(X20, X9);
        a.bcond(CS, fail);
        a.add(X20, X20, X20);
        a.mov(X0, X21);
        a.mov(X1, X20);
        a.bl("h_rt_realloc");
        a.mov(X21, X0);
        a.b(loop);
        a.bind(got);
        a.mov(X22, X0);
        a.mov(X0, X21);
        a.mov(X1, X22);
        a.bl("h_rt_io_str_from_buf");
        a.b(done);
        a.bind(fail);
        a.movz(X0, 0);
        a.movz(X1, 0);
        a.bl("h_rt_io_str_from_buf");
        a.bind(done);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_temp_dir() -> String (TMPDIR if set and non-empty, else "/tmp")
    {
        a.bind("h_rt_temp_dir");
        saveRegs(a, {X19});
        hstr(X0, sTmpdirName);
        a.bl("h_rt_io_env_value_cstr");
        std::string fallback = newLbl("td_fallback");
        std::string done = newLbl("td_done");
        a.cbz(X0, fallback);
        a.ldrb(X9, X0, 0);
        a.cbz(X9, fallback);
        a.bl("h_rt_cstr_to_str");
        a.b(done);
        a.bind(fallback);
        hstr(X0, sSlashTmp);
        a.bind(done);
        restoreRegs(a, {X19});
        a.ret();
    }

    // h_rt_process_id() -> Int (getpid)
    {
        a.bind("h_rt_process_id");
        a.movz(X8, 172);
        a.svc(0);
        a.ret();
    }

    // h_rt_read_stdin(x0=max Int) -> String
    {
        a.bind("h_rt_read_stdin");
        saveRegs(a, {X19, X20, X21, X22, X23, X24});
        std::string empty = newLbl("rs_empty");
        std::string loop = newLbl("rs_loop");
        std::string grow = newLbl("rs_grow");
        std::string haveSpace = newLbl("rs_space");
        std::string got = newLbl("rs_got");
        std::string done = newLbl("rs_done");
        std::string epilogue = newLbl("rs_ret");
        a.mov(X19, X0);  // max
        a.cmpi(X19, 0);
        a.bcond(LE, empty);
        // cap = min(max, 4096)
        a.movz(X21, 4096);
        a.cmp(X19, X21);
        a.csel(X21, X19, X21, LT);  // if max < 4096 -> max else 4096
        a.mov(X0, X21);
        a.bl("h_rt_alloc");
        a.mov(X20, X0);  // buffer
        a.movz(X22, 0);  // total
        a.bind(loop);
        a.cmp(X22, X19);
        a.bcond(GE, done);
        a.cmp(X22, X21);
        a.bcond(LT, haveSpace);
        a.bind(grow);
        a.add(X21, X21, X21);
        a.cmp(X21, X19);
        a.csel(X21, X19, X21, HI);  // if max < newcap -> max (unsigned)
        a.mov(X0, X20);
        a.mov(X1, X21);
        a.bl("h_rt_realloc");
        a.mov(X20, X0);
        a.bind(haveSpace);
        a.movz(X0, 0);
        a.add(X1, X20, X22);
        a.sub(X2, X21, X22);
        a.movz(X8, 63);  // read(0, ...)
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GT, got);
        a.bcond(EQ, done);
        a.neg(X9, X0);
        a.movImm(X10, 4);
        a.cmp(X9, X10);
        a.bcond(EQ, loop);  // EINTR
        a.b(done);
        a.bind(got);
        a.add(X22, X22, X0);
        a.b(loop);
        a.bind(done);
        a.mov(X0, X20);
        a.mov(X1, X22);
        a.bl("h_rt_io_str_from_buf");
        a.b(epilogue);
        a.bind(empty);
        a.movz(X0, 0);
        a.movz(X1, 0);
        a.bl("h_rt_io_str_from_buf");
        a.bind(epilogue);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24});
        a.ret();
    }

    // =======================================================================
    // Public: subprocess with inherited stdio
    // =======================================================================

    // h_rt_run_inherit(x0=cmd String, x1=args Array<String>) ->
    //     Result<Int,String>. Exit status: normal exit code (0..255), or
    //     128+signal when killed by a signal.
    {
        a.bind("h_rt_run_inherit");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27});
        a.subi(SP, SP, 128);
        const int S_CMD = 0, S_ARGS = 8, S_CMDCSTR = 16, S_CMDLEN = 24,
                  S_ARGV = 32, S_FALLBACK = 40, S_CAND = 48, S_ENVP = 56,
                  S_FDS = 64, S_PID = 72, S_STATUS = 80, S_ERRBUF = 88;
        a.str(X0, SP, S_CMD);
        a.str(X1, SP, S_ARGS);
        a.ldur(X9, X0, -8);
        a.str(X9, SP, S_CMDLEN);
        a.bl("h_rt_io_get_envp");
        a.str(X0, SP, S_ENVP);
        a.ldr(X0, SP, S_CMD);
        a.bl("h_rt_io_to_cstr");
        a.str(X0, SP, S_CMDCSTR);
        a.ldr(X0, SP, S_CMDCSTR);
        a.ldr(X1, SP, S_ARGS);
        a.bl("h_rt_io_build_argv");
        a.str(X0, SP, S_ARGV);
        a.ldr(X0, SP, S_ARGV);
        a.ldr(X9, SP, S_ARGS);
        a.ldr(X1, X9, 0);
        a.bl("h_rt_io_build_shell_argv");
        a.str(X0, SP, S_FALLBACK);
        a.ldr(X0, SP, S_CMDCSTR);
        a.ldr(X1, SP, S_CMDLEN);
        a.bl("h_rt_io_build_candidates");
        a.str(X0, SP, S_CAND);
        std::string pipeFail = newLbl("ri_pipefail");
        std::string forkFail = newLbl("ri_forkfail");
        std::string child = newLbl("ri_child");
        std::string readLoop = newLbl("ri_read");
        std::string readPos = newLbl("ri_readpos");
        std::string readDone = newLbl("ri_readdone");
        std::string waitLoop = newLbl("ri_wait");
        std::string waitDone = newLbl("ri_waitdone");
        std::string execFail = newLbl("ri_execfail");
        std::string execOther = newLbl("ri_execother");
        std::string execOk = newLbl("ri_execok");
        std::string signaled = newLbl("ri_sig");
        std::string makeOk = newLbl("ri_makeok");
        std::string epilogue = newLbl("ri_ret");
        a.addi(X0, SP, S_FDS);
        a.movImm(X1, 0x80000);  // O_CLOEXEC
        a.movz(X8, 59);         // pipe2
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, pipeFail);
        a.movz(X0, 17);  // SIGCHLD
        a.movz(X1, 0);
        a.movz(X2, 0);
        a.movz(X3, 0);
        a.movz(X4, 0);
        a.movz(X8, 220);  // clone
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, forkFail);
        a.cbz(X0, child);
        // ---------------- parent ----------------
        a.str(X0, SP, S_PID);
        a.ldrW(X0, SP, S_FDS + 4);
        a.movz(X8, 57);
        a.svc(0);  // close write end
        a.movz(X26, 0);  // nread
        a.bind(readLoop);
        a.ldrW(X0, SP, S_FDS);
        a.addi(X1, SP, S_ERRBUF);
        a.add(X1, X1, X26);
        a.movz(X2, 4);
        a.sub(X2, X2, X26);
        a.movz(X8, 63);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GT, readPos);
        a.bcond(EQ, readDone);
        a.neg(X9, X0);
        a.movImm(X10, 4);
        a.cmp(X9, X10);
        a.bcond(EQ, readLoop);
        a.b(readDone);
        a.bind(readPos);
        a.add(X26, X26, X0);
        a.movImm(X9, 4);
        a.cmp(X26, X9);
        a.bcond(LT, readLoop);
        a.bind(readDone);
        a.ldrW(X0, SP, S_FDS);
        a.movz(X8, 57);
        a.svc(0);  // close read end
        a.bind(waitLoop);
        a.ldr(X0, SP, S_PID);
        a.addi(X1, SP, S_STATUS);
        a.movz(X2, 0);
        a.movz(X3, 0);
        a.movz(X8, 260);  // wait4
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GE, waitDone);
        a.neg(X9, X0);
        a.movImm(X10, 4);
        a.cmp(X9, X10);
        a.bcond(EQ, waitLoop);
        a.neg(X25, X0);
        hstr(X0, sWaitPrefix);
        a.mov(X1, X25);
        a.bl("h_rt_io_make_errno1");
        a.b(epilogue);
        a.bind(waitDone);
        a.cbz(X26, execOk);  // nread == 0 -> exec succeeded
        a.bind(execFail);
        a.ldrW(X25, SP, S_ERRBUF);
        a.movImm(X9, 2);
        a.cmp(X25, X9);
        a.bcond(NE, execOther);
        hstr(X0, sCmdNotFound);
        a.ldr(X1, SP, S_CMD);
        a.bl("h_rt_io_make_err2");
        a.b(epilogue);
        a.bind(execOther);
        hstr(X0, sExecFail);
        a.ldr(X1, SP, S_CMD);
        a.mov(X2, X25);
        a.bl("h_rt_io_err_errno");
        a.b(epilogue);
        a.bind(execOk);
        a.ldr(X9, SP, S_STATUS);
        a.movImm(X10, 0x7f);
        a.and_(X11, X9, X10);
        a.cbnz(X11, signaled);
        a.movz(X12, 8);
        a.lsrv(X13, X9, X12);
        a.movImm(X10, 0xff);
        a.and_(X13, X13, X10);
        a.b(makeOk);
        a.bind(signaled);
        a.movz(X10, 128);
        a.add(X13, X11, X10);
        a.bind(makeOk);
        a.mov(X1, X13);
        a.movz(X0, 0);
        a.bl("h_rt_io_make_block");
        a.b(epilogue);
        a.bind(pipeFail);
        a.neg(X25, X0);
        hstr(X0, sPipePrefix);
        a.mov(X1, X25);
        a.bl("h_rt_io_make_errno1");
        a.b(epilogue);
        a.bind(forkFail);
        a.neg(X25, X0);
        a.ldrW(X0, SP, S_FDS);
        a.movz(X8, 57);
        a.svc(0);
        a.ldrW(X0, SP, S_FDS + 4);
        a.movz(X8, 57);
        a.svc(0);
        hstr(X0, sForkPrefix);
        a.mov(X1, X25);
        a.bl("h_rt_io_make_errno1");
        a.b(epilogue);
        // ---------------- child ----------------
        a.bind(child);
        a.ldrW(X0, SP, S_FDS);
        a.movz(X8, 57);
        a.svc(0);  // close read end
        a.movz(X22, 0);  // recorded non-ENOENT errno
        a.ldr(X19, SP, S_CAND);
        a.ldr(X20, SP, S_ARGV);
        a.ldr(X21, SP, S_ENVP);
        a.ldr(X24, SP, S_FALLBACK);
        std::string execLoop = newLbl("ri_cexec");
        std::string execNext = newLbl("ri_cnext");
        std::string record25 = newLbl("ri_crecord");
        std::string execAllFail = newLbl("ri_cfail");
        std::string haveReport = newLbl("ri_chave");
        std::string writeErr = newLbl("ri_cwrite");
        a.bind(execLoop);
        a.ldr(X0, X19, 0);
        a.cbz(X0, execAllFail);
        a.mov(X1, X20);
        a.mov(X2, X21);
        a.movz(X8, 221);  // execve
        a.svc(0);
        a.neg(X25, X0);
        a.movImm(X9, 8);  // ENOEXEC
        a.cmp(X25, X9);
        a.bcond(NE, record25);
        a.ldr(X9, X19, 0);
        a.str(X9, X24, 8);
        a.ldr(X0, X24, 0);
        a.mov(X1, X24);
        a.mov(X2, X21);
        a.movz(X8, 221);
        a.svc(0);
        a.neg(X25, X0);
        a.movImm(X9, 2);
        a.cmp(X25, X9);
        a.bcond(NE, record25);
        a.cbnz(X22, execNext);
        a.movImm(X22, 8);
        a.b(execNext);
        a.bind(record25);
        a.movImm(X9, 2);
        a.cmp(X25, X9);
        a.bcond(EQ, execNext);
        a.mov(X22, X25);
        a.bind(execNext);
        a.addi(X19, X19, 8);
        a.b(execLoop);
        a.bind(execAllFail);
        a.cbnz(X22, haveReport);
        a.movz(X22, 2);
        a.bind(haveReport);
        a.bind(writeErr);
        a.strW(X22, SP, S_ERRBUF);
        a.ldrW(X0, SP, S_FDS + 4);
        a.addi(X1, SP, S_ERRBUF);
        a.movz(X2, 4);
        a.movz(X8, 64);  // write
        a.svc(0);
        a.ldrW(X0, SP, S_FDS + 4);
        a.movz(X8, 57);
        a.svc(0);
        a.movz(X0, 127);
        a.movz(X8, 94);  // exit_group
        a.svc(0);
        a.b(execAllFail);
        a.bind(epilogue);
        a.addi(SP, SP, 128);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27});
        a.ret();
    }

    // =======================================================================
    // Public: subprocess with pipes, cwd, stdin and timeout (capture_process)
    // =======================================================================
    {
        a.bind("h_rt_capture_process");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.subi(SP, SP, 480);
        const int C_CMD = 0, C_ARGS = 8, C_CWD = 16, C_STDIN = 24, C_TIMEOUT = 32,
                  C_CMDCSTR = 40, C_CMDLEN = 48, C_ARGV = 56, C_FALLBACK = 64,
                  C_CAND = 72, C_ENVP = 80, C_CWDCSTR = 88, C_STDINPTR = 96,
                  C_STDINLEN = 104, C_STDINOFF = 112, C_PID = 120, C_STATUS = 128,
                  C_OUTBUF = 136, C_OUTLEN = 144, C_OUTCAP = 152, C_ERRBUF = 160,
                  C_ERRLEN = 168, C_ERRCAP = 176, C_DEADLINE = 184, C_TIMEDOUT = 192,
                  C_CHAN_STAGE = 200, C_CHAN_ERRNO = 204, C_POLL = 208, C_TS = 232,
                  C_ERRNO = 256, F_INR = 264, F_INW = 268, F_OUTR = 272,
                  F_OUTW = 276, F_ERRR = 280, F_ERRW = 284, F_CHANR = 288,
                  F_CHANW = 292, C_SIGSET = 320, C_SIGOLD = 328, C_SIGFLAG = 336,
                  C_SAWEPIPE = 344, C_SIGINFO = 352;
        a.str(X0, SP, C_CMD);
        a.str(X1, SP, C_ARGS);
        a.str(X2, SP, C_CWD);
        a.str(X3, SP, C_STDIN);
        a.str(X4, SP, C_TIMEOUT);
        for (int off = F_INR; off <= F_CHANW; off += 4) {
            a.movImm(X9, 0xFFFFFFFFULL);
            a.strW(X9, SP, off);
        }
        a.ldr(X0, SP, C_CMD);
        a.bl("h_rt_io_to_cstr");
        a.str(X0, SP, C_CMDCSTR);
        a.ldr(X9, SP, C_CMD);
        a.ldur(X10, X9, -8);
        a.str(X10, SP, C_CMDLEN);
        a.bl("h_rt_io_get_envp");
        a.str(X0, SP, C_ENVP);
        a.ldr(X0, SP, C_CMDCSTR);
        a.ldr(X1, SP, C_ARGS);
        a.bl("h_rt_io_build_argv");
        a.str(X0, SP, C_ARGV);
        a.ldr(X0, SP, C_ARGV);
        a.ldr(X9, SP, C_ARGS);
        a.ldr(X1, X9, 0);
        a.bl("h_rt_io_build_shell_argv");
        a.str(X0, SP, C_FALLBACK);
        a.ldr(X0, SP, C_CMDCSTR);
        a.ldr(X1, SP, C_CMDLEN);
        a.bl("h_rt_io_build_candidates");
        a.str(X0, SP, C_CAND);
        // cwd: empty means inherit
        {
            a.ldr(X9, SP, C_CWD);
            a.ldur(X10, X9, -8);
            std::string have = newLbl("cp_cwdhave");
            std::string done = newLbl("cp_cwddone");
            a.cbnz(X10, have);
            a.str(XZR, SP, C_CWDCSTR);
            a.b(done);
            a.bind(have);
            a.mov(X0, X9);
            a.bl("h_rt_io_to_cstr");
            a.str(X0, SP, C_CWDCSTR);
            a.bind(done);
        }
        // stdin buffer / length
        a.ldr(X9, SP, C_STDIN);
        a.str(X9, SP, C_STDINPTR);
        a.ldur(X10, X9, -8);
        a.str(X10, SP, C_STDINLEN);
        a.str(XZR, SP, C_STDINOFF);
        // deadline = now + timeout_ms * 1e6 (0 = no timeout)
        {
            a.ldr(X9, SP, C_TIMEOUT);
            std::string none = newLbl("cp_notimeout_");
            std::string done = newLbl("cp_dldone");
            a.cmpi(X9, 0);
            a.bcond(LE, none);
            a.movz(X0, 1);
            a.bl("h_rt_io_clock_ns");
            a.mov(X19, X0);
            a.ldr(X9, SP, C_TIMEOUT);
            a.movImm(X10, 1000000);
            a.mul(X9, X9, X10);
            a.add(X9, X19, X9);
            a.str(X9, SP, C_DEADLINE);
            a.b(done);
            a.bind(none);
            a.str(XZR, SP, C_DEADLINE);
            a.bind(done);
        }
        a.str(XZR, SP, C_TIMEDOUT);
        a.str(XZR, SP, C_SIGFLAG);
        a.str(XZR, SP, C_SAWEPIPE);

        std::string cleanupPipe = newLbl("cp_cleanpipe");
        std::string cleanupFork = newLbl("cp_cleanfork");
        std::string epilogue = newLbl("cp_ret");
        auto closeSlot = [&](int off) {
            std::string skip = newLbl("cp_cskip");
            a.ldrW(X9, SP, off);
            a.sxtw(X9, X9);
            a.cmpi(X9, 0);
            a.bcond(LT, skip);
            a.mov(X0, X9);
            a.movz(X8, 57);
            a.svc(0);
            a.movImm(X9, 0xFFFFFFFFULL);
            a.strW(X9, SP, off);
            a.bind(skip);
        };
        auto closeAll = [&]() {
            for (int off = F_INR; off <= F_CHANW; off += 4) closeSlot(off);
        };
        // Kill the child's whole process group (the child calls setpgid(0,0)),
        // falling back to the direct child when the group is not created yet.
        auto killTree = [&]() {
            a.ldr(X0, SP, C_PID);
            a.neg(X0, X0);
            a.movz(X1, 9);  // SIGKILL
            a.movz(X8, 129);  // kill
            a.svc(0);
            std::string ok = newLbl("cp_killok");
            a.cmpi(X0, 0);
            a.bcond(GE, ok);
            a.ldr(X0, SP, C_PID);
            a.movz(X1, 9);
            a.movz(X8, 129);
            a.svc(0);
            a.bind(ok);
        };
        auto mkPipe = [&](int off) {
            a.addi(X0, SP, off);
            a.movImm(X1, 0x80000);  // O_CLOEXEC
            a.movz(X8, 59);         // pipe2
            a.svc(0);
            std::string ok = newLbl("cp_pipeok");
            a.cmpi(X0, 0);
            a.bcond(GE, ok);
            a.neg(X9, X0);
            a.str(X9, SP, C_ERRNO);
            a.b(cleanupPipe);
            a.bind(ok);
        };
        mkPipe(F_INR);
        mkPipe(F_OUTR);
        mkPipe(F_ERRR);
        mkPipe(F_CHANR);

        std::string child = newLbl("cp_child");
        a.movz(X0, 17);  // SIGCHLD
        a.movz(X1, 0);
        a.movz(X2, 0);
        a.movz(X3, 0);
        a.movz(X4, 0);
        a.movz(X8, 220);  // clone
        a.svc(0);
        {
            std::string ok = newLbl("cp_forkok");
            a.cmpi(X0, 0);
            a.bcond(GE, ok);
            a.neg(X9, X0);
            a.str(X9, SP, C_ERRNO);
            a.b(cleanupFork);
            a.bind(ok);
        }
        a.cbz(X0, child);
        // ---------------- parent ----------------
        a.str(X0, SP, C_PID);
        {
            // Block SIGPIPE in this thread while we may write to the child's
            // stdin pipe after it closed the read end: write(2) then returns
            // EPIPE instead of killing the process. Restored in the epilogue;
            // the child was forked before the mask change and is unaffected.
            a.str(XZR, SP, C_SIGSET);
            a.movImm(X9, 0x1000);  // SIGPIPE = 13 -> bit 12
            a.str(X9, SP, C_SIGSET);
            a.movz(X0, 0);  // SIG_BLOCK
            a.addi(X1, SP, C_SIGSET);
            a.addi(X2, SP, C_SIGOLD);
            a.movz(X3, 8);
            a.movz(X8, 135);  // rt_sigprocmask
            a.svc(0);
            std::string failed = newLbl("cp_sigblockfail");
            a.cmpi(X0, 0);
            a.bcond(LT, failed);
            a.movz(X9, 1);
            a.str(X9, SP, C_SIGFLAG);
            a.bind(failed);
        }
        closeSlot(F_INR);
        closeSlot(F_OUTW);
        closeSlot(F_ERRW);
        closeSlot(F_CHANW);
        // Read the child setup report (blocking): 0 bytes = exec succeeded.
        {
            std::string loop = newLbl("cp_chanloop");
            std::string got = newLbl("cp_changot");
            std::string done = newLbl("cp_chandone");
            a.movz(X19, 0);
            a.bind(loop);
            a.ldrW(X0, SP, F_CHANR);
            a.sxtw(X0, X0);
            a.cmpi(X0, 0);
            a.bcond(LT, done);
            a.addi(X1, SP, C_CHAN_STAGE);
            a.add(X1, X1, X19);
            a.movz(X2, 8);
            a.sub(X2, X2, X19);
            a.movz(X8, 63);  // read
            a.svc(0);
            a.cmpi(X0, 0);
            a.bcond(GT, got);
            a.bcond(EQ, done);
            a.neg(X9, X0);
            a.movImm(X10, 4);
            a.cmp(X9, X10);
            a.bcond(EQ, loop);
            a.b(done);
            a.bind(got);
            a.add(X19, X19, X0);
            a.movImm(X9, 8);
            a.cmp(X19, X9);
            a.bcond(LT, loop);
            a.bind(done);
        }
        closeSlot(F_CHANR);
        std::string childErr = newLbl("cp_childerr");
        {
            std::string after = newLbl("cp_afterchan");
            a.cbz(X19, after);
            a.b(childErr);
            a.bind(after);
        }
        // Output buffers.
        a.movImm(X0, 4096);
        a.bl("h_rt_alloc");
        a.str(X0, SP, C_OUTBUF);
        a.movImm(X0, 4096);
        a.bl("h_rt_alloc");
        a.str(X0, SP, C_ERRBUF);
        a.str(XZR, SP, C_OUTLEN);
        a.movImm(X9, 4096);
        a.str(X9, SP, C_OUTCAP);
        a.str(XZR, SP, C_ERRLEN);
        a.str(X9, SP, C_ERRCAP);
        // Empty stdin: close the write end immediately so the child sees EOF.
        {
            a.ldr(X9, SP, C_STDINLEN);
            std::string open = newLbl("cp_stdinopen");
            a.cbnz(X9, open);
            closeSlot(F_INW);
            a.bind(open);
        }
        // poll events (constant): stdin POLLOUT, stdout/stderr POLLIN.
        a.movz(X10, 4);
        a.strh(X10, SP, C_POLL + 4);
        a.movz(X10, 1);
        a.strh(X10, SP, C_POLL + 12);
        a.strh(X10, SP, C_POLL + 20);

        std::string pollLoop = newLbl("cp_poll");
        std::string timeoutReached = newLbl("cp_timeout");
        std::string pollError = newLbl("cp_pollerr");
        std::string waitAndFinish = newLbl("cp_waitfinish");
        std::string finish = newLbl("cp_finish");
        a.bind(pollLoop);
        // Refresh pollfd fds and clear revents.
        a.ldrW(X9, SP, F_INW);
        a.sxtw(X9, X9);
        a.strW(X9, SP, C_POLL);
        a.ldrW(X9, SP, F_OUTR);
        a.sxtw(X9, X9);
        a.strW(X9, SP, C_POLL + 8);
        a.ldrW(X9, SP, F_ERRR);
        a.sxtw(X9, X9);
        a.strW(X9, SP, C_POLL + 16);
        a.strh(XZR, SP, C_POLL + 6);
        a.strh(XZR, SP, C_POLL + 14);
        a.strh(XZR, SP, C_POLL + 22);
        // Poll timeout from the monotonic deadline.
        {
            std::string noTimeout = newLbl("cp_notimeout2");
            std::string doPoll = newLbl("cp_dopoll");
            a.ldr(X19, SP, C_DEADLINE);
            a.cbz(X19, noTimeout);
            a.movz(X0, 1);
            a.bl("h_rt_io_clock_ns");
            a.mov(X20, X0);
            a.cmp(X20, X19);
            a.bcond(CS, timeoutReached);  // now >= deadline
            a.sub(X21, X19, X20);
            a.movImm(X22, 1000000000);
            a.udiv(X23, X21, X22);
            a.msub(X24, X23, X22, X21);
            a.str(X23, SP, C_TS);
            a.str(X24, SP, C_TS + 8);
            a.addi(X25, SP, C_TS);
            a.b(doPoll);
            a.bind(noTimeout);
            a.movz(X25, 0);
            a.bind(doPoll);
        }
        a.addi(X0, SP, C_POLL);
        a.movz(X1, 3);
        a.mov(X2, X25);
        a.movz(X3, 0);
        a.movz(X4, 8);  // sigsetsize
        a.movz(X8, 73);  // ppoll
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, pollError);
        // ---- stdin writable ----
        {
            std::string inDone = newLbl("cp_indone");
            std::string inClose = newLbl("cp_inclose");
            std::string inWrote = newLbl("cp_inwrote");
            a.ldrh(X9, SP, C_POLL + 6);
            a.movImm(X10, 0x1C);  // POLLOUT|POLLERR|POLLHUP
            a.and_(X10, X9, X10);
            a.cbz(X10, inDone);
            a.movz(X10, 4);
            a.and_(X10, X9, X10);
            a.cbz(X10, inClose);
            a.ldrW(X26, SP, F_INW);
            a.sxtw(X26, X26);
            a.cmpi(X26, 0);
            a.bcond(LT, inDone);
            a.ldr(X27, SP, C_STDINOFF);
            a.ldr(X28, SP, C_STDINLEN);
            a.sub(X2, X28, X27);
            a.movImm(X3, 4096);
            a.cmp(X2, X3);
            a.csel(X2, X2, X3, LS);  // n = min(remaining, 4096)
            a.ldr(X1, SP, C_STDINPTR);
            a.add(X1, X1, X27);
            a.mov(X0, X26);
            a.movz(X8, 64);  // write
            a.svc(0);
            a.cmpi(X0, 0);
            a.bcond(GT, inWrote);
            a.movImm(X9, static_cast<uint64_t>(-32));  // -EPIPE
            a.cmp(X0, X9);
            std::string notEpipe = newLbl("cp_notepipe");
            a.bcond(NE, notEpipe);
            a.movz(X9, 1);
            a.str(X9, SP, C_SAWEPIPE);
            a.bind(notEpipe);
            a.b(inClose);
            a.bind(inWrote);
            a.ldr(X27, SP, C_STDINOFF);
            a.add(X27, X27, X0);
            a.str(X27, SP, C_STDINOFF);
            a.ldr(X28, SP, C_STDINLEN);
            a.cmp(X27, X28);
            a.bcond(LT, inDone);
            a.bind(inClose);
            closeSlot(F_INW);
            a.bind(inDone);
        }
        // ---- stdout readable ----
        {
            std::string outDone = newLbl("cp_outdone");
            std::string outSpace = newLbl("cp_outspace");
            std::string outGot = newLbl("cp_outgot");
            std::string outEof = newLbl("cp_outeof");
            a.ldrh(X9, SP, C_POLL + 14);
            a.movImm(X10, 0x19);  // POLLIN|POLLERR|POLLHUP
            a.and_(X10, X9, X10);
            a.cbz(X10, outDone);
            a.ldrW(X26, SP, F_OUTR);
            a.sxtw(X26, X26);
            a.cmpi(X26, 0);
            a.bcond(LT, outDone);
            a.ldr(X27, SP, C_OUTLEN);
            a.ldr(X28, SP, C_OUTCAP);
            a.sub(X11, X28, X27);
            a.cbnz(X11, outSpace);
            a.add(X28, X28, X28);
            a.str(X28, SP, C_OUTCAP);
            a.ldr(X0, SP, C_OUTBUF);
            a.mov(X1, X28);
            a.bl("h_rt_realloc");
            a.str(X0, SP, C_OUTBUF);
            a.bind(outSpace);
            a.ldr(X0, SP, F_OUTR);
            a.sxtw(X0, X0);
            a.ldr(X1, SP, C_OUTBUF);
            a.ldr(X2, SP, C_OUTLEN);
            a.add(X1, X1, X2);
            a.ldr(X3, SP, C_OUTCAP);
            a.sub(X2, X3, X2);
            a.movz(X8, 63);  // read
            a.svc(0);
            a.cmpi(X0, 0);
            a.bcond(GT, outGot);
            a.bcond(EQ, outEof);
            a.neg(X9, X0);
            a.movImm(X10, 4);
            a.cmp(X9, X10);
            a.bcond(EQ, outDone);
            a.b(outEof);
            a.bind(outGot);
            a.ldr(X9, SP, C_OUTLEN);
            a.add(X9, X9, X0);
            a.str(X9, SP, C_OUTLEN);
            a.b(outDone);
            a.bind(outEof);
            closeSlot(F_OUTR);
            a.bind(outDone);
        }
        // ---- stderr readable ----
        {
            std::string errDone = newLbl("cp_errdone");
            std::string errSpace = newLbl("cp_errspace");
            std::string errGot = newLbl("cp_errgot");
            std::string errEof = newLbl("cp_erreof");
            a.ldrh(X9, SP, C_POLL + 22);
            a.movImm(X10, 0x19);
            a.and_(X10, X9, X10);
            a.cbz(X10, errDone);
            a.ldrW(X26, SP, F_ERRR);
            a.sxtw(X26, X26);
            a.cmpi(X26, 0);
            a.bcond(LT, errDone);
            a.ldr(X27, SP, C_ERRLEN);
            a.ldr(X28, SP, C_ERRCAP);
            a.sub(X11, X28, X27);
            a.cbnz(X11, errSpace);
            a.add(X28, X28, X28);
            a.str(X28, SP, C_ERRCAP);
            a.ldr(X0, SP, C_ERRBUF);
            a.mov(X1, X28);
            a.bl("h_rt_realloc");
            a.str(X0, SP, C_ERRBUF);
            a.bind(errSpace);
            a.ldr(X0, SP, F_ERRR);
            a.sxtw(X0, X0);
            a.ldr(X1, SP, C_ERRBUF);
            a.ldr(X2, SP, C_ERRLEN);
            a.add(X1, X1, X2);
            a.ldr(X3, SP, C_ERRCAP);
            a.sub(X2, X3, X2);
            a.movz(X8, 63);
            a.svc(0);
            a.cmpi(X0, 0);
            a.bcond(GT, errGot);
            a.bcond(EQ, errEof);
            a.neg(X9, X0);
            a.movImm(X10, 4);
            a.cmp(X9, X10);
            a.bcond(EQ, errDone);
            a.b(errEof);
            a.bind(errGot);
            a.ldr(X9, SP, C_ERRLEN);
            a.add(X9, X9, X0);
            a.str(X9, SP, C_ERRLEN);
            a.b(errDone);
            a.bind(errEof);
            closeSlot(F_ERRR);
            a.bind(errDone);
        }
        // Done when stdin write end and both read ends are closed.
        a.ldrW(X9, SP, F_INW);
        a.sxtw(X9, X9);
        a.cmpi(X9, 0);
        a.bcond(GE, pollLoop);
        a.ldrW(X9, SP, F_OUTR);
        a.sxtw(X9, X9);
        a.cmpi(X9, 0);
        a.bcond(GE, pollLoop);
        a.ldrW(X9, SP, F_ERRR);
        a.sxtw(X9, X9);
        a.cmpi(X9, 0);
        a.bcond(GE, pollLoop);
        a.b(waitAndFinish);

        // ---------------- normal completion ----------------
        a.bind(waitAndFinish);
        {
            std::string waitLoop = newLbl("cp_wait");
            std::string waitDone = newLbl("cp_waitdone");
            std::string waitSig = newLbl("cp_waitsig");
            std::string waitHave = newLbl("cp_waithave");
            a.bind(waitLoop);
            a.ldr(X0, SP, C_PID);
            a.addi(X1, SP, C_STATUS);
            a.movz(X2, 0);
            a.movz(X3, 0);
            a.movz(X8, 260);  // wait4
            a.svc(0);
            a.cmpi(X0, 0);
            a.bcond(GE, waitDone);
            a.neg(X9, X0);
            a.movImm(X10, 4);
            a.cmp(X9, X10);
            a.bcond(EQ, waitLoop);
            a.neg(X19, X0);
            closeAll();
            hstr(X0, sWaitPrefix);
            a.mov(X1, X19);
            a.bl("h_rt_io_make_errno1");
            a.b(epilogue);
            a.bind(waitDone);
            a.ldr(X9, SP, C_STATUS);
            a.movImm(X10, 0x7f);
            a.and_(X11, X9, X10);
            a.cbnz(X11, waitSig);
            a.movz(X12, 8);
            a.lsrv(X13, X9, X12);
            a.movImm(X10, 0xff);
            a.and_(X13, X13, X10);
            a.b(waitHave);
            a.bind(waitSig);
            a.movz(X10, 128);
            a.add(X13, X11, X10);
            a.bind(waitHave);
            a.mov(X25, X13);
            a.movz(X26, 0);
            a.b(finish);
        }

        // ---------------- poll error ----------------
        a.bind(pollError);
        {
            a.neg(X19, X0);
            killTree();
            std::string wl = newLbl("cp_pwait");
            std::string wd = newLbl("cp_pwaitdone");
            a.bind(wl);
            a.ldr(X0, SP, C_PID);
            a.addi(X1, SP, C_STATUS);
            a.movz(X2, 0);
            a.movz(X3, 0);
            a.movz(X8, 260);
            a.svc(0);
            a.cmpi(X0, 0);
            a.bcond(GE, wd);
            a.neg(X9, X0);
            a.movImm(X10, 4);
            a.cmp(X9, X10);
            a.bcond(EQ, wl);
            a.bind(wd);
            closeAll();
            hstr(X0, sPollPrefix);
            a.mov(X1, X19);
            a.bl("h_rt_io_make_errno1");
            a.b(epilogue);
        }

        // ---------------- timeout: SIGKILL + wait + drain ----------------
        a.bind(timeoutReached);
        a.movImm(X9, 1);
        a.str(X9, SP, C_TIMEDOUT);
        killTree();
        {
            std::string wl = newLbl("cp_twait");
            std::string wd = newLbl("cp_twaitdone");
            a.bind(wl);
            a.ldr(X0, SP, C_PID);
            a.addi(X1, SP, C_STATUS);
            a.movz(X2, 0);
            a.movz(X3, 0);
            a.movz(X8, 260);
            a.svc(0);
            a.cmpi(X0, 0);
            a.bcond(GE, wd);
            a.neg(X9, X0);
            a.movImm(X10, 4);
            a.cmp(X9, X10);
            a.bcond(EQ, wl);
            a.neg(X19, X0);
            closeAll();
            hstr(X0, sWaitPrefix);
            a.mov(X1, X19);
            a.bl("h_rt_io_make_errno1");
            a.b(epilogue);
            a.bind(wd);
        }
        closeSlot(F_INW);
        {
            auto emitDrain = [&](int bufOff, int lenOff, int capOff, int fdOff) {
                std::string loop = newLbl("cp_drain");
                std::string space = newLbl("cp_drainspace");
                std::string got = newLbl("cp_draingot");
                std::string eof = newLbl("cp_draineof");
                a.bind(loop);
                a.ldr(X9, SP, lenOff);
                a.ldr(X10, SP, capOff);
                a.sub(X11, X10, X9);
                a.cbnz(X11, space);
                a.add(X10, X10, X10);
                a.str(X10, SP, capOff);
                a.ldr(X0, SP, bufOff);
                a.mov(X1, X10);
                a.bl("h_rt_realloc");
                a.str(X0, SP, bufOff);
                a.bind(space);
                a.ldrW(X0, SP, fdOff);
                a.sxtw(X0, X0);
                a.ldr(X1, SP, bufOff);
                a.ldr(X2, SP, lenOff);
                a.add(X1, X1, X2);
                a.ldr(X3, SP, capOff);
                a.sub(X2, X3, X2);
                a.movz(X8, 63);
                a.svc(0);
                a.cmpi(X0, 0);
                a.bcond(GT, got);
                a.bcond(EQ, eof);
                a.neg(X9, X0);
                a.movImm(X10, 4);
                a.cmp(X9, X10);
                a.bcond(EQ, loop);
                a.b(eof);
                a.bind(got);
                a.ldr(X9, SP, lenOff);
                a.add(X9, X9, X0);
                a.str(X9, SP, lenOff);
                a.b(loop);
                a.bind(eof);
                closeSlot(fdOff);
            };
            emitDrain(C_OUTBUF, C_OUTLEN, C_OUTCAP, F_OUTR);
            emitDrain(C_ERRBUF, C_ERRLEN, C_ERRCAP, F_ERRR);
        }
        closeAll();
        a.movImm(X25, 124);
        a.movz(X26, 1);
        a.b(finish);

        // ---------------- child setup / exec failure report ----------------
        a.bind(child);
        a.movz(X0, 0);
        a.movz(X1, 0);
        a.movz(X8, 154);  // setpgid(0, 0): own process group for timeout kill
        a.svc(0);
        closeSlot(F_INW);
        closeSlot(F_OUTR);
        closeSlot(F_ERRR);
        closeSlot(F_CHANR);
        std::string setupFail = newLbl("cp_setupfail");
        std::string chdirFail = newLbl("cp_chdirfail");
        std::string writeChan = newLbl("cp_writechan");
        {
            // fd 0 <- inR
            std::string ready = newLbl("cp_inready");
            a.ldrW(X9, SP, F_INR);
            a.sxtw(X9, X9);
            a.cmpi(X9, 0);
            a.bcond(EQ, ready);
            a.mov(X0, X9);
            a.movz(X1, 0);
            a.movz(X2, 0);
            a.movz(X8, 24);  // dup3
            a.svc(0);
            a.neg(X10, X0);
            a.cmpi(X0, 0);
            a.bcond(LT, setupFail);
            a.ldrW(X0, SP, F_INR);
            a.sxtw(X0, X0);
            a.movz(X8, 57);
            a.svc(0);
            a.bind(ready);
        }
        {
            // fd 1 <- outW
            std::string ready = newLbl("cp_outready");
            a.ldrW(X9, SP, F_OUTW);
            a.sxtw(X9, X9);
            a.cmpi(X9, 1);
            a.bcond(EQ, ready);
            a.mov(X0, X9);
            a.movz(X1, 1);
            a.movz(X2, 0);
            a.movz(X8, 24);
            a.svc(0);
            a.neg(X10, X0);
            a.cmpi(X0, 0);
            a.bcond(LT, setupFail);
            a.ldrW(X0, SP, F_OUTW);
            a.sxtw(X0, X0);
            a.movz(X8, 57);
            a.svc(0);
            a.bind(ready);
        }
        {
            // fd 2 <- errW
            std::string ready = newLbl("cp_errready");
            a.ldrW(X9, SP, F_ERRW);
            a.sxtw(X9, X9);
            a.cmpi(X9, 2);
            a.bcond(EQ, ready);
            a.mov(X0, X9);
            a.movz(X1, 2);
            a.movz(X2, 0);
            a.movz(X8, 24);
            a.svc(0);
            a.neg(X10, X0);
            a.cmpi(X0, 0);
            a.bcond(LT, setupFail);
            a.ldrW(X0, SP, F_ERRW);
            a.sxtw(X0, X0);
            a.movz(X8, 57);
            a.svc(0);
            a.bind(ready);
        }
        {
            std::string done = newLbl("cp_chdirdone");
            a.ldr(X9, SP, C_CWDCSTR);
            a.cbz(X9, done);
            a.mov(X0, X9);
            a.movz(X8, 49);  // chdir
            a.svc(0);
            a.neg(X10, X0);
            a.cmpi(X0, 0);
            a.bcond(LT, chdirFail);
            a.bind(done);
        }
        // exec loop
        {
            std::string execLoop = newLbl("cp_cexec");
            std::string execNext = newLbl("cp_cnext");
            std::string record25 = newLbl("cp_crecord");
            std::string execAllFail = newLbl("cp_cfail");
            std::string haveReport = newLbl("cp_chave");
            a.ldr(X19, SP, C_CAND);
            a.ldr(X20, SP, C_ARGV);
            a.ldr(X21, SP, C_ENVP);
            a.ldr(X24, SP, C_FALLBACK);
            a.movz(X22, 0);
            a.bind(execLoop);
            a.ldr(X0, X19, 0);
            a.cbz(X0, execAllFail);
            a.mov(X1, X20);
            a.mov(X2, X21);
            a.movz(X8, 221);  // execve
            a.svc(0);
            a.neg(X25, X0);
            a.movImm(X9, 8);  // ENOEXEC
            a.cmp(X25, X9);
            a.bcond(NE, record25);
            a.ldr(X9, X19, 0);
            a.str(X9, X24, 8);
            a.ldr(X0, X24, 0);
            a.mov(X1, X24);
            a.mov(X2, X21);
            a.movz(X8, 221);
            a.svc(0);
            a.neg(X25, X0);
            a.movImm(X9, 2);
            a.cmp(X25, X9);
            a.bcond(NE, record25);
            a.cbnz(X22, execNext);
            a.movImm(X22, 8);
            a.b(execNext);
            a.bind(record25);
            a.movImm(X9, 2);
            a.cmp(X25, X9);
            a.bcond(EQ, execNext);
            a.mov(X22, X25);
            a.bind(execNext);
            a.addi(X19, X19, 8);
            a.b(execLoop);
            a.bind(execAllFail);
            a.cbnz(X22, haveReport);
            a.movz(X22, 2);
            a.bind(haveReport);
            a.mov(X11, X22);
            a.movz(X10, 2);  // stage 2: exec failure
            a.b(writeChan);
        }
        a.bind(setupFail);
        a.mov(X11, X10);
        a.movz(X10, 2);
        a.b(writeChan);
        a.bind(chdirFail);
        a.mov(X11, X10);
        a.movz(X10, 1);  // stage 1: chdir failure
        a.bind(writeChan);
        a.strW(X10, SP, C_CHAN_STAGE);
        a.strW(X11, SP, C_CHAN_ERRNO);
        a.ldrW(X0, SP, F_CHANW);
        a.sxtw(X0, X0);
        a.addi(X1, SP, C_CHAN_STAGE);
        a.movz(X2, 8);
        a.movz(X8, 64);  // write
        a.svc(0);
        a.movz(X0, 127);
        a.movz(X8, 94);  // exit_group
        a.svc(0);
        a.b(writeChan);

        // ---------------- parent: child setup failure ----------------
        a.bind(childErr);
        {
            std::string have = newLbl("cp_cerrhave");
            a.movImm(X9, 8);
            a.cmp(X19, X9);
            a.bcond(GE, have);
            a.movz(X9, 2);
            a.strW(X9, SP, C_CHAN_STAGE);
            a.strW(X9, SP, C_CHAN_ERRNO);
            a.bind(have);
            std::string wl = newLbl("cp_cwait");
            std::string wd = newLbl("cp_cwaitdone");
            a.bind(wl);
            a.ldr(X0, SP, C_PID);
            a.addi(X1, SP, C_STATUS);
            a.movz(X2, 0);
            a.movz(X3, 0);
            a.movz(X8, 260);
            a.svc(0);
            a.cmpi(X0, 0);
            a.bcond(GE, wd);
            a.neg(X9, X0);
            a.movImm(X10, 4);
            a.cmp(X9, X10);
            a.bcond(EQ, wl);
            a.bind(wd);
            a.ldrW(X21, SP, C_CHAN_STAGE);
            a.ldrW(X22, SP, C_CHAN_ERRNO);
            closeAll();
            std::string ceExec = newLbl("cp_cexec");
            std::string ceOther = newLbl("cp_ceother");
            a.cmpi(X21, 1);
            a.bcond(NE, ceExec);
            hstr(X0, sChdirFail);
            a.ldr(X1, SP, C_CWD);
            a.mov(X2, X22);
            a.bl("h_rt_io_err_errno");
            a.b(epilogue);
            a.bind(ceExec);
            a.movImm(X9, 2);
            a.cmp(X22, X9);
            a.bcond(NE, ceOther);
            hstr(X0, sCmdNotFound);
            a.ldr(X1, SP, C_CMD);
            a.bl("h_rt_io_make_err2");
            a.b(epilogue);
            a.bind(ceOther);
            hstr(X0, sExecFail);
            a.ldr(X1, SP, C_CMD);
            a.mov(X2, X22);
            a.bl("h_rt_io_err_errno");
            a.b(epilogue);
        }

        // ---------------- finish: wrap ProcessOutput in Ok ----------------
        a.bind(finish);
        {
            a.ldr(X0, SP, C_OUTBUF);
            a.ldr(X1, SP, C_OUTLEN);
            a.bl("h_rt_io_str_from_buf");
            a.mov(X27, X0);
            a.ldr(X0, SP, C_ERRBUF);
            a.ldr(X1, SP, C_ERRLEN);
            a.bl("h_rt_io_str_from_buf");
            a.mov(X28, X0);
            a.movz(X0, 32);
            a.bl("h_rt_alloc");
            a.str(X25, X0, 0);
            a.str(X27, X0, 8);
            a.str(X28, X0, 16);
            a.strb(X26, X0, 24);
            a.mov(X1, X0);
            a.movz(X0, 0);
            a.bl("h_rt_io_make_block");
            a.b(epilogue);
        }

        // ---------------- shared error paths ----------------
        a.bind(cleanupPipe);
        closeAll();
        hstr(X0, sPipePrefix);
        a.ldr(X1, SP, C_ERRNO);
        a.bl("h_rt_io_make_errno1");
        a.b(epilogue);

        a.bind(cleanupFork);
        closeAll();
        hstr(X0, sForkPrefix);
        a.ldr(X1, SP, C_ERRNO);
        a.bl("h_rt_io_make_errno1");
        a.b(epilogue);

        a.bind(epilogue);
        a.mov(X19, X0);  // preserve the Result across the signal-mask calls
        {
            std::string skip = newLbl("cp_sigskip");
            std::string skipRestore = newLbl("cp_sigrestore");
            a.ldr(X9, SP, C_SIGFLAG);
            a.cbz(X9, skip);
            // Consume the SIGPIPE we generated (if the old mask did not have
            // SIGPIPE blocked) before restoring the caller's signal mask.
            a.ldr(X10, SP, C_SAWEPIPE);
            a.cbz(X10, skipRestore);
            a.ldr(X11, SP, C_SIGOLD);
            a.movImm(X12, 0x1000);
            a.and_(X13, X11, X12);
            a.cbnz(X13, skipRestore);
            a.str(XZR, SP, C_TS);
            a.str(XZR, SP, C_TS + 8);
            a.addi(X0, SP, C_SIGSET);
            a.addi(X1, SP, C_SIGINFO);
            a.addi(X2, SP, C_TS);
            a.movz(X3, 8);
            a.movz(X8, 137);  // rt_sigtimedwait
            a.svc(0);
            a.bind(skipRestore);
            a.movz(X0, 2);  // SIG_SETMASK
            a.addi(X1, SP, C_SIGOLD);
            a.movz(X2, 0);
            a.movz(X3, 8);
            a.movz(X8, 135);  // rt_sigprocmask
            a.svc(0);
            a.bind(skip);
        }
        a.mov(X0, X19);
        a.addi(SP, SP, 480);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }
}
