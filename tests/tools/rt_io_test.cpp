// Tests for src/native_rt_io.cpp (native AArch64 IO / time / exec runtime).
//
// Build and run from the project root (no `make` needed):
//   g++ -std=gnu++20 -O1 -Isrc tests/tools/rt_io_test.cpp src/native_rt_io.cpp src/native_runtime.cpp src/arm64.cpp -o /tmp/rt_io_test
//   /tmp/rt_io_test
//
// How it works
// ------------
// This host program (AArch64 Linux) assembles a native AArch64 ELF that
// contains the core runtime (emitNativeRuntime), the module under test
// (emitNativeIoRuntime), small test-only result emitters, and a generated
// driver (h_main).  The ELF is executed as a real process with a controlled
// environment (execve envp), a controlled stdin pipe, and controlled argv;
// its stdout is a tagged binary stream:
//
//   tag 1: Int                    payload: u64 value
//   tag 2: String                 payload: u64 len, len raw bytes
//   tag 3: Option<String>         payload: u64 optTag(0=Some,1=None), u64 len,
//                                 len bytes (len=0 / no bytes for None)
//   tag 4: Result<String,String>  payload: u64 resTag(0=Ok,1=Err), u64 len,
//                                 len bytes
//   tag 5: Float bits             payload: u64 IEEE-754 bits
//   tag 6: Result<Unit,String>    payload: u64 resTag(0=Ok,1=Err), u64 len,
//                                 len bytes (len=0 for Ok(Unit))
//
// For the deterministic part of the suite (env, read_line, files, exec) the
// expected stream is built on the host while the driver is emitted and then
// compared byte-for-byte.  The final section exercises clocks/sleep; it emits
// 9 fixed records (see emitTimeTests / checkTimeSuffix) which are validated
// against host time, monotonic ordering, and elapsed-time bounds.
//
// Additional runs exercise:
//   * read_line on empty stdin / "\n" / "a\nb" (the driver switches to a
//     read-line-only mode when argv[1] is present);
//   * the alternative startup convention: a second ELF with its own `_start`
//     that calls h_rt_init_env(argc, argv) instead of emitNativeStart;
//   * files created in a per-run temp directory under /tmp, including EACCES
//     cases when the test runs unprivileged.
//
// The test prints PASS and exits 0 on success.  On failure it prints
// diagnostics to stderr and leaves the generated ELF and temp files in /tmp
// for inspection.

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "arm64.hpp"
#include "native_rt_io.hpp"
#include "native_runtime.hpp"

namespace {

using namespace a64;

// ---------------------------------------------------------------------------
// Small asm helpers
// ---------------------------------------------------------------------------

void pushRegs(Asm& a, std::initializer_list<int> regs) {
    a.stpPre(X29, X30, SP, -16);
    auto it = regs.begin();
    while (it != regs.end()) {
        int r1 = *it++;
        int r2 = (it != regs.end()) ? *it++ : XZR;
        a.stpPre(r1, r2, SP, -16);
    }
}

void popRegs(Asm& a, std::initializer_list<int> regs) {
    std::vector<int> v(regs.begin(), regs.end());
    size_t n = v.size();
    if (n % 2 == 1) {
        a.ldpPost(v[n - 1], XZR, SP, 16);
        --n;
    }
    for (size_t i = n; i >= 2; i -= 2) a.ldpPost(v[i - 2], v[i - 1], SP, 16);
    a.ldpPost(X29, X30, SP, 16);
}

// ---------------------------------------------------------------------------
// Test-only ELF helpers (record emitters + read_line loop)
// ---------------------------------------------------------------------------

void emitEmitHelpers(Asm& a) {
    // t_emit_u64(x0 = value): write 8 raw bytes to stdout.
    a.bind("t_emit_u64");
    a.stpPre(X29, X30, SP, -16);
    a.subi(SP, SP, 16);
    a.str(X0, SP, 0);
    a.movz(X0, 1);
    a.addi(X1, SP, 0);
    a.movz(X2, 8);
    a.bl("h_rt_write");
    a.addi(SP, SP, 16);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    // t_emit_tagged(x0 = tag, x1 = value): write two little-endian u64s.
    a.bind("t_emit_tagged");
    a.stpPre(X29, X30, SP, -16);
    a.subi(SP, SP, 16);
    a.str(X0, SP, 0);
    a.str(X1, SP, 8);
    a.movz(X0, 1);
    a.addi(X1, SP, 0);
    a.movz(X2, 16);
    a.bl("h_rt_write");
    a.addi(SP, SP, 16);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    // t_emit_int(x0 = value): tag 1.
    a.bind("t_emit_int");
    pushRegs(a, {X19});
    a.mov(X19, X0);
    a.movz(X0, 1);
    a.mov(X1, X19);
    a.bl("t_emit_tagged");
    popRegs(a, {X19});
    a.ret();

    // t_emit_double(x0 = bits): tag 5.
    a.bind("t_emit_double");
    pushRegs(a, {X19});
    a.mov(X19, X0);
    a.movz(X0, 5);
    a.mov(X1, X19);
    a.bl("t_emit_tagged");
    popRegs(a, {X19});
    a.ret();

    // t_emit_str(x0 = String): tag 2, len, bytes.
    a.bind("t_emit_str");
    pushRegs(a, {X19, X20});
    a.mov(X19, X0);
    a.ldur(X20, X19, -8);
    a.movz(X0, 2);
    a.mov(X1, X20);
    a.bl("t_emit_tagged");
    a.movz(X0, 1);
    a.mov(X1, X19);
    a.mov(X2, X20);
    a.bl("h_rt_write");
    popRegs(a, {X19, X20});
    a.ret();

    // t_emit_opt_str(x0 = Option<String>): tag 3, optTag, len, bytes.
    {
        a.bind("t_emit_opt_str");
        pushRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.ldr(X20, X19, 0);  // optTag
        a.movz(X0, 3);
        a.mov(X1, X20);
        a.bl("t_emit_tagged");
        std::string none = a.newLabel("tos_none");
        std::string done = a.newLabel("tos_done");
        a.cbnz(X20, none);
        a.ldr(X21, X19, 8);  // payload String
        a.ldur(X22, X21, -8);
        a.mov(X0, X22);
        a.bl("t_emit_u64");
        a.movz(X0, 1);
        a.mov(X1, X21);
        a.mov(X2, X22);
        a.bl("h_rt_write");
        a.b(done);
        a.bind(none);
        a.movz(X0, 0);
        a.bl("t_emit_u64");
        a.bind(done);
        popRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // t_emit_result_str(x0 = Result<String,String>): tag 4, resTag, len, bytes.
    {
        a.bind("t_emit_result_str");
        pushRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.ldr(X20, X19, 0);  // resTag
        a.ldr(X21, X19, 8);  // payload String (Ok content or Err message)
        a.movz(X0, 4);
        a.mov(X1, X20);
        a.bl("t_emit_tagged");
        a.ldur(X22, X21, -8);
        a.mov(X0, X22);
        a.bl("t_emit_u64");
        a.movz(X0, 1);
        a.mov(X1, X21);
        a.mov(X2, X22);
        a.bl("h_rt_write");
        popRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // t_emit_result_unit(x0 = Result<Unit,String>): tag 6, resTag, len, bytes.
    {
        a.bind("t_emit_result_unit");
        pushRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.ldr(X20, X19, 0);  // resTag
        a.movz(X0, 6);
        a.mov(X1, X20);
        a.bl("t_emit_tagged");
        std::string err = a.newLabel("tou_err");
        std::string done = a.newLabel("tou_done");
        a.cbnz(X20, err);
        a.movz(X0, 0);
        a.bl("t_emit_u64");
        a.b(done);
        a.bind(err);
        a.ldr(X21, X19, 8);
        a.ldur(X22, X21, -8);
        a.mov(X0, X22);
        a.bl("t_emit_u64");
        a.movz(X0, 1);
        a.mov(X1, X21);
        a.mov(X2, X22);
        a.bl("h_rt_write");
        a.bind(done);
        popRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // t_read_emit_line(): read_line(), emit the Option record, return its tag
    // in x0 (0 = Some -> keep reading, 1 = None -> stop).
    a.bind("t_read_emit_line");
    pushRegs(a, {X19, X20});
    a.bl("h_rt_read_line");
    a.mov(X19, X0);
    a.bl("t_emit_opt_str");
    a.ldr(X0, X19, 0);
    popRegs(a, {X19, X20});
    a.ret();

    // t_readline_loop(): call read_line until None, emitting every result.
    {
        a.bind("t_readline_loop");
        pushRegs(a, {X19, X20});
        std::string more = a.newLabel("trl_more");
        a.bind(more);
        a.bl("t_read_emit_line");
        a.cbz(X0, more);  // tag 0 (Some) -> continue; tag 1 (None) -> stop
        popRegs(a, {X19, X20});
        a.ret();
    }
}

// ---------------------------------------------------------------------------
// Expected stream builder
// ---------------------------------------------------------------------------

struct Expected {
    std::string bytes;

    void u64(uint64_t v) {
        for (int i = 0; i < 8; ++i) bytes.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
    }
    void raw(const std::string& s) { bytes += s; }
    void tagged(uint64_t tag, uint64_t value) {
        u64(tag);
        u64(value);
    }
    void intVal(int64_t v) { tagged(1, static_cast<uint64_t>(v)); }
    void optStr(bool some, const std::string& s) {
        tagged(3, some ? 0 : 1);
        if (some) {
            u64(s.size());
            raw(s);
        } else {
            u64(0);
        }
    }
    void resStr(bool ok, const std::string& s) {
        tagged(4, ok ? 0 : 1);
        u64(s.size());
        raw(s);
    }
    void resUnit(bool ok, const std::string& err) {
        tagged(6, ok ? 0 : 1);
        if (ok) {
            u64(0);
        } else {
            u64(err.size());
            raw(err);
        }
    }
    void strVal(const std::string& s) {
        tagged(2, s.size());
        raw(s);
    }
    void doubleBits(uint64_t bits) { tagged(5, bits); }
};

// Emulates C++ std::getline over an in-memory byte string: lines are split on
// '\n' (not included); a trailing fragment without '\n' is a line; an empty
// input yields no lines; "\n" yields one empty line.  A '\r' before '\n' is
// kept, matching std::getline.
std::vector<std::string> splitLinesLikeGetline(const std::string& in) {
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < in.size()) {
        size_t nl = in.find('\n', pos);
        if (nl == std::string::npos) {
            lines.push_back(in.substr(pos));
            break;
        }
        lines.push_back(in.substr(pos, nl - pos));
        pos = nl + 1;
    }
    return lines;
}

Expected expectedReadLine(const std::string& stdinData) {
    Expected e;
    for (const auto& line : splitLinesLikeGetline(stdinData)) e.optStr(true, line);
    e.optStr(false, "");
    return e;
}

std::string makeLongContent(size_t n) {
    static const char kPat[] = "0123456789abcdef\n";
    const size_t patLen = sizeof(kPat) - 1;
    std::string s;
    s.reserve(n);
    while (s.size() < n) {
        size_t take = std::min(patLen, n - s.size());
        s.append(kPat, take);
    }
    return s;
}

// ---------------------------------------------------------------------------
// Driver: emits calls to the runtime under test and records expectations
// ---------------------------------------------------------------------------

struct Driver {
    Asm a;
    std::map<std::string, std::string> lits;
    Expected expected;

    std::string lit(const std::string& s) {
        auto it = lits.find(s);
        if (it != lits.end()) return it->second;
        std::string lbl = a.addString(s);
        lits.emplace(s, lbl);
        return lbl;
    }

    void loadStr(int reg, const std::string& s) {
        a.movAbs(reg, lit(s));
        a.addi(reg, reg, 8);
    }

    // h_rt_env(name) -> dump Option<String>
    void envCheck(const std::string& name, bool some, const std::string& value) {
        loadStr(X0, name);
        a.bl("h_rt_env");
        a.bl("t_emit_opt_str");
        expected.optStr(some, value);
    }

    // h_rt_write_file(path, content) -> dump Result<Unit,String>
    void writeFile(const std::string& path, const std::string& content, bool ok, const std::string& err) {
        loadStr(X0, path);
        loadStr(X1, content);
        a.bl("h_rt_write_file");
        a.bl("t_emit_result_unit");
        expected.resUnit(ok, err);
    }

    // h_rt_read_file(path) -> dump Result<String,String>
    void readFile(const std::string& path, bool ok, const std::string& outOrErr) {
        loadStr(X0, path);
        a.bl("h_rt_read_file");
        a.bl("t_emit_result_str");
        expected.resStr(ok, outOrErr);
    }

    // h_rt_exec(cmd, args) -> dump Result<String,String>
    void execCheck(const std::string& cmd, const std::vector<std::string>& args, bool ok,
                   const std::string& outOrErr) {
        a.movz(X0, static_cast<uint16_t>(args.size()));
        a.bl("h_rt_arr_new");
        a.mov(X19, X0);
        for (const auto& arg : args) {
            loadStr(X1, arg);
            a.mov(X0, X19);
            a.bl("h_rt_arr_push");
            a.mov(X19, X0);
        }
        loadStr(X0, cmd);
        a.mov(X1, X19);
        a.bl("h_rt_exec");
        a.bl("t_emit_result_str");
        expected.resStr(ok, outOrErr);
    }

    // Emits the time/sleep/clock section (no expected bytes; validated
    // dynamically by checkTimeSuffix on the host).  Record layout:
    //   1: now_ms
    //   2: monotonic_ms before sleep_ms(120)
    //   3: monotonic_ms after  sleep_ms(120)
    //   4: clock() bits before sleep_ms(60) (first call -> ~0.0)
    //   5: clock() bits after sleep_ms(60) (~0.06)
    //   6: monotonic_ms before sleep_ms(-5)
    //   7: monotonic_ms after  sleep_ms(-5)
    //   8: monotonic_ms before sleep_ms(0)
    //   9: monotonic_ms after  sleep_ms(0)
    void emitTimeTests() {
        a.bl("h_rt_now_ms");
        a.bl("t_emit_int");
        a.bl("h_rt_monotonic_ms");
        a.bl("t_emit_int");
        a.movz(X0, 120);
        a.bl("h_rt_sleep_ms");
        a.bl("h_rt_monotonic_ms");
        a.bl("t_emit_int");
        a.bl("h_rt_clock");
        a.bl("t_emit_double");
        a.movz(X0, 60);
        a.bl("h_rt_sleep_ms");
        a.bl("h_rt_clock");
        a.bl("t_emit_double");
        a.bl("h_rt_monotonic_ms");
        a.bl("t_emit_int");
        a.movImm(X0, static_cast<uint64_t>(-5));
        a.bl("h_rt_sleep_ms");
        a.bl("h_rt_monotonic_ms");
        a.bl("t_emit_int");
        a.bl("h_rt_monotonic_ms");
        a.bl("t_emit_int");
        a.movz(X0, 0);
        a.bl("h_rt_sleep_ms");
        a.bl("h_rt_monotonic_ms");
        a.bl("t_emit_int");
    }
};

struct BuiltElf {
    std::vector<uint8_t> bytes;
    Expected exp;
    Expected nopathExp;  // expectations for argv[1] == "path" mode (empty env)
};

// Environment used by the main test run.  Order matters for the prefix test:
// HYDROGEN_TEST_VAR_EXTRA precedes HYDROGEN_TEST_VAR.
std::vector<std::string> testEnv(const std::string& tmpDir) {
    const std::string envPath = tmpDir + "/bin:/usr/bin:/bin";
    return {
        "PATH=" + envPath,
        "HOME=/tmp/hydrogen-io-home",
        "HYDROGEN_TEST_VAR_EXTRA=extra",
        "HYDROGEN_TEST_VAR=hello world",
        "HYDROGEN_EMPTY=",
        "HYDROGEN_EQ=a=b=c",
        "HYDROGEN_UTF8=你好",
        "HYDROGEN_NL=line1\nline2",
        "HYDROGEN_SPACE=  spaced  ",
        "LC_ALL=C",
    };
}

const std::string kScriptContent = "#!/bin/sh\nprintf 'mytool:%s:%s\\n' \"$1\" \"$2\"\n";

// Rich stdin covering: plain line, empty line, CRLF (keeps '\r'), a line
// longer than the initial buffer (tests growth), UTF-8, embedded NUL, and a
// final line without a trailing newline.
std::string richStdin() {
    std::string in;
    in += "first line\n";
    in += "\n";
    in += "second line\r\n";
    in += std::string(300, 'L') + "\n";
    in += "你好，世界\n";
    in += std::string("a\0b\n", 4);
    in += "last-no-newline";
    return in;
}

const std::string kRoundContent = "line1\nline2\n你好 world\n";

// Builds the main test ELF (full suite + read-line-only mode when argc >= 2).
BuiltElf buildMainElf(const std::string& tmpDir, const std::string& envPath, const std::string& stdinData,
                      bool unprivileged) {
    Driver d;
    emitNativeRuntime(d.a);
    emitNativeIoRuntime(d.a);
    emitEmitHelpers(d.a);
    emitNativeStart(d.a);

    const std::string toolPath = tmpDir + "/bin/mytool";
    const std::string plainTool = tmpDir + "/bin/plain";
    const std::string plainExit = tmpDir + "/bin/plainexit";
    const std::string fRound = tmpDir + "/roundtrip.txt";
    const std::string fEmpty = tmpDir + "/empty.txt";
    const std::string fLong = tmpDir + "/long.txt";
    const std::string fNul = tmpDir + "/nul.txt";
    const std::string fOver = tmpDir + "/overwrite.txt";
    const std::string fMode = tmpDir + "/mode.txt";
    const std::string fMissing = tmpDir + "/missing.txt";
    const std::string fDir = tmpDir + "/adir";
    const std::string fBadDir = tmpDir + "/nosuchdir/file.txt";
    const std::string fReadOnly = tmpDir + "/readonly.txt";
    const std::string fNoRead = tmpDir + "/noread.txt";

    const std::string longContent = makeLongContent(50000);
    const std::string nulContent("a\0b\0\xff\n", 6);

    // ---- h_main: save callee-saved regs, dispatch mode, run suite ----
    d.a.bind("h_main");
    pushRegs(d.a, {X19, X20});
    std::string full = d.a.newLabel("main_full");
    std::string nopathMode = d.a.newLabel("main_nopath");
    std::string retLabel = d.a.newLabel("main_ret");
    // argc >= 2 selects a small mode based on argv[1][0]:
    //   'p' -> PATH / empty-environment probe (host runs this ELF with envp={});
    //   anything else -> read_line-only mode (argv[1] content is irrelevant).
    d.a.movAbs(X9, "h_argc");
    d.a.ldr(X9, X9, 0);
    d.a.cmpi(X9, 2);
    d.a.bcond(LT, full);
    d.a.movAbs(X9, "h_argv");
    d.a.ldr(X9, X9, 0);
    d.a.ldr(X10, X9, 8);
    d.a.ldrb(X11, X10, 0);
    d.a.cmpi(X11, 112);  // 'p'
    d.a.bcond(EQ, nopathMode);
    d.a.bl("t_readline_loop");
    d.a.b(retLabel);

    d.a.bind(nopathMode);
    // Empty environment: envp is a single NULL slot and PATH lookup must fall
    // back to the default "/bin:/usr/bin".
    d.envCheck("PATH", false, "");
    d.execCheck("echo", {"nopath"}, true, "nopath\n");
    Expected nopathExp = d.expected;
    d.expected = Expected{};
    d.a.b(retLabel);

    d.a.bind(full);

    // ---------------- environment ----------------
    d.envCheck("HYDROGEN_TEST_VAR", true, "hello world");
    d.envCheck("HYDROGEN_EMPTY", true, "");
    d.envCheck("HYDROGEN_UNSET_VAR", false, "");
    d.envCheck("HYDROGEN_EQ", true, "a=b=c");
    d.envCheck("HYDROGEN_UTF8", true, "你好");
    d.envCheck("HYDROGEN_TEST", false, "");  // prefix of HYDROGEN_TEST_VAR only
    d.envCheck("HYDROGEN_TEST_VAR_EXTRA", true, "extra");
    d.envCheck("PATH", true, envPath);
    d.envCheck("HYDROGEN_NL", true, "line1\nline2");
    d.envCheck("HYDROGEN_SPACE", true, "  spaced  ");
    d.envCheck("HYDROGEN_TEST_VAR ", false, "");  // trailing space must not match
    d.envCheck("hydro", false, "");
    d.envCheck("HYDROGEN_TEST_VAR", true, "hello world");  // cached envp, second call

    // ---------------- read_line } ----------------
    d.a.bl("t_readline_loop");
    for (const auto& line : splitLinesLikeGetline(stdinData)) d.expected.optStr(true, line);
    d.expected.optStr(false, "");

    // ---------------- files ----------------
    // Round trips: UTF-8 + newlines, empty, long (> initial 4096 buffer),
    // embedded NUL/0xFF bytes, overwrite/truncate.
    d.writeFile(fRound, kRoundContent, true, "");
    d.readFile(fRound, true, kRoundContent);
    d.writeFile(fEmpty, "", true, "");
    d.readFile(fEmpty, true, "");
    d.writeFile(fLong, longContent, true, "");
    d.readFile(fLong, true, longContent);
    d.writeFile(fNul, nulContent, true, "");
    d.readFile(fNul, true, nulContent);
    d.writeFile(fOver, "AAAAAAAAAAAAAAAAAAAA", true, "");
    d.readFile(fOver, true, "AAAAAAAAAAAAAAAAAAAA");
    d.writeFile(fOver, "short", true, "");
    d.readFile(fOver, true, "short");
    d.writeFile(fMode, "mode", true, "");

    // Error cases.
    d.readFile(fMissing, false, "cannot open file: " + fMissing);
    // A directory reads as Ok("") (read(2) returns EISDIR; libstdc++ ifstream
    // also reports an empty successful read), see runtime/h_runtime.hpp.
    d.readFile(fDir, true, "");
    d.writeFile(fBadDir, "x", false, "cannot open file for writing: " + fBadDir);
    d.writeFile(fDir, "x", false, "cannot open file for writing: " + fDir);
    d.readFile("", false, "cannot open file: ");
    d.writeFile("", "x", false, "cannot open file for writing: ");
    if (unprivileged) {
        d.writeFile(fReadOnly, "x", false, "cannot open file for writing: " + fReadOnly);
        d.readFile(fNoRead, false, "cannot open file: " + fNoRead);
    }

    // ---------------- exec (fork + execvp semantics, capture stdout) ----------------
    d.execCheck("echo", {"one", "two", "three"}, true, "one two three\n");
    d.execCheck("echo", {"hello", "hydrogen"}, true, "hello hydrogen\n");
    d.execCheck("echo", {}, true, "\n");
    d.execCheck("echo", {"a b", "", "c"}, true, "a b  c\n");
    d.execCheck("echo", {"héllo", "世界"}, true, "héllo 世界\n");
    d.execCheck("printf", {"%s", "abc"}, true, "abc");  // PATH search, no trailing newline
    d.execCheck("mytool", {"alpha", "beta gamma"}, true, "mytool:alpha:beta gamma\n");  // custom PATH dir
    d.execCheck(toolPath, {"direct", "x"}, true, "mytool:direct:x\n");  // contains '/': direct execve
    // ENOEXEC shell fallback (glibc execvp): scripts without a "#!" line run
    // through /bin/sh with the script path as $0 and args as $1...
    d.execCheck(plainTool, {"direct"}, true, "plain:direct\n");  // contains '/'
    d.execCheck("plain", {"viapath"}, true, "plain:viapath\n");  // PATH search
    d.execCheck(plainExit, {}, false, "command failed with exit code 3");
    d.execCheck("/bin/true", {}, true, "");
    d.execCheck("/bin/false", {}, false, "command failed with exit code 1");
    d.execCheck("/bin/sh", {"-c", "exit 42"}, false, "command failed with exit code 42");
    d.execCheck("/nonexistent/hydrogen_cmd", {}, false, "command failed with exit code 127");
    d.execCheck("hydrogen_definitely_missing_cmd", {}, false, "command failed with exit code 127");
    // Child inherits the process environment (derived from h_argv/h_argc).
    d.execCheck("/bin/sh", {"-c", "printf %s \"$HYDROGEN_TEST_VAR\""}, true, "hello world");
    // Child terminated by a signal -> "command failed with signal 15".
    d.execCheck("/bin/sh", {"-c", "kill -TERM $$"}, false, "command failed with signal 15");
    // Output larger than the 64 KiB pipe buffer, containing NUL bytes.
    d.execCheck("/bin/sh", {"-c", "dd if=/dev/zero bs=1024 count=100 2>/dev/null"}, true,
                std::string(102400, '\0'));
    // Repeated invocations: checks pipe/fd cleanup and state across calls.
    for (int i = 0; i < 5; ++i) d.execCheck("echo", {"loop"}, true, "loop\n");

    // ---------------- errno -> strerror texts (h_rt_io_errno_str) ----------
    {
        struct ErrCase {
            uint64_t code;
            const char* text;
        };
        const ErrCase errs[] = {
            {1, "Operation not permitted"},   {2, "No such file or directory"},
            {9, "Bad file descriptor"},       {11, "Resource temporarily unavailable"},
            {12, "Cannot allocate memory"},   {13, "Permission denied"},
            {22, "Invalid argument"},         {23, "Too many open files in system"},
            {24, "Too many open files"},      {38, "Function not implemented"},
            {9999, "Unknown error 9999"},
        };
        for (const auto& e : errs) {
            d.a.movImm(X0, e.code);
            d.a.bl("h_rt_io_errno_str");
            d.a.bl("t_emit_str");
            d.expected.strVal(e.text);
        }
    }

    // ---------------- time / sleep / clock (dynamic suffix) ----------------
    d.emitTimeTests();

    d.a.bind(retLabel);
    d.a.movz(X0, 0);
    popRegs(d.a, {X19, X20});
    d.a.ret();

    a64::Asm::Image img = d.a.buildElf("_start");
    return BuiltElf{img.bytes, d.expected, nopathExp};
}

// Second ELF: custom `_start` that does NOT use emitNativeStart.  It calls
// h_rt_init_env(argc, argv) explicitly at startup and then checks env + the
// h_argc/h_argv globals populated by h_rt_init_env.
BuiltElf buildInitEnvElf(const std::string& envPath) {
    Driver d;
    emitNativeRuntime(d.a);
    emitNativeIoRuntime(d.a);
    emitEmitHelpers(d.a);

    d.a.bind("_start");
    d.a.ldr(X0, SP, 0);  // argc
    d.a.addi(X1, SP, 8);  // argv
    d.a.bl("h_rt_init_env");
    d.a.bl("h_main_init");
    d.a.bl("h_rt_exit");
    d.a.brk(0);

    d.a.bind("h_main_init");
    pushRegs(d.a, {X19, X20});
    d.envCheck("HYDROGEN_TEST_VAR", true, "hello world");
    d.envCheck("HYDROGEN_UNSET_VAR", false, "");
    d.envCheck("PATH", true, envPath);
    // h_rt_init_env must also populate h_argc/h_argv (argc == 1: no extra args).
    d.a.movAbs(X9, "h_argc");
    d.a.ldr(X0, X9, 0);
    d.a.bl("t_emit_int");
    d.expected.intVal(1);
    d.a.movz(X0, 0);
    popRegs(d.a, {X19, X20});
    d.a.ret();

    a64::Asm::Image img = d.a.buildElf("_start");
    return BuiltElf{img.bytes, d.expected, Expected{}};
}

// ---------------------------------------------------------------------------
// Host-side file helpers
// ---------------------------------------------------------------------------

bool writeFileHost(const std::string& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    return static_cast<bool>(out);
}

bool readFileHost(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool writeElfFile(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) return false;
    return chmod(path.c_str(), 0755) == 0;
}

bool writeAll(int fd, const std::string& data) {
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = write(fd, data.data() + off, data.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        off += static_cast<size_t>(n);
    }
    return true;
}

// ---------------------------------------------------------------------------
// ELF runner (controlled argv, envp, stdin; captured stdout/stderr)
// ---------------------------------------------------------------------------

struct RunResult {
    bool ok = false;
    int exitCode = -1;
    std::string out;
    std::string err;
};

// If stdinFile is non-empty, that regular file is opened as the child's stdin
// (mirroring `prog < file`); otherwise a pipe carrying stdinData is used.
RunResult runElf(const std::string& path, const std::vector<std::string>& args,
                 const std::vector<std::string>& env, const std::string& stdinData,
                 const std::string& stdinFile = "") {
    RunResult r;
    int inPipe[2] = {-1, -1};
    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    auto closeAll = [&]() {
        for (int* p : {inPipe, outPipe, errPipe}) {
            if (p[0] >= 0) close(p[0]);
            if (p[1] >= 0) close(p[1]);
        }
    };
    if (pipe(outPipe) != 0 || pipe(errPipe) != 0) {
        closeAll();
        return r;
    }
    if (!stdinFile.empty()) {
        inPipe[0] = open(stdinFile.c_str(), O_RDONLY);
        if (inPipe[0] < 0) {
            closeAll();
            return r;
        }
    } else {
        if (pipe(inPipe) != 0) {
            closeAll();
            return r;
        }
        // Feed stdin before fork: test inputs are tiny (< 1 KiB) and fit in
        // the pipe buffer, so this cannot deadlock.
        if (!writeAll(inPipe[1], stdinData)) {
            closeAll();
            return r;
        }
        close(inPipe[1]);
        inPipe[1] = -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        closeAll();
        return r;
    }
    if (pid == 0) {
        dup2(inPipe[0], STDIN_FILENO);
        dup2(outPipe[1], STDOUT_FILENO);
        dup2(errPipe[1], STDERR_FILENO);
        closeAll();
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(path.c_str()));
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        std::vector<char*> envp;
        for (const auto& e : env) envp.push_back(const_cast<char*>(e.c_str()));
        envp.push_back(nullptr);
        execve(path.c_str(), argv.data(), envp.data());
        _exit(127);
    }
    close(inPipe[0]);
    inPipe[0] = -1;
    close(outPipe[1]);
    outPipe[1] = -1;
    close(errPipe[1]);
    errPipe[1] = -1;

    bool outOpen = true;
    bool errOpen = true;
    char buf[8192];
    while (outOpen || errOpen) {
        struct pollfd fds[2];
        fds[0].fd = outOpen ? outPipe[0] : -1;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        fds[1].fd = errOpen ? errPipe[0] : -1;
        fds[1].events = POLLIN;
        fds[1].revents = 0;
        int pr = poll(fds, 2, -1);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (outOpen && (fds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = read(outPipe[0], buf, sizeof buf);
            if (n > 0) {
                r.out.append(buf, static_cast<size_t>(n));
            } else if (n == 0 || errno != EINTR) {
                outOpen = false;
            }
        }
        if (errOpen && (fds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = read(errPipe[0], buf, sizeof buf);
            if (n > 0) {
                r.err.append(buf, static_cast<size_t>(n));
            } else if (n == 0 || errno != EINTR) {
                errOpen = false;
            }
        }
    }
    close(outPipe[0]);
    close(errPipe[0]);

    int status = 0;
    pid_t w;
    do {
        w = waitpid(pid, &status, 0);
    } while (w < 0 && errno == EINTR);
    if (w < 0) return r;
    r.ok = true;
    r.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return r;
}

// ---------------------------------------------------------------------------
// Diagnostics
// ---------------------------------------------------------------------------

void reportDiff(const std::string& label, const std::string& expected, const std::string& actual) {
    size_t n = std::min(expected.size(), actual.size());
    size_t i = 0;
    while (i < n && expected[i] == actual[i]) ++i;
    std::fprintf(stderr, "MISMATCH [%s]: first difference at byte %zu (expected %zu bytes, got %zu)\n",
                 label.c_str(), i, expected.size(), actual.size());
    auto hex = [](const std::string& s, size_t from, size_t count) {
        std::string out;
        char buf[4];
        for (size_t k = from; k < s.size() && k < from + count; ++k) {
            std::snprintf(buf, sizeof buf, "%02x ", static_cast<unsigned char>(s[k]));
            out += buf;
        }
        return out;
    };
    size_t from = i >= 8 ? i - 8 : 0;
    std::fprintf(stderr, "  expected: %s\n", hex(expected, from, 24).c_str());
    std::fprintf(stderr, "  actual  : %s\n", hex(actual, from, 24).c_str());
}

// ---------------------------------------------------------------------------
// Dynamic validation of the time/sleep/clock suffix
// ---------------------------------------------------------------------------

uint64_t hostNowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

bool readU64(const std::string& s, size_t& pos, uint64_t& out) {
    if (pos + 8 > s.size()) return false;
    out = 0;
    for (int i = 0; i < 8; ++i) out |= static_cast<uint64_t>(static_cast<unsigned char>(s[pos + i])) << (8 * i);
    pos += 8;
    return true;
}

double bitsToDouble(uint64_t bits) {
    double d;
    std::memcpy(&d, &bits, sizeof d);
    return d;
}

// Validates the 9-record time suffix emitted by Driver::emitTimeTests.
bool checkTimeSuffix(const std::string& suffix, uint64_t hostT0, uint64_t hostT1, std::string& err) {
    static const uint64_t kTags[9] = {1, 1, 1, 5, 5, 1, 1, 1, 1};
    uint64_t rec[18];
    size_t pos = 0;
    for (int i = 0; i < 18; ++i) {
        if (!readU64(suffix, pos, rec[i])) {
            err = "time suffix truncated (need 144 bytes, got " + std::to_string(suffix.size()) + ")";
            return false;
        }
    }
    if (pos != suffix.size()) {
        err = "time suffix has " + std::to_string(suffix.size() - pos) + " trailing byte(s)";
        return false;
    }
    for (int i = 0; i < 9; ++i) {
        if (rec[i * 2] != kTags[i]) {
            err = "unexpected record tag at index " + std::to_string(i) + " (got " +
                  std::to_string(rec[i * 2]) + ")";
            return false;
        }
    }
    const int64_t nowMs = static_cast<int64_t>(rec[1]);
    const uint64_t monoBefore = rec[3];
    const uint64_t monoAfter = rec[5];
    const double clockBefore = bitsToDouble(rec[7]);
    const double clockAfter = bitsToDouble(rec[9]);
    const uint64_t negBefore = rec[11];
    const uint64_t negAfter = rec[13];
    const uint64_t zeroBefore = rec[15];
    const uint64_t zeroAfter = rec[17];

    auto fail = [&](const std::string& msg) {
        err = msg;
        return false;
    };

    // now_ms: realtime epoch milliseconds, consistent with the host clock.
    if (nowMs < 1700000000000LL) {
        return fail("now_ms=" + std::to_string(nowMs) + " is not a plausible epoch-ms timestamp");
    }
    if (nowMs < static_cast<int64_t>(hostT0) - 3000 || nowMs > static_cast<int64_t>(hostT1) + 3000) {
        return fail("now_ms=" + std::to_string(nowMs) + " outside host window [" +
                    std::to_string(hostT0) + ", " + std::to_string(hostT1) + "] +/- 3000ms");
    }

    // monotonic_ms + sleep_ms(120).
    if (monoBefore == 0 || monoAfter < monoBefore) {
        return fail("monotonic_ms not positive/monotonic: before=" + std::to_string(monoBefore) +
                    " after=" + std::to_string(monoAfter));
    }
    const uint64_t sleep120 = monoAfter - monoBefore;
    if (sleep120 < 110 || sleep120 > 5000) {
        return fail("sleep_ms(120) took " + std::to_string(sleep120) + "ms (expected ~120ms)");
    }

    // h_rt_clock(): seconds since the first h_rt_clock() call, matching the
    // C++ reference clock_seconds() (first call returns ~0, later calls
    // measure monotonic elapsed time from that call).
    if (!std::isfinite(clockBefore) || !std::isfinite(clockAfter)) return fail("clock() returned non-finite");
    if (clockBefore < 0.0 || clockAfter < clockBefore) {
        return fail("clock() not non-negative/monotonic: before=" + std::to_string(clockBefore) +
                    " after=" + std::to_string(clockAfter));
    }
    if (clockBefore > 0.5) {
        return fail("clock() first call = " + std::to_string(clockBefore) +
                    "s (expected ~0: epoch must start at first call, not boot)");
    }
    const double clockDelta = clockAfter - clockBefore;
    if (clockDelta < 0.045 || clockDelta > 5.0) {
        return fail("clock() delta over sleep_ms(60) = " + std::to_string(clockDelta) + "s (expected ~0.06s)");
    }
    if (clockAfter > 1.0) {
        return fail("clock() after 60ms sleep = " + std::to_string(clockAfter) +
                    "s (expected < 1s: epoch must be the first call)");
    }

    // sleep_ms with non-positive arguments must return immediately.
    if (negAfter < negBefore) return fail("monotonic_ms went backwards around sleep_ms(-5)");
    if (negAfter - negBefore > 500) {
        return fail("sleep_ms(-5) took " + std::to_string(negAfter - negBefore) + "ms");
    }
    if (zeroAfter < zeroBefore) return fail("monotonic_ms went backwards around sleep_ms(0)");
    if (zeroAfter - zeroBefore > 500) {
        return fail("sleep_ms(0) took " + std::to_string(zeroAfter - zeroBefore) + "ms");
    }
    return true;
}

}  // namespace

int main() {
    umask(022);
    const pid_t pid = getpid();
    const std::string tmpDir = "/tmp/hydrogen_io_test_" + std::to_string(pid);
    const std::string elfPath = "/tmp/hydrogen_io_test_" + std::to_string(pid) + ".elf";
    const std::string initElfPath = "/tmp/hydrogen_io_test_init_" + std::to_string(pid) + ".elf";
    const std::string envPath = tmpDir + "/bin:/usr/bin:/bin";
    const std::string toolPath = tmpDir + "/bin/mytool";
    const bool unprivileged = (geteuid() != 0);

    // ---- prepare temp dir, script and permission-test files ----
    bool prepOk = (mkdir(tmpDir.c_str(), 0755) == 0) && (mkdir((tmpDir + "/bin").c_str(), 0755) == 0) &&
                  (mkdir((tmpDir + "/adir").c_str(), 0755) == 0) &&
                  writeFileHost(toolPath, kScriptContent) && (chmod(toolPath.c_str(), 0755) == 0) &&
                  writeFileHost(tmpDir + "/bin/plain", "printf 'plain:%s\\n' \"$1\"\n") &&
                  (chmod((tmpDir + "/bin/plain").c_str(), 0755) == 0) &&
                  writeFileHost(tmpDir + "/bin/plainexit", "echo bye\nexit 3\n") &&
                  (chmod((tmpDir + "/bin/plainexit").c_str(), 0755) == 0);
    if (prepOk && unprivileged) {
        const std::string ro = tmpDir + "/readonly.txt";
        const std::string nr = tmpDir + "/noread.txt";
        prepOk = writeFileHost(ro, "read only") && (chmod(ro.c_str(), 0444) == 0) && writeFileHost(nr, "secret") &&
                 (chmod(nr.c_str(), 0000) == 0);
    }
    if (!prepOk) {
        std::fprintf(stderr, "failed to prepare test directory %s: %s\n", tmpDir.c_str(), std::strerror(errno));
        return 2;
    }

    const std::string envPathActual = envPath;
    const std::vector<std::string> env = testEnv(tmpDir);
    const std::string stdinData = richStdin();

    BuiltElf mainElf;
    BuiltElf initElf;
    try {
        mainElf = buildMainElf(tmpDir, envPathActual, stdinData, unprivileged);
        initElf = buildInitEnvElf(envPathActual);
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "ELF build failed: %s\n", ex.what());
        return 2;
    }
    if (!writeElfFile(elfPath, mainElf.bytes) || !writeElfFile(initElfPath, initElf.bytes)) {
        std::fprintf(stderr, "failed to write test ELF files\n");
        return 2;
    }

    int failures = 0;

    // ---- run 1: full suite (rich stdin) ----
    {
        const uint64_t t0 = hostNowMs();
        RunResult rr = runElf(elfPath, {}, env, stdinData);
        const uint64_t t1 = hostNowMs();
        if (!rr.ok) {
            std::fprintf(stderr, "FAIL [full]: failed to run %s\n", elfPath.c_str());
            ++failures;
        } else if (rr.exitCode != 0) {
            std::fprintf(stderr, "FAIL [full]: ELF exited with %d; stderr=%s\n", rr.exitCode, rr.err.c_str());
            ++failures;
        } else {
            if (!rr.err.empty()) {
                std::fprintf(stderr, "note [full]: ELF wrote to stderr: %s\n", rr.err.c_str());
            }
            const std::string& exp = mainElf.exp.bytes;
            if (rr.out.size() < exp.size()) {
                reportDiff("full", exp, rr.out);
                ++failures;
            } else {
                const std::string prefix = rr.out.substr(0, exp.size());
                if (prefix != exp) {
                    reportDiff("full", exp, rr.out);
                    ++failures;
                }
                const std::string suffix = rr.out.substr(exp.size());
                std::string timeErr;
                if (!checkTimeSuffix(suffix, t0, t1, timeErr)) {
                    std::fprintf(stderr, "FAIL [time]: %s\n", timeErr.c_str());
                    ++failures;
                }
            }
        }
    }

    // write_file creation mode: 0666 & ~umask (matches std::ofstream/fopen).
    {
        const std::string modePath = tmpDir + "/mode.txt";
        struct stat st {};
        mode_t mask = umask(0);
        umask(mask);
        const mode_t want = static_cast<mode_t>(0666 & ~mask);
        if (stat(modePath.c_str(), &st) != 0) {
            std::fprintf(stderr, "FAIL [file mode]: stat %s failed: %s\n", modePath.c_str(),
                         std::strerror(errno));
            ++failures;
        } else if ((st.st_mode & 0777) != want) {
            std::fprintf(stderr, "FAIL [file mode]: got %04o expected %04o (umask %04o)\n",
                         st.st_mode & 0777, want, mask);
            ++failures;
        }
    }

    // ---- run 2..4: read_line-only modes ----
    struct LineMode {
        const char* name;
        std::string arg;
        std::string stdinData;
    };
    const std::vector<LineMode> lineModes = {
        {"empty-stdin", "empty", ""},
        {"nl-only", "nl", "\n"},
        {"two-lines-no-final-nl", "lf", "a\nb"},
    };
    for (const auto& m : lineModes) {
        RunResult rr = runElf(elfPath, {m.arg}, env, m.stdinData);
        Expected exp = expectedReadLine(m.stdinData);
        if (!rr.ok || rr.exitCode != 0) {
            std::fprintf(stderr, "FAIL [read_line %s]: run failed (exit=%d) stderr=%s\n", m.name, rr.exitCode,
                         rr.err.c_str());
            ++failures;
        } else if (rr.out != exp.bytes) {
            reportDiff(std::string("read_line ") + m.name, exp.bytes, rr.out);
            ++failures;
        }
    }

    // ---- run 4b: read_line with stdin redirected from a regular file ----
    {
        const std::string stdinPath = tmpDir + "/stdin.txt";
        const std::string fileStdin = "file-line-1\nfile-line-2\n";
        if (!writeFileHost(stdinPath, fileStdin)) {
            std::fprintf(stderr, "FAIL [read_line file]: cannot write %s\n", stdinPath.c_str());
            ++failures;
        } else {
            RunResult rr = runElf(elfPath, {"file"}, env, "", stdinPath);
            Expected exp = expectedReadLine(fileStdin);
            if (!rr.ok || rr.exitCode != 0) {
                std::fprintf(stderr, "FAIL [read_line file]: run failed (exit=%d) stderr=%s\n", rr.exitCode,
                             rr.err.c_str());
                ++failures;
            } else if (rr.out != exp.bytes) {
                reportDiff("read_line file", exp.bytes, rr.out);
                ++failures;
            }
            unlink(stdinPath.c_str());
        }
    }

    // ---- run 4c: empty environment + default PATH fallback ----
    {
        std::vector<std::string> emptyEnv;
        RunResult rr = runElf(elfPath, {"path"}, emptyEnv, "");
        if (!rr.ok || rr.exitCode != 0) {
            std::fprintf(stderr, "FAIL [nopath]: run failed (exit=%d) stderr=%s\n", rr.exitCode, rr.err.c_str());
            ++failures;
        } else if (rr.out != mainElf.nopathExp.bytes) {
            reportDiff("nopath", mainElf.nopathExp.bytes, rr.out);
            ++failures;
        }
    }

    // ---- run 5: alternative startup (h_rt_init_env with custom _start) ----
    {
        RunResult rr = runElf(initElfPath, {}, env, "");
        if (!rr.ok || rr.exitCode != 0) {
            std::fprintf(stderr, "FAIL [init_env]: run failed (exit=%d) stderr=%s\n", rr.exitCode, rr.err.c_str());
            ++failures;
        } else if (rr.out != initElf.exp.bytes) {
            reportDiff("init_env", initElf.exp.bytes, rr.out);
            ++failures;
        }
    }

    // ---- verify files on disk after the full run ----
    auto expectFile = [&](const std::string& label, const std::string& path, const std::string& expected) {
        std::string actual;
        if (!readFileHost(path, actual)) {
            std::fprintf(stderr, "FAIL [file %s]: cannot read %s\n", label.c_str(), path.c_str());
            ++failures;
            return;
        }
        if (actual != expected) {
            std::fprintf(stderr, "FAIL [file %s]: content mismatch (expected %zu bytes, got %zu)\n", label.c_str(),
                         expected.size(), actual.size());
            ++failures;
        }
    };
    expectFile("roundtrip", tmpDir + "/roundtrip.txt", kRoundContent);
    expectFile("empty", tmpDir + "/empty.txt", "");
    expectFile("long", tmpDir + "/long.txt", makeLongContent(50000));
    expectFile("nul", tmpDir + "/nul.txt", std::string("a\0b\0\xff\n", 6));
    expectFile("overwrite", tmpDir + "/overwrite.txt", "short");
    expectFile("mode", tmpDir + "/mode.txt", "mode");
    {
        struct stat st;
        if (stat((tmpDir + "/mode.txt").c_str(), &st) != 0) {
            std::fprintf(stderr, "FAIL [file mode]: stat failed\n");
            ++failures;
        } else if ((st.st_mode & 0777) != 0644) {
            std::fprintf(stderr, "FAIL [file mode]: expected 0644, got %04o\n", st.st_mode & 0777);
            ++failures;
        }
        if (access((tmpDir + "/missing.txt").c_str(), F_OK) == 0) {
            std::fprintf(stderr, "FAIL [file missing]: unexpected file created\n");
            ++failures;
        }
        if (access((tmpDir + "/nosuchdir").c_str(), F_OK) == 0) {
            std::fprintf(stderr, "FAIL [file baddir]: unexpected directory created\n");
            ++failures;
        }
        if (stat((tmpDir + "/adir").c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
            std::fprintf(stderr, "FAIL [file dir]: adir is no longer a directory\n");
            ++failures;
        }
    }

    // ---- cleanup ----
    if (failures == 0) {
        const char* files[] = {"/roundtrip.txt", "/empty.txt", "/long.txt", "/nul.txt", "/overwrite.txt",
                               "/mode.txt", "/readonly.txt", "/noread.txt", "/bin/mytool"};
        for (const char* f : files) unlink((tmpDir + f).c_str());
        rmdir((tmpDir + "/bin").c_str());
        rmdir((tmpDir + "/adir").c_str());
        rmdir(tmpDir.c_str());
        unlink(elfPath.c_str());
        unlink(initElfPath.c_str());
        std::printf("PASS: rt_io_test (env, read_line, files, exec, time/sleep/clock, empty-env/PATH, init_env)\n");
        return 0;
    }

    std::fprintf(stderr, "FAIL: %d failure(s)\n", failures);
    std::fprintf(stderr, "Diagnostic artifacts kept: %s, %s, %s\n", elfPath.c_str(), initElfPath.c_str(),
                 tmpDir.c_str());
    return 1;
}
