// Tests for src/native_rt_net.cpp: native AArch64 TCP runtime (no libc).
//
// Build / run:
//   g++ -std=gnu++20 -O1 -Wall -Wextra -Isrc tests/tools/rt_net_test.cpp
//       src/native_rt_net.cpp src/native_runtime.cpp src/arm64.cpp
//       -o /tmp/rt_net_test && /tmp/rt_net_test
//
// The test program is a normal C++ host process.  It generates several small
// AArch64 ELF executables (a64::Asm + emitNativeRuntime + emitNativeTcpRuntime)
// into /tmp/rt_net_test_<pid>/, runs them as child processes, and talks to
// them over ordinary POSIX sockets.  It covers:
//   * listen/accept/read/write/close echo round trips, including an empty
//     payload, a small payload, a >64 KiB payload, and a payload larger than
//     the 1 MiB tcp_read clamp (1 MiB + 12345 bytes);
//   * multiple reads/writes per connection and small maxBytes chunking;
//   * EOF -> Ok("") and tcp_read maxBytes == 0 / negative (both map to
//     4096, like runtime/h_runtime.hpp) / huge clamping;
//   * tcp_connect to 127.0.0.1 and "localhost", native write/read/close;
//   * connection refused, invalid host, invalid port;
//   * bind on an occupied port -> Err("bind: Address already in use");
//   * write to a peer-closed connection returns Err and does not die from
//     SIGPIPE (the child resets SIGPIPE to SIG_DFL before exec, so a missing
//     MSG_NOSIGNAL would show up as signal 13);
//   * SO_REUSEADDR: active-close a connection then immediately re-listen on the
//     same port;
//   * invalid descriptors / ports / bad accept/read/write/close paths and
//     Result tag/payload layout checks.
//   * IPv6 client connect: "::1", "[::1]", full-form "0:0:...:1", IPv4-mapped
//     "::FFFF:127.0.0.1", and "localhost"/"LOCALHOST." falling back from
//     127.0.0.1 to ::1 when only an IPv6 listener exists; invalid IPv6
//     literals and a refused IPv6 port report the expected errors;
//   * /etc/hosts: non-localhost IPv6 (::1) and IPv4 (127.x) aliases resolve
//     and connect without issuing any DNS query, including an uppercase
//     hostname;
//   * in-process mock DNS server (random high UDP port, TCP on the same port)
//     injected via H_RESOLV_CONF=<temp file> + H_DNS_PORT: A, AAAA, IPv4 and
//     IPv6 nameserver entries, multi-nameserver fallback, CNAME with
//     compression pointers and a two-hop CNAME chain, case/trailing-dot
//     normalization, wrong-ID datagram rejection, TC -> DNS-over-TCP
//     fallback, CNAME loop, compression-pointer self-loop, out-of-bounds
//     pointer, truncated answer, NXDOMAIN, 1 s timeout retries, no-nameserver
//     and missing-resolv.conf failures.
//
// All sockets are on loopback with kernel-assigned ephemeral ports; the host
// process ignores SIGPIPE, resets it to SIG_DFL in children, and cleans up
// child processes, sockets, and the temporary directory (RAII) on success and
// failure.  No root privileges are required.

#include "arm64.hpp"
#include "native_rt_net.hpp"
#include "native_runtime.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

extern "C" char** environ;

namespace {

using namespace a64;

// Environment overrides applied to a child process (replace or append).
using EnvPairs = std::vector<std::pair<std::string, std::string>>;

// ---------------------------------------------------------------------------
// Minimal test harness
// ---------------------------------------------------------------------------

struct TestFailure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

[[noreturn]] void fail(const std::string& msg) { throw TestFailure(msg); }

long long gChecks = 0;

void check(bool cond, const std::string& msg) {
    ++gChecks;
    if (!cond) fail(msg);
}

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void sleepMs(int ms) {
    struct timespec ts {};
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = static_cast<long>((ms % 1000) * 1000000L);
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

void setNonBlocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
        fail("fcntl(O_NONBLOCK) failed: " + std::string(std::strerror(errno)));
    }
}

bool startsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

// Pattern matcher: '#' matches one or more decimal digits; every other
// character matches literally.  Used for output lines containing file
// descriptors or byte counts.
bool matchPattern(const std::string& actual, const std::string& pattern) {
    size_t i = 0;
    size_t j = 0;
    while (i < pattern.size() && j < actual.size()) {
        if (pattern[i] == '#') {
            size_t start = j;
            while (j < actual.size() && actual[j] >= '0' && actual[j] <= '9') ++j;
            if (j == start) return false;
            ++i;
        } else {
            if (pattern[i] != actual[j]) return false;
            ++i;
            ++j;
        }
    }
    return i == pattern.size() && j == actual.size();
}

std::string describeHex(const std::string& s) {
    static const char* digits = "0123456789abcdef";
    std::string r;
    for (unsigned char c : s) {
        r.push_back(digits[c >> 4]);
        r.push_back(digits[c & 15]);
        r.push_back(' ');
    }
    return r;
}

std::string describeOutput(const std::string& out) {
    static const char* digits = "0123456789abcdef";
    std::string s;
    s.reserve(out.size());
    for (unsigned char c : out) {
        if (c == '\n') s += "\\n";
        else if (c == '\r') s += "\\r";
        else if (c == '\t') s += "\\t";
        else if (c >= 0x20 && c < 0x7f) s.push_back(static_cast<char>(c));
        else { s += "\\x"; s.push_back(digits[c >> 4]); s.push_back(digits[c & 15]); }
    }
    return s;
}

// ---------------------------------------------------------------------------
// Temporary directory & ELF writing
// ---------------------------------------------------------------------------

struct TempDir {
    std::string path;
    TempDir() {
        path = "/tmp/rt_net_test_" + std::to_string(static_cast<long>(getpid()));
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        if (!std::filesystem::create_directories(path, ec) || ec) {
            fail("cannot create temp dir " + path + ": " + ec.message());
        }
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

std::string writeElf(const TempDir& dir, const std::string& name, const std::vector<uint8_t>& bytes) {
    std::string path = dir.path + "/" + name;
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) fail("cannot create " + path + ": " + std::string(std::strerror(errno)));
    size_t w = fwrite(bytes.data(), 1, bytes.size(), f);
    if (fclose(f) != 0) fail("fclose failed for " + path);
    if (w != bytes.size()) fail("short write for " + path);
    if (chmod(path.c_str(), 0755) != 0) fail("chmod failed for " + path);
    return path;
}

// ---------------------------------------------------------------------------
// AArch64 test program builder
// ---------------------------------------------------------------------------

void testSaveRegs(Asm& a, std::initializer_list<int> regs) {
    a.stpPre(X29, X30, SP, -16);
    auto it = regs.begin();
    while (it != regs.end()) {
        int r1 = *it++;
        int r2 = (it != regs.end()) ? *it++ : XZR;
        a.stpPre(r1, r2, SP, -16);
    }
}

void testRestoreRegs(Asm& a, std::initializer_list<int> regs) {
    std::vector<int> v(regs.begin(), regs.end());
    size_t n = v.size();
    if (n % 2 == 1) {
        a.ldpPost(v[n - 1], XZR, SP, 16);
        --n;
    }
    for (size_t i = n; i >= 2; i -= 2) a.ldpPost(v[i - 2], v[i - 1], SP, 16);
    a.ldpPost(X29, X30, SP, 16);
}

struct TestProg {
    Asm a;
    std::string sNl;
    std::string sEq;
    std::string sOk;
    std::string sBadUnit;
    std::string sOkColon;
    std::string sOkLen;
    std::string sErr;
    std::string sBadTag;
    std::string sEmpty;

    TestProg() {
        (void)emitNativeRuntime(a);
        emitNativeTcpRuntime(a);
        sNl = addStr("t_s_nl", "\n");
        sEq = addStr("t_s_eq", "=");
        sOk = addStr("t_s_ok", "ok");
        sBadUnit = addStr("t_s_badunit", "bad_unit:");
        sOkColon = addStr("t_s_okcolon", "ok:");
        sOkLen = addStr("t_s_oklen", "ok:len=");
        sErr = addStr("t_s_err", "err:");
        sBadTag = addStr("t_s_badtag", "bad_tag:");
        sEmpty = addStr("t_s_empty", "");
        emitPrintHelpers();
    }

    // Static H String with an explicit data label (u64 len + bytes + NUL).
    std::string addStr(const std::string& label, const std::string& s) {
        a.dataAlign(8);
        a.dataBind(label);
        uint64_t len = s.size();
        a.dataDword(static_cast<uint32_t>(len & 0xFFFFFFFFu));
        a.dataDword(static_cast<uint32_t>(len >> 32));
        for (unsigned char c : s) a.data.push_back(c);
        a.data.push_back(0);
        return label;
    }

    void hstr(int reg, const std::string& label) {
        a.movAbs(reg, label);
        a.addi(reg, reg, 8);
    }

    void emitExit(int code) {
        a.movz(X0, code);
        a.bl("h_rt_exit");
    }

    // Test-only output helpers:
    //   t_print_result(x0=Result block, x1=name H string, x2=kind)
    //       kind 0 = Unit  -> "name=ok" (and payload must be 0) or
    //                         "name=bad_unit:<payload>"
    //       kind 1 = Int   -> "name=ok:<value>" or "name=err:<message>"
    //       kind 2 = String-> "name=ok:len=<len>" or "name=err:<message>"
    //   t_print_str(x0=name, x1=H string)   -> "name=<bytes>\n"
    //   t_print_int(x0=name, x1=value)      -> "name=<value>\n"
    //   t_checksum(x0=H string) -> x0=sum of byte values
    void emitPrintHelpers() {
        // t_print_result
        a.bind("t_print_result");
        testSaveRegs(a, {X19, X20, X21});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X21, X2);
        a.mov(X0, X20);
        a.bl("h_rt_print_str");
        hstr(X0, sEq);
        a.bl("h_rt_print_str");
        a.ldr(X9, X19, 0);
        std::string isErr = a.newLabel("tpr_err");
        std::string notUnit = a.newLabel("tpr_notunit");
        std::string isStr = a.newLabel("tpr_isstr");
        std::string badUnit = a.newLabel("tpr_badunit");
        std::string done = a.newLabel("tpr_done");
        a.cbnz(X9, isErr);
        a.ldr(X20, X19, 8);
        a.cmpi(X21, 0);
        a.bcond(NE, notUnit);
        a.cbnz(X20, badUnit);
        hstr(X0, sOk);
        a.bl("h_rt_print_str");
        a.b(done);
        a.bind(badUnit);
        hstr(X0, sBadUnit);
        a.bl("h_rt_print_str");
        a.mov(X0, X20);
        a.bl("h_rt_print_int");
        a.b(done);
        a.bind(notUnit);
        a.cmpi(X21, 1);
        a.bcond(NE, isStr);
        hstr(X0, sOkColon);
        a.bl("h_rt_print_str");
        a.mov(X0, X20);
        a.bl("h_rt_print_int");
        a.b(done);
        a.bind(isStr);
        hstr(X0, sOkLen);
        a.bl("h_rt_print_str");
        a.ldur(X0, X20, -8);
        a.bl("h_rt_print_int");
        a.b(done);
        a.bind(isErr);
        // Err tag must be exactly 1; anything else prints "bad_tag:<tag>".
        a.ldr(X20, X19, 0);
        a.cmpi(X20, 1);
        std::string tagOk = a.newLabel("tpr_tagok");
        a.bcond(EQ, tagOk);
        hstr(X0, sBadTag);
        a.bl("h_rt_print_str");
        a.mov(X0, X20);
        a.bl("h_rt_print_int");
        a.b(done);
        a.bind(tagOk);
        hstr(X0, sErr);
        a.bl("h_rt_print_str");
        a.ldr(X0, X19, 8);
        a.bl("h_rt_print_str");
        a.bind(done);
        hstr(X0, sNl);
        a.bl("h_rt_print_str");
        testRestoreRegs(a, {X19, X20, X21});
        a.ret();

        // t_print_str
        a.bind("t_print_str");
        testSaveRegs(a, {X19, X20});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X0, X19);
        a.bl("h_rt_print_str");
        hstr(X0, sEq);
        a.bl("h_rt_print_str");
        a.mov(X0, X20);
        a.bl("h_rt_print_str");
        hstr(X0, sNl);
        a.bl("h_rt_print_str");
        testRestoreRegs(a, {X19, X20});
        a.ret();

        // t_print_int
        a.bind("t_print_int");
        testSaveRegs(a, {X19, X20});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X0, X19);
        a.bl("h_rt_print_str");
        hstr(X0, sEq);
        a.bl("h_rt_print_str");
        a.mov(X0, X20);
        a.bl("h_rt_print_int");
        hstr(X0, sNl);
        a.bl("h_rt_print_str");
        testRestoreRegs(a, {X19, X20});
        a.ret();

        // t_checksum (leaf, uses call-clobbered registers only)
        a.bind("t_checksum");
        a.ldur(X1, X0, -8);
        a.movz(X2, 0);
        a.movz(X3, 0);
        std::string loop = a.newLabel("tck_loop");
        std::string ckDone = a.newLabel("tck_done");
        a.bind(loop);
        a.cmp(X2, X1);
        a.bcond(GE, ckDone);
        a.add(X4, X0, X2);
        a.ldrb(X5, X4, 0);
        a.add(X3, X3, X5);
        a.addi(X2, X2, 1);
        a.b(loop);
        a.bind(ckDone);
        a.mov(X0, X3);
        a.ret();
    }

    void beginMain() { a.bind("h_main"); }

    std::vector<uint8_t> finish() {
        emitNativeStart(a);
        auto img = a.buildElf("_start");
        return img.bytes;
    }

    // Emits args, calls a runtime entry (whose result is in X0), and prints
    // "name=..." via t_print_result.
    template <typename Fn>
    void probe(const std::string& name, int kind, Fn&& emitArgs) {
        std::string lbl = addStr("t_n_" + name, name);
        emitArgs();
        hstr(X1, lbl);
        a.movz(X2, kind);
        a.bl("t_print_result");
    }

    // Like probe(), but preserves the result block pointer in keepReg (a
    // callee-saved register such as X24) so the caller can branch on the tag.
    template <typename Fn>
    void probeSave(const std::string& name, int kind, int keepReg, Fn&& emitArgs) {
        std::string lbl = addStr("t_n_" + name, name);
        emitArgs();
        a.mov(keepReg, X0);
        hstr(X1, lbl);
        a.movz(X2, kind);
        a.mov(X0, keepReg);
        a.bl("t_print_result");
    }
};

// ---------------------------------------------------------------------------
// Generated test programs
// ---------------------------------------------------------------------------

// Echo server: listen(port); accept N connections; for each connection read
// chunks (maxRead bytes) and echo them until EOF, then write an empty string
// (Ok(Unit) check), close the connection; finally close the listener.
// Output: listen=..., accept=..., read=..., write=..., write_empty=...,
//         close=..., close_listener=...
std::vector<uint8_t> buildEchoServer(uint64_t port, uint64_t maxRead, uint64_t conns) {
    TestProg p;
    auto& a = p.a;
    p.beginMain();

    a.movImm(X0, port);
    a.bl("h_rt_tcp_listen");
    p.probeSave("listen", 1, X24, [] {});
    std::string listenOk = a.newLabel("srv_listenok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, listenOk);
    p.emitExit(2);
    a.bind(listenOk);
    a.ldr(X19, X24, 8);  // listener fd

    a.movImm(X20, conns);
    std::string connLoop = a.newLabel("srv_connloop");
    std::string allDone = a.newLabel("srv_alldone");
    a.bind(connLoop);
    a.cbz(X20, allDone);

    a.mov(X0, X19);
    a.bl("h_rt_tcp_accept");
    p.probeSave("accept", 1, X24, [] {});
    std::string acceptOk = a.newLabel("srv_acceptok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, acceptOk);
    p.emitExit(3);
    a.bind(acceptOk);
    a.ldr(X21, X24, 8);  // connection fd

    std::string echoLoop = a.newLabel("srv_echoloop");
    std::string echoDone = a.newLabel("srv_echodone");
    std::string haveData = a.newLabel("srv_havedata");
    a.bind(echoLoop);
    a.mov(X0, X21);
    a.movImm(X1, maxRead);
    a.bl("h_rt_tcp_read");
    p.probeSave("read", 2, X24, [] {});
    std::string readOk = a.newLabel("srv_readok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, readOk);
    p.emitExit(4);
    a.bind(readOk);
    a.ldr(X22, X24, 8);      // payload string
    a.ldur(X23, X22, -8);    // payload length
    a.cbnz(X23, haveData);
    a.b(echoDone);
    a.bind(haveData);
    a.mov(X0, X21);
    a.mov(X1, X22);
    a.bl("h_rt_tcp_write");
    p.probeSave("write", 0, X24, [] {});
    std::string writeOk = a.newLabel("srv_writeok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, writeOk);
    p.emitExit(5);
    a.bind(writeOk);
    a.b(echoLoop);

    a.bind(echoDone);
    // Empty-string write on a live connection must return Ok(Unit).
    a.mov(X0, X21);
    p.hstr(X1, p.sEmpty);
    a.bl("h_rt_tcp_write");
    p.probeSave("write_empty", 0, X24, [] {});
    std::string emptyOk = a.newLabel("srv_emptyok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, emptyOk);
    p.emitExit(6);
    a.bind(emptyOk);

    a.mov(X0, X21);
    a.bl("h_rt_tcp_close");
    p.probeSave("close", 0, X24, [] {});
    std::string closeOk = a.newLabel("srv_closeok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, closeOk);
    p.emitExit(7);
    a.bind(closeOk);
    a.subi(X20, X20, 1);
    a.b(connLoop);

    a.bind(allDone);
    a.mov(X0, X19);
    a.bl("h_rt_tcp_close");
    p.probeSave("close_listener", 0, X24, [] {});
    std::string lcloseOk = a.newLabel("srv_lcloseok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, lcloseOk);
    p.emitExit(8);
    a.bind(lcloseOk);
    p.emitExit(0);
    return p.finish();
}

// Native TCP client: connect(host, port), write "hello-native\n", read until
// EOF accumulating total length and byte sum, print totals, close.
// Output: connect=..., write=..., read=..., total_len=..., total_sum=...,
//         close=...
std::vector<uint8_t> buildNativeClient(const std::string& host, uint64_t port) {
    TestProg p;
    auto& a = p.a;
    p.beginMain();
    std::string hostLbl = p.addStr("t_client_host", host);
    std::string helloLbl = p.addStr("t_client_hello", "hello-native\n");
    std::string totalLenLbl = p.addStr("t_n_total_len", "total_len");
    std::string totalSumLbl = p.addStr("t_n_total_sum", "total_sum");

    p.hstr(X0, hostLbl);
    a.movImm(X1, port);
    a.bl("h_rt_tcp_connect");
    p.probeSave("connect", 1, X24, [] {});
    std::string connOk = a.newLabel("cli_connok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, connOk);
    p.emitExit(2);
    a.bind(connOk);
    a.ldr(X19, X24, 8);  // fd

    a.mov(X0, X19);
    p.hstr(X1, helloLbl);
    a.bl("h_rt_tcp_write");
    p.probeSave("write", 0, X24, [] {});
    std::string writeOk = a.newLabel("cli_writeok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, writeOk);
    p.emitExit(3);
    a.bind(writeOk);

    a.movz(X20, 0);  // total length
    a.movz(X21, 0);  // total byte sum
    std::string readLoop = a.newLabel("cli_readloop");
    std::string readDone = a.newLabel("cli_readdone");
    std::string readOk = a.newLabel("cli_readok");
    std::string haveData = a.newLabel("cli_havedata");
    a.bind(readLoop);
    a.mov(X0, X19);
    a.movz(X1, 4096);
    a.bl("h_rt_tcp_read");
    p.probeSave("read", 2, X24, [] {});
    a.ldr(X9, X24, 0);
    a.cbz(X9, readOk);
    p.emitExit(4);
    a.bind(readOk);
    a.ldr(X22, X24, 8);
    a.ldur(X23, X22, -8);
    a.cbnz(X23, haveData);
    a.b(readDone);
    a.bind(haveData);
    a.add(X20, X20, X23);
    a.mov(X0, X22);
    a.bl("t_checksum");
    a.add(X21, X21, X0);
    a.b(readLoop);

    a.bind(readDone);
    p.hstr(X0, totalLenLbl);
    a.mov(X1, X20);
    a.bl("t_print_int");
    p.hstr(X0, totalSumLbl);
    a.mov(X1, X21);
    a.bl("t_print_int");

    a.mov(X0, X19);
    a.bl("h_rt_tcp_close");
    p.probeSave("close", 0, X24, [] {});
    std::string closeOk = a.newLabel("cli_closeok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, closeOk);
    p.emitExit(5);
    a.bind(closeOk);
    p.emitExit(0);
    return p.finish();
}

// Socket-error probe for calls that do not need a live peer.  occupiedPort is
// held by a host listener; refusedPort is a freshly closed ephemeral port.
std::vector<uint8_t> buildMiscProbe(uint64_t occupiedPort, uint64_t refusedPort) {
    TestProg p;
    auto& a = p.a;
    p.beginMain();

    p.probe("listen_neg", 1, [&] {
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.bl("h_rt_tcp_listen");
    });
    p.probe("listen_big", 1, [&] {
        a.movImm(X0, 65536);
        a.bl("h_rt_tcp_listen");
    });
    p.probe("accept_bad", 1, [&] {
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.bl("h_rt_tcp_accept");
    });
    p.probe("read_bad", 2, [&] {
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.movz(X1, 10);
        a.bl("h_rt_tcp_read");
    });
    {
        std::string xLbl = p.addStr("t_x", "x");
        p.probe("write_bad", 0, [&] {
            a.movImm(X0, static_cast<uint64_t>(-1));
            p.hstr(X1, xLbl);
            a.bl("h_rt_tcp_write");
        });
    }
    p.probe("close_bad", 0, [&] {
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.bl("h_rt_tcp_close");
    });

    auto connectProbe = [&](const std::string& name, const std::string& host, int64_t port) {
        std::string hLbl = p.addStr("t_h_" + name, host);
        p.probe(name, 1, [&] {
            p.hstr(X0, hLbl);
            a.movImm(X1, static_cast<uint64_t>(port));
            a.bl("h_rt_tcp_connect");
        });
    };
    connectProbe("host_bad", "not-an-ip", 80);
    connectProbe("host_bad2", "127.0.0.999", 80);
    connectProbe("host_bad3", "1.2.3", 80);
    connectProbe("host_bad4", "", 80);
    connectProbe("host_bad5", "127.0.0.1 ", 80);
    connectProbe("port_bad", "127.0.0.1", 70000);
    connectProbe("port_bad2", "127.0.0.1", -1);

    // Bind on the port already held by a host listener.
    p.probe("bind_occupied", 1, [&] {
        a.movImm(X0, occupiedPort);
        a.bl("h_rt_tcp_listen");
    });
    connectProbe("conn_refused", "127.0.0.1", static_cast<int64_t>(refusedPort));

    // tcp_listen(0): kernel-assigned port; close it; close it again (EBADF).
    a.movz(X0, 0);
    a.bl("h_rt_tcp_listen");
    p.probeSave("listen_zero", 1, X24, [] {});
    a.ldr(X25, X24, 8);
    p.probe("close_zero", 0, [&] {
        a.mov(X0, X25);
        a.bl("h_rt_tcp_close");
    });
    p.probe("close_zero_again", 0, [&] {
        a.mov(X0, X25);
        a.bl("h_rt_tcp_close");
    });

    // Empty tcp_write returns Ok(Unit) before touching the fd.
    p.probe("write_empty", 0, [&] {
        a.movImm(X0, static_cast<uint64_t>(-1));
        p.hstr(X1, p.sEmpty);
        a.bl("h_rt_tcp_write");
    });
    // tcp_read clamp: 0 / negative -> 4096 (a real recvfrom on fd -1 fails
    // EBADF); 1<<55 -> clamp to 1 MiB, allocate the buffer, then recvfrom on
    // fd -1 fails EBADF.
    p.probe("read_zero_badfd", 2, [&] {
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.movz(X1, 0);
        a.bl("h_rt_tcp_read");
    });
    p.probe("read_neg_badfd", 2, [&] {
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.movImm(X1, static_cast<uint64_t>(-5));
        a.bl("h_rt_tcp_read");
    });
    p.probe("read_huge_badfd", 2, [&] {
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.movImm(X1, 1ULL << 55);
        a.bl("h_rt_tcp_read");
    });

    p.emitExit(0);
    return p.finish();
}

// EOF then write-to-closed-peer probe: accept, read "hi", read EOF, then loop
// tcp_write("x") until it returns Err.  A missing MSG_NOSIGNAL would deliver
// SIGPIPE and kill this process (exit signal 13) instead of printing write=err.
std::vector<uint8_t> buildWriteProbe(uint64_t port) {
    TestProg p;
    auto& a = p.a;
    p.beginMain();
    std::string xLbl = p.addStr("t_wp_x", "x");
    std::string attemptsLbl = p.addStr("t_n_write_noerr", "write_noerr");

    a.movImm(X0, port);
    a.bl("h_rt_tcp_listen");
    p.probeSave("listen", 1, X24, [] {});
    std::string listenOk = a.newLabel("wp_listenok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, listenOk);
    p.emitExit(2);
    a.bind(listenOk);
    a.ldr(X19, X24, 8);

    a.mov(X0, X19);
    a.bl("h_rt_tcp_accept");
    p.probeSave("accept", 1, X24, [] {});
    std::string acceptOk = a.newLabel("wp_acceptok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, acceptOk);
    p.emitExit(3);
    a.bind(acceptOk);
    a.ldr(X20, X24, 8);  // conn fd

    a.mov(X0, X20);
    a.movz(X1, 64);
    a.bl("h_rt_tcp_read");
    p.probeSave("read1", 2, X24, [] {});
    std::string read1Ok = a.newLabel("wp_read1ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, read1Ok);
    p.emitExit(4);
    a.bind(read1Ok);

    a.mov(X0, X20);
    a.movz(X1, 64);
    a.bl("h_rt_tcp_read");
    p.probeSave("eof", 2, X24, [] {});
    std::string eofOk = a.newLabel("wp_eofok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, eofOk);
    p.emitExit(5);
    a.bind(eofOk);

    // Loop writes until Err.  The peer is fully closed, so after at most a
    // couple of sends the kernel answers with RST and sendto fails with EPIPE
    // or ECONNRESET; MSG_NOSIGNAL keeps the process alive.
    a.movz(X21, 0);  // attempt counter
    std::string writeLoop = a.newLabel("wp_writeloop");
    std::string writeErr = a.newLabel("wp_writeerr");
    std::string delayLoop = a.newLabel("wp_delay");
    std::string noErr = a.newLabel("wp_noerr");
    a.bind(writeLoop);
    a.mov(X0, X20);
    p.hstr(X1, xLbl);
    a.bl("h_rt_tcp_write");
    a.ldr(X9, X0, 0);
    a.cbnz(X9, writeErr);
    a.addi(X21, X21, 1);
    a.movImm(X22, 50000);
    a.bind(delayLoop);
    a.subi(X22, X22, 1);
    a.cbnz(X22, delayLoop);
    a.movImm(X9, 500);
    a.cmp(X21, X9);
    a.bcond(LT, writeLoop);
    a.b(noErr);

    a.bind(noErr);
    p.hstr(X0, attemptsLbl);
    a.mov(X1, X21);
    a.bl("t_print_int");
    p.emitExit(10);

    a.bind(writeErr);
    // X0 still points at the Err result block.
    p.probe("write", 0, [] {});
    p.emitExit(0);
    return p.finish();
}

// SO_REUSEADDR probe: listen, accept conn1, read "x", write "y", then actively
// close conn1 (the server sends the first FIN, so the server's local port is
// left in TIME_WAIT).  Close the listener and immediately re-listen on the
// same port: both the old listener and the accepted socket inherited
// SO_REUSEADDR, so the bind succeeds; without SO_REUSEADDR it would fail with
// EADDRINUSE.  Then accept conn2, read "z", write "second", close.
std::vector<uint8_t> buildReuseProbe(uint64_t port) {
    TestProg p;
    auto& a = p.a;
    p.beginMain();
    std::string xLbl = p.addStr("t_rp_x", "x");
    std::string yLbl = p.addStr("t_rp_y", "y");
    std::string zLbl = p.addStr("t_rp_z", "z");
    std::string secondLbl = p.addStr("t_rp_second", "second");

    // listen #1
    a.movImm(X0, port);
    a.bl("h_rt_tcp_listen");
    p.probeSave("listen1", 1, X24, [] {});
    std::string l1Ok = a.newLabel("rp_l1ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, l1Ok);
    p.emitExit(2);
    a.bind(l1Ok);
    a.ldr(X19, X24, 8);  // listener #1

    // accept #1
    a.mov(X0, X19);
    a.bl("h_rt_tcp_accept");
    p.probeSave("accept1", 1, X24, [] {});
    std::string a1Ok = a.newLabel("rp_a1ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, a1Ok);
    p.emitExit(3);
    a.bind(a1Ok);
    a.ldr(X20, X24, 8);  // conn #1

    // read "x" (the host does not half-close; this is a single data read)
    a.mov(X0, X20);
    a.movz(X1, 64);
    a.bl("h_rt_tcp_read");
    p.probeSave("read1", 2, X24, [] {});
    std::string r1Ok = a.newLabel("rp_r1ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, r1Ok);
    p.emitExit(4);
    a.bind(r1Ok);

    // write "y", then actively close conn #1 (FIRST FIN -> server TIME_WAIT)
    a.mov(X0, X20);
    p.hstr(X1, yLbl);
    a.bl("h_rt_tcp_write");
    p.probeSave("write1", 0, X24, [] {});
    std::string w1Ok = a.newLabel("rp_w1ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, w1Ok);
    p.emitExit(5);
    a.bind(w1Ok);

    a.mov(X0, X20);
    a.bl("h_rt_tcp_close");
    p.probeSave("close1", 0, X24, [] {});
    std::string c1Ok = a.newLabel("rp_c1ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, c1Ok);
    p.emitExit(6);
    a.bind(c1Ok);

    a.mov(X0, X19);
    a.bl("h_rt_tcp_close");
    p.probeSave("close_listener1", 0, X24, [] {});
    std::string cl1Ok = a.newLabel("rp_cl1ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, cl1Ok);
    p.emitExit(7);
    a.bind(cl1Ok);

    // listen #2 on the same port (SO_REUSEADDR must allow this)
    a.movImm(X0, port);
    a.bl("h_rt_tcp_listen");
    p.probeSave("listen2", 1, X24, [] {});
    std::string l2Ok = a.newLabel("rp_l2ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, l2Ok);
    p.emitExit(8);
    a.bind(l2Ok);
    a.ldr(X19, X24, 8);  // listener #2

    // accept #2
    a.mov(X0, X19);
    a.bl("h_rt_tcp_accept");
    p.probeSave("accept2", 1, X24, [] {});
    std::string a2Ok = a.newLabel("rp_a2ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, a2Ok);
    p.emitExit(9);
    a.bind(a2Ok);
    a.ldr(X20, X24, 8);  // conn #2

    // read "z", write "second", close
    a.mov(X0, X20);
    a.movz(X1, 64);
    a.bl("h_rt_tcp_read");
    p.probeSave("read2", 2, X24, [] {});
    std::string r2Ok = a.newLabel("rp_r2ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, r2Ok);
    p.emitExit(10);
    a.bind(r2Ok);

    a.mov(X0, X20);
    p.hstr(X1, secondLbl);
    a.bl("h_rt_tcp_write");
    p.probeSave("write2", 0, X24, [] {});
    std::string w2Ok = a.newLabel("rp_w2ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, w2Ok);
    p.emitExit(11);
    a.bind(w2Ok);

    a.mov(X0, X20);
    a.bl("h_rt_tcp_close");
    p.probeSave("close2", 0, X24, [] {});
    std::string c2Ok = a.newLabel("rp_c2ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, c2Ok);
    p.emitExit(12);
    a.bind(c2Ok);

    a.mov(X0, X19);
    a.bl("h_rt_tcp_close");
    p.probeSave("close_listener2", 0, X24, [] {});
    std::string cl2Ok = a.newLabel("rp_cl2ok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, cl2Ok);
    p.emitExit(13);
    a.bind(cl2Ok);

    p.emitExit(0);
    return p.finish();
}

// tcp_read maxBytes probe: matches the C++ reference, which maps maxBytes
// <= 0 to 4096.  A read with maxBytes 0 / -5 must actually read data (not
// return Ok("")), and a single read must never return more than 4096 bytes.
// A huge maxBytes (1<<55) must clamp to 1 MiB and read the data instead of
// panicking/OOMing.  Host flow: send "abc" -> expect "abc" echoed -> "def" ->
// "def" -> "ghij" -> "ghij" -> "klm" -> "klm" -> send a 10000-byte pattern
// and half-close; the native side reads it in a loop alternating maxBytes 0
// and -5, echoing every chunk and reporting each chunk length, then the total
// and chunk count.
std::vector<uint8_t> buildReadZeroProbe(uint64_t port) {
    TestProg p;
    auto& a = p.a;
    p.beginMain();

    a.movImm(X0, port);
    a.bl("h_rt_tcp_listen");
    p.probeSave("listen", 1, X24, [] {});
    std::string listenOk = a.newLabel("rz_listenok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, listenOk);
    p.emitExit(2);
    a.bind(listenOk);
    a.ldr(X19, X24, 8);

    a.mov(X0, X19);
    a.bl("h_rt_tcp_accept");
    p.probeSave("accept", 1, X24, [] {});
    std::string acceptOk = a.newLabel("rz_acceptok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, acceptOk);
    p.emitExit(3);
    a.bind(acceptOk);
    a.ldr(X20, X24, 8);  // conn fd

    auto readCheck = [&](const std::string& name, uint64_t maxBytes) {
        p.probeSave(name, 2, X24, [&] {
            a.mov(X0, X20);
            a.movImm(X1, maxBytes);
            a.bl("h_rt_tcp_read");
        });
        std::string ok = a.newLabel("rz_" + name + "_ok");
        a.ldr(X9, X24, 0);
        a.cbz(X9, ok);
        p.emitExit(4);
        a.bind(ok);
    };
    auto writeBack = [&](const std::string& name) {
        std::string lbl = p.addStr("t_n_" + name, name);
        a.ldr(X21, X24, 8);
        a.mov(X0, X20);
        a.mov(X1, X21);
        a.bl("h_rt_tcp_write");
        std::string ok = a.newLabel("rz_" + name + "_ok");
        a.mov(X24, X0);
        p.hstr(X1, lbl);
        a.movz(X2, 0);
        a.mov(X0, X24);
        a.bl("t_print_result");
        a.ldr(X9, X24, 0);
        a.cbz(X9, ok);
        p.emitExit(5);
        a.bind(ok);
    };

    // Small sequential phase: each read gets a short chunk that was sent
    // before it, so maxBytes 0 / -5 / 10 / (1<<55) all return it.
    readCheck("read0", 0);
    writeBack("writeabc");
    readCheck("readneg", static_cast<uint64_t>(-5));
    writeBack("writedef");
    readCheck("readabc", 10);
    writeBack("writeghij");
    readCheck("readhuge", 1ULL << 55);
    writeBack("writeklm");

    // Large phase: alternate maxBytes 0 and -5; every chunk must be <= 4096
    // bytes (if <= 0 were clamped to a larger value, a single read of the
    // queued 10000-byte payload could exceed 4096).
    const std::string totalName = "t_n_bigtotal";
    const std::string chunksName = "t_n_bigchunks";
    p.addStr(totalName, "big_total");
    p.addStr(chunksName, "big_chunks");
    a.movz(X26, 0);  // total bytes
    a.movz(X27, 0);  // chunks
    a.movz(X28, 0);  // parity: 0 -> maxBytes 0, 1 -> maxBytes -5
    std::string bigLoop = a.newLabel("rz_bigloop");
    std::string bigDone = a.newLabel("rz_bigdone");
    std::string bigOdd = a.newLabel("rz_bigodd");
    std::string bigHave = a.newLabel("rz_bighave");
    std::string bigCheck = a.newLabel("rz_bigcheck");
    std::string bigOk = a.newLabel("rz_bigok");
    std::string bigSizeOk = a.newLabel("rz_bigsizeok");
    std::string bigWriteOk = a.newLabel("rz_bigwriteok");
    a.bind(bigLoop);
    a.cbnz(X28, bigOdd);
    a.movz(X25, 0);
    a.b(bigHave);
    a.bind(bigOdd);
    a.movImm(X25, static_cast<uint64_t>(-5));
    a.bind(bigHave);
    p.probeSave("readbig", 2, X24, [&] {
        a.mov(X0, X20);
        a.mov(X1, X25);
        a.bl("h_rt_tcp_read");
    });
    a.ldr(X9, X24, 0);
    a.cbz(X9, bigOk);
    p.emitExit(6);
    a.bind(bigOk);
    a.ldr(X21, X24, 8);      // payload
    a.ldur(X22, X21, -8);    // length
    a.cbz(X22, bigDone);
    a.movImm(X9, 4096);
    a.cmp(X22, X9);
    a.bcond(LE, bigSizeOk);
    p.emitExit(7);
    a.bind(bigSizeOk);
    a.mov(X0, X20);
    a.mov(X1, X21);
    a.bl("h_rt_tcp_write");
    a.mov(X24, X0);
    a.ldr(X9, X24, 0);
    a.cbz(X9, bigWriteOk);
    p.emitExit(8);
    a.bind(bigWriteOk);
    a.add(X26, X26, X22);
    a.addi(X27, X27, 1);
    a.movz(X9, 1);
    a.eor(X28, X28, X9);
    a.b(bigLoop);
    a.bind(bigDone);
    a.movAbs(X0, totalName);
    a.addi(X0, X0, 8);
    a.mov(X1, X26);
    a.bl("t_print_int");
    a.movAbs(X0, chunksName);
    a.addi(X0, X0, 8);
    a.mov(X1, X27);
    a.bl("t_print_int");

    a.mov(X0, X20);
    a.bl("h_rt_tcp_close");
    p.probeSave("close_c", 0, X24, [] {});
    std::string ccOk = a.newLabel("rz_ccok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, ccOk);
    p.emitExit(9);
    a.bind(ccOk);

    a.mov(X0, X19);
    a.bl("h_rt_tcp_close");
    p.probeSave("close_l", 0, X24, [] {});
    std::string clOk = a.newLabel("rz_clok");
    a.ldr(X9, X24, 0);
    a.cbz(X9, clOk);
    p.emitExit(10);
    a.bind(clOk);

    p.emitExit(0);
    return p.finish();
}

// ---------------------------------------------------------------------------
// Host-side POSIX helpers
// ---------------------------------------------------------------------------

struct Listener {
    int fd = -1;
    int port = 0;

    // v6 = false: IPv4 stream listener on addr (0.0.0.0 = INADDR_ANY).
    // v6 = true : IPv6 stream listener on ::1 (addr ignored, IPV6_V6ONLY set).
    explicit Listener(uint32_t addr = INADDR_ANY, bool v6 = false) {
        int one = 1;
        if (v6) {
            fd = socket(AF_INET6, SOCK_STREAM, 0);
            if (fd < 0) fail("host listener6 socket failed: " + std::string(std::strerror(errno)));
            setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
            setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one);
            sockaddr_in6 a {};
            a.sin6_family = AF_INET6;
            a.sin6_addr = in6addr_loopback;
            a.sin6_port = 0;
            if (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
                fail("host listener6 bind failed: " + std::string(std::strerror(errno)));
            }
            if (listen(fd, 16) != 0) {
                fail("host listener6 listen failed: " + std::string(std::strerror(errno)));
            }
            socklen_t len = sizeof a;
            if (getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len) != 0) {
                fail("host listener6 getsockname failed");
            }
            port = ntohs(a.sin6_port);
        } else {
            fd = socket(AF_INET, SOCK_STREAM, 0);
            if (fd < 0) fail("host listener socket failed: " + std::string(std::strerror(errno)));
            setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
            sockaddr_in a {};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(addr);
            a.sin_port = 0;
            if (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
                fail("host listener bind failed: " + std::string(std::strerror(errno)));
            }
            if (listen(fd, 16) != 0) fail("host listener listen failed: " + std::string(std::strerror(errno)));
            socklen_t len = sizeof a;
            if (getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len) != 0) {
                fail("host graceful getsockname failed");
            }
            port = ntohs(a.sin_port);
        }
        setNonBlocking(fd);
    }

    ~Listener() {
        if (fd >= 0) close(fd);
    }

    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;

    int acceptConn(int timeoutMs = 10000) {
        auto deadline = nowMs() + timeoutMs;
        for (;;) {
            int c = accept(fd, nullptr, nullptr);
            if (c >= 0) return c;
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                if (nowMs() >= deadline) fail("host accept timed out on port " + std::to_string(port));
                pollfd p {fd, POLLIN, 0};
                poll(&p, 1, 10);
                continue;
            }
            fail("host accept failed: " + std::string(std::strerror(errno)));
        }
    }
};

int pickFreePort(uint32_t addr) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) fail("pickFreePort socket failed");
    sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(addr);
    a.sin_port = 0;
    if (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        close(fd);
        fail("pickFreePort bind failed: " + std::string(std::strerror(errno)));
    }
    socklen_t len = sizeof a;
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len) != 0) {
        close(fd);
        fail("pickFreePort getsockname failed");
    }
    int port = ntohs(a.sin_port);
    close(fd);
    return port;
}

int pickFreePort6() {
    int fd = socket(AF_INET6, SOCK_STREAM, 0);
    if (fd < 0) fail("pickFreePort6 socket failed");
    int one = 1;
    setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one);
    sockaddr_in6 a {};
    a.sin6_family = AF_INET6;
    a.sin6_addr = in6addr_loopback;
    a.sin6_port = 0;
    if (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        close(fd);
        fail("pickFreePort6 bind failed: " + std::string(std::strerror(errno)));
    }
    socklen_t len = sizeof a;
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len) != 0) {
        close(fd);
        fail("pickFreePort6 getsockname failed");
    }
    int port = ntohs(a.sin6_port);
    close(fd);
    return port;
}

void sendAll(int fd, const std::string& data) {
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = send(fd, data.data() + off, data.size() - off, MSG_NOSIGNAL);
        if (n > 0) {
            off += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        fail("host send failed: " + std::string(std::strerror(errno)));
    }
}

std::string recvExact(int fd, size_t want, int timeoutMs, const std::string& ctx) {
    std::string out;
    auto deadline = nowMs() + timeoutMs;
    while (out.size() < want) {
        long long left = deadline - nowMs();
        if (left <= 0) {
            fail(ctx + ": host recvExact timeout after " + std::to_string(out.size()) + "/" +
                 std::to_string(want) + " bytes");
        }
        pollfd p {fd, POLLIN, 0};
        int pr = poll(&p, 1, static_cast<int>(left < 100 ? left : 100));
        if (pr < 0) {
            if (errno == EINTR) continue;
            fail(ctx + ": host poll failed: " + std::string(std::strerror(errno)));
        }
        if (pr == 0) continue;
        char buf[65536];
        ssize_t n = recv(fd, buf, sizeof buf, 0);
        if (n > 0) {
            out.append(buf, static_cast<size_t>(n));
            continue;
        }
        if (n == 0) fail(ctx + ": unexpected EOF after " + std::to_string(out.size()) + "/" +
                         std::to_string(want) + " bytes");
        if (errno == EINTR) continue;
        fail(ctx + ": host recv failed: " + std::string(std::strerror(errno)));
    }
    if (out.size() > want) fail(ctx + ": received too many bytes in recvExact");
    return out;
}

std::string recvUntilEof(int fd, int timeoutMs, const std::string& ctx) {
    std::string out;
    auto deadline = nowMs() + timeoutMs;
    for (;;) {
        long long left = deadline - nowMs();
        if (left <= 0) {
            fail(ctx + ": host recvUntilEof timeout after " + std::to_string(out.size()) + " bytes");
        }
        pollfd p {fd, POLLIN, 0};
        int pr = poll(&p, 1, static_cast<int>(left < 100 ? left : 100));
        if (pr < 0) {
            if (errno == EINTR) continue;
            fail(ctx + ": host poll failed: " + std::string(std::strerror(errno)));
        }
        if (pr == 0) continue;
        char buf[65536];
        ssize_t n = recv(fd, buf, sizeof buf, 0);
        if (n > 0) {
            out.append(buf, static_cast<size_t>(n));
            continue;
        }
        if (n == 0) break;
        if (errno == EINTR) continue;
        fail(ctx + ": host recv failed: " + std::string(std::strerror(errno)));
    }
    return out;
}

// Retries connect() until the native server has called listen().  The port is
// a kernel-assigned ephemeral port that is free at the time it is picked.
int connectWithRetry(int port, int timeoutMs = 10000) {
    auto deadline = nowMs() + timeoutMs;
    int lastErr = 0;
    for (;;) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) fail("host client socket failed: " + std::string(std::strerror(errno)));
        sockaddr_in a {};
        a.sin_family = AF_INET;
        a.sin_port = htons(static_cast<uint16_t>(port));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) return fd;
        lastErr = errno;
        close(fd);
        if (lastErr != ECONNREFUSED && lastErr != EINTR && lastErr != EADDRNOTAVAIL) {
            fail("host connect to port " + std::to_string(port) + " failed: " +
                 std::string(std::strerror(lastErr)));
        }
        if (nowMs() >= deadline) {
            fail("connect retry timeout on port " + std::to_string(port) + ": " +
                 std::string(std::strerror(lastErr)));
        }
        sleepMs(2);
    }
}

// Concurrent echo round trip: sends payload while reading the echo back using
// non-blocking I/O and poll(), then half-closes and waits for the peer EOF.
void echoRoundtrip(int fd, const std::string& payload, const std::string& ctx, int timeoutMs = 30000) {
    setNonBlocking(fd);
    size_t sent = 0;
    std::string got;
    bool writeShut = false;
    bool sawEof = false;
    auto deadline = nowMs() + timeoutMs;
    while (!sawEof) {
        long long left = deadline - nowMs();
        if (left <= 0) {
            fail(ctx + ": echoRoundtrip timeout: sent=" + std::to_string(sent) + "/" +
                 std::to_string(payload.size()) + " got=" + std::to_string(got.size()));
        }
        pollfd p {fd, 0, 0};
        if (!writeShut) p.events |= POLLOUT;
        p.events |= POLLIN;
        int pr = poll(&p, 1, static_cast<int>(left < 100 ? left : 100));
        if (pr < 0) {
            if (errno == EINTR) continue;
            fail(ctx + ": echoRoundtrip poll failed: " + std::string(std::strerror(errno)));
        }
        if (pr == 0) continue;
        if ((p.revents & POLLOUT) != 0) {
            if (sent < payload.size()) {
                size_t chunk = payload.size() - sent;
                if (chunk > 65536) chunk = 65536;
                ssize_t n = send(fd, payload.data() + sent, chunk, MSG_NOSIGNAL);
                if (n > 0) {
                    sent += static_cast<size_t>(n);
                } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                    // retry
                } else if (n < 0) {
                    fail(ctx + ": echoRoundtrip send failed: " + std::string(std::strerror(errno)));
                }
            }
            if (sent == payload.size() && !writeShut) {
                if (shutdown(fd, SHUT_WR) != 0) {
                    fail(ctx + ": echoRoundtrip shutdown failed: " + std::string(std::strerror(errno)));
                }
                writeShut = true;
            }
        }
        if ((p.revents & POLLIN) != 0) {
            for (;;) {
                char buf[65536];
                ssize_t n = recv(fd, buf, sizeof buf, 0);
                if (n > 0) {
                    got.append(buf, static_cast<size_t>(n));
                    continue;
                }
                if (n == 0) {
                    sawEof = true;
                    break;
                }
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                fail(ctx + ": echoRoundtrip recv failed: " + std::string(std::strerror(errno)));
            }
        } else if ((p.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            // Let the next loop iteration's recv() observe EOF/error.
        }
    }
    if (got != payload) {
        fail(ctx + ": echo mismatch: got " + std::to_string(got.size()) + " bytes, expected " +
             std::to_string(payload.size()));
    }
}

// ---------------------------------------------------------------------------
// Child process wrapper
// ---------------------------------------------------------------------------

struct Child {
    pid_t pid = -1;
    int outFd = -1;
    std::string out;
    size_t cursor = 0;
    bool eof = false;
    bool reaped = false;
    int status = 0;
    bool timedOut = false;

    Child() = default;
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    Child(Child&& o) noexcept { *this = std::move(o); }
    Child& operator=(Child&& o) noexcept {
        if (this != &o) {
            cleanup();
            pid = o.pid;
            outFd = o.outFd;
            out = std::move(o.out);
            cursor = o.cursor;
            eof = o.eof;
            reaped = o.reaped;
            status = o.status;
            timedOut = o.timedOut;
            o.pid = -1;
            o.outFd = -1;
            o.eof = true;
            o.reaped = true;
        }
        return *this;
    }
    ~Child() { cleanup(); }

    void cleanup() {
        if (outFd >= 0) {
            close(outFd);
            outFd = -1;
        }
        if (pid > 0 && !reaped) {
            kill(pid, SIGKILL);
            int st = 0;
            while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
            }
            reaped = true;
            status = st;
        }
    }

    bool exited() const { return reaped && WIFEXITED(status); }
    int exitCode() const { return exited() ? WEXITSTATUS(status) : -1; }
    int termSig() const { return reaped && WIFSIGNALED(status) ? WTERMSIG(status) : 0; }
    std::string description() const {
        if (!reaped) return "not reaped";
        if (WIFEXITED(status)) return "exit " + std::to_string(WEXITSTATUS(status));
        if (WIFSIGNALED(status)) return "signal " + std::to_string(WTERMSIG(status));
        return "unknown status";
    }

    // Non-blocking pump of stdout/stderr until a new byte arrives or timeout.
    bool pump(int timeoutMs) {
        if (eof || outFd < 0) return false;
        pollfd p {outFd, POLLIN, 0};
        int pr = poll(&p, 1, timeoutMs);
        if (pr <= 0) return false;
        char buf[4096];
        for (;;) {
            ssize_t n = read(outFd, buf, sizeof buf);
            if (n > 0) {
                out.append(buf, static_cast<size_t>(n));
                return true;
            }
            if (n == 0) {
                eof = true;
                close(outFd);
                outFd = -1;
                return false;
            }
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return false;
            eof = true;
            close(outFd);
            outFd = -1;
            return false;
        }
    }

    std::string readLine(int timeoutMs = 10000) {
        auto deadline = nowMs() + timeoutMs;
        for (;;) {
            size_t pos = out.find('\n', cursor);
            if (pos != std::string::npos) {
                std::string line = out.substr(cursor, pos - cursor);
                cursor = pos + 1;
                return line;
            }
            if (eof) {
                if (cursor < out.size()) {
                    std::string line = out.substr(cursor);
                    cursor = out.size();
                    return line;
                }
                fail("child stdout closed before expected line; output=[" + describeOutput(out) + "]");
            }
            long long left = deadline - nowMs();
            if (left <= 0) {
                fail("timeout waiting for child output line; output so far=[" + describeOutput(out) + "]");
            }
            pump(static_cast<int>(left < 50 ? left : 50));
        }
    }

    void finish(int timeoutMs = 20000) {
        auto deadline = nowMs() + timeoutMs;
        for (;;) {
            if (!eof && outFd >= 0) {
                for (;;) {
                    char buf[4096];
                    ssize_t n = read(outFd, buf, sizeof buf);
                    if (n > 0) {
                        out.append(buf, static_cast<size_t>(n));
                        continue;
                    }
                    if (n == 0) {
                        eof = true;
                        close(outFd);
                        outFd = -1;
                        break;
                    }
                    if (errno == EINTR) continue;
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    eof = true;
                    close(outFd);
                    outFd = -1;
                    break;
                }
            }
            if (!reaped) {
                int st = 0;
                pid_t r = waitpid(pid, &st, WNOHANG);
                if (r == pid) {
                    reaped = true;
                    status = st;
                } else if (r < 0 && errno != EINTR) {
                    reaped = true;
                    status = 0;
                }
            }
            if (reaped) break;
            if (nowMs() >= deadline) {
                timedOut = true;
                kill(pid, SIGKILL);
                int st = 0;
                while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
                }
                reaped = true;
                status = st;
                break;
            }
            if (outFd >= 0) {
                pollfd p {outFd, POLLIN, 0};
                poll(&p, 1, 5);
            } else {
                sleepMs(2);
            }
        }
        // Drain anything still buffered in the pipe after process exit.
        while (!eof && outFd >= 0) {
            char buf[4096];
            ssize_t n = read(outFd, buf, sizeof buf);
            if (n > 0) {
                out.append(buf, static_cast<size_t>(n));
                continue;
            }
            if (n == 0) {
                eof = true;
                close(outFd);
                outFd = -1;
                break;
            }
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                pollfd p {outFd, POLLIN, 0};
                if (poll(&p, 1, 5000) <= 0) break;
                continue;
            }
            break;
        }
        if (timedOut) fail("child timed out after " + std::to_string(timeoutMs) +
                           " ms; output so far=[" + describeOutput(out) + "]");
    }

    std::vector<std::string> remainingLines(const std::string& ctx) {
        std::string rem = out.substr(cursor);
        cursor = out.size();
        std::vector<std::string> lines;
        size_t pos = 0;
        while (pos < rem.size()) {
            size_t nl = rem.find('\n', pos);
            if (nl == std::string::npos) {
                fail(ctx + ": unterminated output line [" + rem.substr(pos) + "]");
            }
            lines.push_back(rem.substr(pos, nl - pos));
            pos = nl + 1;
        }
        return lines;
    }
};

// Spawns the ELF with the parent's environment plus envOverrides (existing
// entries of the same name are replaced).  The environment block is built
// before fork so the child only calls async-signal-safe execve().
Child spawnElf(const std::string& path, const EnvPairs& envOverrides = {}) {
    std::vector<std::string> envStrings;
    for (char** e = environ; e != nullptr && *e != nullptr; ++e) {
        envStrings.emplace_back(*e);
    }
    for (const auto& kv : envOverrides) {
        const std::string prefix = kv.first + "=";
        bool replaced = false;
        for (std::string& entry : envStrings) {
            if (entry.compare(0, prefix.size(), prefix) == 0) {
                entry = prefix + kv.second;
                replaced = true;
                break;
            }
        }
        if (!replaced) envStrings.push_back(prefix + kv.second);
    }
    std::vector<char*> envp;
    envp.reserve(envStrings.size() + 1);
    for (std::string& s : envStrings) envp.push_back(s.data());
    envp.push_back(nullptr);
    int fds[2];
    if (pipe(fds) != 0) fail("pipe failed: " + std::string(std::strerror(errno)));
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        fail("fork failed: " + std::string(std::strerror(errno)));
    }
    if (pid == 0) {
        close(fds[0]);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, 0);
            if (devnull > 2) close(devnull);
        }
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        if (fds[1] > 2) close(fds[1]);
        // The host ignores SIGPIPE; reset it to default in the child so a
        // missing MSG_NOSIGNAL in the native write path would really kill it.
        signal(SIGPIPE, SIG_DFL);
        char* const argv[] = {const_cast<char*>(path.c_str()), nullptr};
        execve(path.c_str(), argv, envp.data());
        _exit(127);
    }
    close(fds[1]);
    Child c;
    c.pid = pid;
    c.outFd = fds[0];
    setNonBlocking(c.outFd);
    return c;
}

// ---------------------------------------------------------------------------
// Output expectations
// ---------------------------------------------------------------------------

struct LineCursor {
    std::vector<std::string> lines;
    size_t index = 0;
    const std::string& next(const std::string& ctx) {
        if (index >= lines.size()) fail(ctx + ": unexpected end of child output");
        return lines[index++];
    }
    bool hasNext() const { return index < lines.size(); }
};

void expectMatch(LineCursor& cur, const std::string& pattern, const std::string& ctx) {
    const std::string& line = cur.next(ctx);
    check(matchPattern(line, pattern), ctx + ": got [" + line + "] expected pattern [" + pattern + "]");
}

long long parseIntSuffix(const std::string& line, const std::string& prefix, const std::string& ctx) {
    if (!startsWith(line, prefix)) fail(ctx + ": expected prefix [" + prefix + "] in [" + line + "]");
    std::string num = line.substr(prefix.size());
    if (num.empty()) fail(ctx + ": missing number in [" + line + "]");
    for (char c : num) {
        if (c < '0' || c > '9') fail(ctx + ": non-digit in [" + line + "]");
    }
    return std::stoll(num);
}

void expectExactLines(Child& child, const std::vector<std::string>& patterns, const std::string& ctx,
                      int expectedExit = 0) {
    child.finish();
    if (expectedExit >= 0) {
        check(child.exitCode() == expectedExit,
              ctx + ": child " + child.description() + " (expected exit " +
                  std::to_string(expectedExit) + "); output=[" + describeOutput(child.out) + "]");
    }
    auto lines = child.remainingLines(ctx);
    check(lines.size() == patterns.size(),
          ctx + ": expected " + std::to_string(patterns.size()) + " output lines, got " +
              std::to_string(lines.size()) + "; output=[" + describeOutput(child.out) + "]");
    for (size_t i = 0; i < patterns.size(); ++i) {
        check(matchPattern(lines[i], patterns[i]),
              ctx + ": line " + std::to_string(i + 1) + " got [" + lines[i] + "] expected pattern [" +
                  patterns[i] + "]");
    }
}

void expectLineMatches(Child& child, const std::string& pattern, const std::string& ctx) {
    std::string line = child.readLine();
    check(matchPattern(line, pattern), ctx + ": got [" + line + "] expected pattern [" + pattern + "]");
}

// ---------------------------------------------------------------------------
// Test data helpers
// ---------------------------------------------------------------------------

std::string patternData(size_t n, uint32_t seed) {
    std::string s(n, '\0');
    for (size_t i = 0; i < n; ++i) {
        s[i] = static_cast<char>((i * 37u + seed) & 0xFFu);
    }
    return s;
}

uint64_t patternSum(const std::string& s) {
    uint64_t sum = 0;
    for (unsigned char c : s) sum += c;
    return sum;
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

// Echo server with [empty, small, >1MiB] payloads.  Verifies exact echo bytes,
// per-connection read chunk accounting, the 1 MiB tcp_read clamp, Result tags,
// EOF handling, and empty tcp_write on a live connection.
void testEchoSmallAndLarge(const TempDir& dir) {
    const std::string ctx = "echo_small_large";
    int port = pickFreePort(INADDR_ANY);
    const size_t largeSize = (1u << 20) + 12345u;  // > 1 MiB and > 64 KiB
    std::vector<std::string> payloads;
    payloads.push_back("");
    payloads.push_back("hello-hydrogen-echo!");
    payloads.push_back(patternData(largeSize, 7));

    auto bytes = buildEchoServer(static_cast<uint64_t>(port), 2000000, payloads.size());
    std::string path = writeElf(dir, "echo_small_large.elf", bytes);
    Child child = spawnElf(path);

    for (size_t i = 0; i < payloads.size(); ++i) {
        std::string cctx = ctx + " conn" + std::to_string(i + 1);
        int fd = connectWithRetry(port);
        echoRoundtrip(fd, payloads[i], cctx);
        close(fd);
    }

    child.finish(30000);
    check(child.exitCode() == 0, ctx + ": child " + child.description() + "; output=[" +
                                     describeOutput(child.out) + "]");
    std::vector<std::string> lines = child.remainingLines(ctx);
    LineCursor cur {std::move(lines)};
    expectMatch(cur, "listen=ok:#", ctx);

    std::vector<long long> totals(payloads.size(), 0);
    std::vector<int> nonzeroReads(payloads.size(), 0);
    long long maxChunk = 0;
    for (size_t ci = 0; ci < payloads.size(); ++ci) {
        expectMatch(cur, "accept=ok:#", ctx);
        for (;;) {
            const std::string& line = cur.next(ctx);
            if (startsWith(line, "read=err:")) fail(ctx + ": server read error: " + line);
            long long n = parseIntSuffix(line, "read=ok:len=", ctx);
            if (n > maxChunk) maxChunk = n;
            if (n == 0) break;
            totals[ci] += n;
            nonzeroReads[ci] += 1;
            const std::string& wline = cur.next(ctx);
            if (wline != "write=ok") fail(ctx + ": expected [write=ok], got [" + wline + "]");
        }
        expectMatch(cur, "write_empty=ok", ctx);
        expectMatch(cur, "close=ok", ctx);
    }
    expectMatch(cur, "close_listener=ok", ctx);
    check(!cur.hasNext(), ctx + ": unexpected trailing child output");
    check(maxChunk <= static_cast<long long>(1u << 20),
          ctx + ": largest read chunk " + std::to_string(maxChunk) + " exceeds 1 MiB clamp");

    for (size_t ci = 0; ci < payloads.size(); ++ci) {
        check(totals[ci] == static_cast<long long>(payloads[ci].size()),
              ctx + ": conn" + std::to_string(ci + 1) + " total read " + std::to_string(totals[ci]) +
                  " != payload size " + std::to_string(payloads[ci].size()));
    }
    check(nonzeroReads[0] == 0, ctx + ": empty payload should produce no non-empty read");
    check(nonzeroReads[1] == 1, ctx + ": small payload should be read in one chunk");
    // A payload larger than the 1 MiB clamp must be delivered in at least two
    // reads (each recvfrom is capped at 1 MiB).
    check(nonzeroReads[2] >= 2, ctx + ": large payload should need at least two reads");
}

// Same echo server, but tcp_read(fd, 7): verifies maxBytes is honoured, reads
// are chunked, multiple read/write pairs work, and the overall stream is intact.
void testEchoChunkedMaxRead(const TempDir& dir) {
    const std::string ctx = "echo_chunked_max7";
    int port = pickFreePort(INADDR_ANY);
    const std::string payload = "abcdefghij";  // 10 bytes, read max 7 -> >= 2 reads
    auto bytes = buildEchoServer(static_cast<uint64_t>(port), 7, 1);
    std::string path = writeElf(dir, "echo_chunked.elf", bytes);
    Child child = spawnElf(path);

    int fd = connectWithRetry(port);
    echoRoundtrip(fd, payload, ctx);
    close(fd);

    child.finish(20000);
    check(child.exitCode() == 0, ctx + ": child " + child.description() + "; output=[" +
                                     describeOutput(child.out) + "]");
    std::vector<std::string> lines = child.remainingLines(ctx);
    LineCursor cur {std::move(lines)};
    expectMatch(cur, "listen=ok:#", ctx);
    expectMatch(cur, "accept=ok:#", ctx);
    long long total = 0;
    int nonzero = 0;
    long long maxChunk = 0;
    for (;;) {
        const std::string& line = cur.next(ctx);
        if (startsWith(line, "read=err:")) fail(ctx + ": server read error: " + line);
        long long n = parseIntSuffix(line, "read=ok:len=", ctx);
        if (n > maxChunk) maxChunk = n;
        if (n == 0) break;
        total += n;
        nonzero += 1;
        const std::string& wline = cur.next(ctx);
        if (wline != "write=ok") fail(ctx + ": expected [write=ok], got [" + wline + "]");
    }
    expectMatch(cur, "write_empty=ok", ctx);
    expectMatch(cur, "close=ok", ctx);
    expectMatch(cur, "close_listener=ok", ctx);
    check(!cur.hasNext(), ctx + ": unexpected trailing child output");
    check(maxChunk <= 7, ctx + ": read chunk " + std::to_string(maxChunk) + " exceeds maxBytes 7");
    check(total == static_cast<long long>(payload.size()),
          ctx + ": total read " + std::to_string(total) + " != " + std::to_string(payload.size()));
    check(nonzero >= 2, ctx + ": 10 bytes with maxBytes 7 should require at least 2 reads");
}

// tcp_read maxBytes 0 / negative (mapped to 4096) / huge clamp on a live
// connection.
void testReadZeroAndClamp(const TempDir& dir) {
    const std::string ctx = "read_zero_clamp";
    int port = pickFreePort(INADDR_ANY);
    auto bytes = buildReadZeroProbe(static_cast<uint64_t>(port));
    std::string path = writeElf(dir, "read_zero.elf", bytes);
    Child child = spawnElf(path);

    int fd = connectWithRetry(port);
    sendAll(fd, "abc");
    std::string echo1 = recvExact(fd, 3, 10000, ctx + " first echo");
    check(echo1 == "abc", ctx + ": first echo got [" + echo1 + "] expected [abc]");
    sendAll(fd, "def");
    std::string echo2 = recvExact(fd, 3, 10000, ctx + " second echo");
    check(echo2 == "def", ctx + ": second echo got [" + echo2 + "] expected [def]");
    sendAll(fd, "ghij");
    std::string echo3 = recvExact(fd, 4, 10000, ctx + " third echo");
    check(echo3 == "ghij", ctx + ": third echo got [" + echo3 + "] expected [ghij]");
    sendAll(fd, "klm");
    std::string echo4 = recvExact(fd, 3, 10000, ctx + " fourth echo");
    check(echo4 == "klm", ctx + ": fourth echo got [" + echo4 + "] expected [klm]");

    const std::string big = patternData(10000, 29);
    sendAll(fd, big);
    shutdown(fd, SHUT_WR);
    std::string echoBig = recvUntilEof(fd, 10000, ctx + " big echo");
    check(echoBig == big, ctx + ": big echo mismatch (" + std::to_string(echoBig.size()) +
                               " bytes, expected 10000); got [" +
                               describeOutput(echoBig.substr(0, 40)) + "...]");
    close(fd);

    std::vector<std::string> prefix = {
        "listen=ok:#",
        "accept=ok:#",
        "read0=ok:len=3",
        "writeabc=ok",
        "readneg=ok:len=3",
        "writedef=ok",
        "readabc=ok:len=4",
        "writeghij=ok",
        "readhuge=ok:len=3",
        "writeklm=ok",
    };
    for (const auto& pat : prefix) expectLineMatches(child, pat, ctx);

    size_t total = 0;
    int chunks = 0;
    for (;;) {
        std::string line = child.readLine();
        const std::string pre = "readbig=ok:len=";
        check(line.compare(0, pre.size(), pre) == 0,
              ctx + ": expected readbig line, got [" + line + "]");
        size_t len = static_cast<size_t>(std::stoull(line.substr(pre.size())));
        check(len <= 4096, ctx + ": chunk of " + std::to_string(len) +
                               " bytes exceeds 4096 (maxBytes 0/-5 must map to 4096)");
        if (len == 0) break;
        total += len;
        ++chunks;
    }
    check(total == 10000, ctx + ": total echoed bytes " + std::to_string(total) + " != 10000");
    check(chunks >= 3, ctx + ": expected at least 3 chunks for 10000 bytes at <=4096 each, got " +
                           std::to_string(chunks));
    std::string totalLine = child.readLine();
    check(totalLine == "big_total=" + std::to_string(total),
          ctx + ": got [" + totalLine + "] expected [big_total=" + std::to_string(total) + "]");
    std::string chunksLine = child.readLine();
    check(chunksLine == "big_chunks=" + std::to_string(chunks),
          ctx + ": got [" + chunksLine + "] expected [big_chunks=" + std::to_string(chunks) + "]");
    std::string closeLine = child.readLine();
    check(closeLine == "close_c=ok", ctx + ": got [" + closeLine + "] expected [close_c=ok]");
    closeLine = child.readLine();
    check(closeLine == "close_l=ok", ctx + ": got [" + closeLine + "] expected [close_l=ok]");
    child.finish();
    check(child.exitCode() == 0, ctx + ": child " + child.description() + "; output=[" +
                                     describeOutput(child.out) + "]");
}

// SO_REUSEADDR: immediate re-listen after an active close on the same port.
void testReuseAddr(const TempDir& dir) {
    const std::string ctx = "reuseaddr";
    int port = pickFreePort(INADDR_ANY);
    auto bytes = buildReuseProbe(static_cast<uint64_t>(port));
    std::string path = writeElf(dir, "reuse.elf", bytes);
    Child child = spawnElf(path);

    // Connection 1: send "x" (do NOT half-close), read "y" then EOF.  The
    // native server writes "y" and closes conn1 itself, so the server is the
    // active closer and its local port enters TIME_WAIT.
    int fd1 = connectWithRetry(port);
    sendAll(fd1, "x");
    std::string got1 = recvUntilEof(fd1, 10000, ctx + " conn1");
    close(fd1);
    check(got1 == "y", ctx + ": conn1 got [" + describeOutput(got1) + "] expected [y]");

    // Wait until the native process reports the result of the second listen.
    expectLineMatches(child, "listen1=ok:#", ctx);
    expectLineMatches(child, "accept1=ok:#", ctx);
    expectLineMatches(child, "read1=ok:len=1", ctx);
    expectLineMatches(child, "write1=ok", ctx);
    expectLineMatches(child, "close1=ok", ctx);
    expectLineMatches(child, "close_listener1=ok", ctx);
    std::string listen2 = child.readLine();
    check(matchPattern(listen2, "listen2=ok:#"),
          ctx + ": re-listen on same port failed (SO_REUSEADDR missing?): [" + listen2 + "]");

    // Connection 2: send "z", read "second" then EOF.
    int fd2 = connectWithRetry(port);
    sendAll(fd2, "z");
    std::string got2 = recvUntilEof(fd2, 10000, ctx + " conn2");
    close(fd2);
    check(got2 == "second", ctx + ": conn2 got [" + describeOutput(got2) + "] expected [second]");

    child.finish(15000);
    check(child.exitCode() == 0, ctx + ": child " + child.description() + "; output=[" +
                                     describeOutput(child.out) + "]");
    std::vector<std::string> rest = child.remainingLines(ctx);
    std::vector<std::string> patterns = {
        "accept2=ok:#",
        "read2=ok:len=1",
        "write2=ok",
        "close2=ok",
        "close_listener2=ok",
    };
    check(rest.size() == patterns.size(),
          ctx + ": expected " + std::to_string(patterns.size()) + " remaining lines, got " +
              std::to_string(rest.size()) + "; output=[" + describeOutput(child.out) + "]");
    for (size_t i = 0; i < patterns.size(); ++i) {
        check(matchPattern(rest[i], patterns[i]),
              ctx + ": remaining line " + std::to_string(i + 1) + " got [" + rest[i] +
                  "] expected [" + patterns[i] + "]");
    }
}

// EOF -> Ok("") then write on the peer-closed socket: Err, no SIGPIPE.
void testWriteAfterPeerClose(const TempDir& dir) {
    const std::string ctx = "write_after_peer_close";
    int port = pickFreePort(INADDR_ANY);
    auto bytes = buildWriteProbe(static_cast<uint64_t>(port));
    std::string path = writeElf(dir, "write_probe.elf", bytes);
    Child child = spawnElf(path);

    int fd = connectWithRetry(port);
    sendAll(fd, "hi");
    close(fd);  // graceful FIN; no unread data on the host => no RST yet

    child.finish(20000);
    // A process killed by SIGPIPE would not be WIFEXITED(0).
    check(child.exitCode() == 0, ctx + ": child " + child.description() +
                                     " (SIGPIPE would show as signal 13); output=[" +
                                     describeOutput(child.out) + "]");
    std::vector<std::string> lines = child.remainingLines(ctx);
    check(lines.size() == 5, ctx + ": expected 5 output lines, got " + std::to_string(lines.size()) +
                                   "; output=[" + describeOutput(child.out) + "]");
    check(matchPattern(lines[0], "listen=ok:#"), ctx + ": line1 [" + lines[0] + "]");
    check(matchPattern(lines[1], "accept=ok:#"), ctx + ": line2 [" + lines[1] + "]");
    check(lines[2] == "read1=ok:len=2", ctx + ": line3 [" + lines[2] + "]");
    check(lines[3] == "eof=ok:len=0", ctx + ": line4 [" + lines[3] + "]");
    check(startsWith(lines[4], "write=err:write: "),
          ctx + ": line5 expected Err(write: ...), got [" + lines[4] + "]");
}

// Native client success path against a host listener: 127.0.0.1 and localhost.
void runNativeClientSuccess(const TempDir& dir, const std::string& host, const std::string& tag,
                            const std::string& reply, bool v6 = false,
                            uint32_t addr = INADDR_LOOPBACK, const EnvPairs& env = {}) {
    const std::string ctx = "native_client_" + tag;
    Listener listener(addr, v6);
    auto bytes = buildNativeClient(host, static_cast<uint64_t>(listener.port));
    std::string path = writeElf(dir, "client_" + tag + ".elf", bytes);
    Child child = spawnElf(path, env);

    int cfd = listener.acceptConn(10000);
    std::string hello = recvExact(cfd, 13, 10000, ctx + " hello");
    check(hello == "hello-native\n", ctx + ": host got hello [" + describeOutput(hello) + "] hex=[" + describeHex(hello) + "]");
    sendAll(cfd, reply);
    shutdown(cfd, SHUT_WR);
    std::string extra = recvUntilEof(cfd, 10000, ctx + " host side EOF");
    check(extra.empty(), ctx + ": host received unexpected bytes [" + describeOutput(extra) + "]");
    close(cfd);

    child.finish(20000);
    check(child.exitCode() == 0, ctx + ": child " + child.description() + "; output=[" +
                                     describeOutput(child.out) + "]");
    std::vector<std::string> lines = child.remainingLines(ctx);
    LineCursor cur {std::move(lines)};
    expectMatch(cur, "connect=ok:#", ctx);
    expectMatch(cur, "write=ok", ctx);
    long long totalLen = 0;
    int readCount = 0;
    long long maxChunk = 0;
    for (;;) {
        const std::string& line = cur.next(ctx);
        if (startsWith(line, "read=err:")) fail(ctx + ": native read error: " + line);
        long long n = parseIntSuffix(line, "read=ok:len=", ctx);
        if (n > maxChunk) maxChunk = n;
        if (n == 0) break;
        totalLen += n;
        readCount += 1;
    }
    check(maxChunk <= 4096, ctx + ": client read chunk " + std::to_string(maxChunk) + " exceeds 4096");
    long long reportedLen = parseIntSuffix(cur.next(ctx), "total_len=", ctx);
    long long reportedSum = parseIntSuffix(cur.next(ctx), "total_sum=", ctx);
    expectMatch(cur, "close=ok", ctx);
    check(!cur.hasNext(), ctx + ": unexpected trailing output");

    const long long replyLen = static_cast<long long>(reply.size());
    const long long replySum = static_cast<long long>(patternSum(reply));
    check(totalLen == replyLen, ctx + ": native accumulated len " + std::to_string(totalLen) +
                                     " != reply len " + std::to_string(replyLen));
    check(reportedLen == replyLen, ctx + ": native total_len " + std::to_string(reportedLen) +
                                        " != reply len " + std::to_string(replyLen));
    check(reportedSum == replySum, ctx + ": native total_sum " + std::to_string(reportedSum) +
                                        " != expected sum " + std::to_string(replySum));
    const int minReads = static_cast<int>((reply.size() + 4095u) / 4096u);
    check(readCount >= minReads, ctx + ": expected at least " + std::to_string(minReads) +
                                      " reads of max 4096, got " + std::to_string(readCount));
}

// Native client failure path: connect returns Err and the process exits 2 after
// printing "connect=err:<message>".
void runNativeClientFailure(const TempDir& dir, const std::string& host, int port,
                            const std::string& expectedLine, const std::string& tag,
                            const EnvPairs& env = {}) {
    const std::string ctx = "native_client_fail_" + tag;
    auto bytes = buildNativeClient(host, static_cast<uint64_t>(port));
    std::string path = writeElf(dir, "client_fail_" + tag + ".elf", bytes);
    Child child = spawnElf(path, env);
    std::vector<std::string> patterns = {expectedLine};
    expectExactLines(child, patterns, ctx, 2);
}

void testNativeClientFailures(const TempDir& dir) {
    // A freshly closed listening socket: connect must be refused.
    int refusedPort = pickFreePort(INADDR_LOOPBACK);
    runNativeClientFailure(dir, "127.0.0.1", refusedPort,
                           "connect=err:connect: Connection refused", "refused");
    runNativeClientFailure(dir, "localhost", refusedPort,
                           "connect=err:connect: Connection refused", "refused_localhost");
    // Hosts that cannot be resolved without DNS / must fail IPv4 parsing.
    runNativeClientFailure(dir, "no-such-host.invalid", 80,
                           "connect=err:connect: cannot resolve host no-such-host.invalid",
                           "bad_host");
    runNativeClientFailure(dir, "127.0.0.256", 80,
                           "connect=err:connect: cannot resolve host 127.0.0.256", "bad_host2");
    runNativeClientFailure(dir, "127.0.0.1", 70000, "connect=err:connect: invalid port",
                           "bad_port");
    runNativeClientFailure(dir, "127.0.0.1", -1, "connect=err:connect: invalid port",
                           "bad_port2");
}

// ---------------------------------------------------------------------------
// IPv6, /etc/hosts and mock-DNS resolver tests
// ---------------------------------------------------------------------------

std::string writeTextFile(const TempDir& dir, const std::string& name, const std::string& content) {
    std::string path = dir.path + "/" + name;
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) fail("cannot create " + path + ": " + std::string(std::strerror(errno)));
    if (fwrite(content.data(), 1, content.size(), f) != content.size()) {
        fclose(f);
        fail("short write for " + path);
    }
    if (fclose(f) != 0) fail("fclose failed for " + path);
    return path;
}

void dnsPut16(std::string& s, uint16_t v) {
    s.push_back(static_cast<char>((v >> 8) & 0xFF));
    s.push_back(static_cast<char>(v & 0xFF));
}

void dnsPut32(std::string& s, uint32_t v) {
    for (int i = 3; i >= 0; --i) s.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

void dnsAppendLabel(std::string& s, const std::string& label) {
    if (label.empty() || label.size() > 63) fail("bad DNS label [" + label + "]");
    s.push_back(static_cast<char>(label.size()));
    s += label;
}

struct DnsQuestion {
    uint16_t id = 0;
    std::string name;  // lowercase, no trailing dot
    uint16_t qtype = 0;
    size_t qend = 0;  // offset just past QTYPE/QCLASS
};

bool dnsParseQuestion(const std::string& pkt, DnsQuestion& q) {
    if (pkt.size() < 12) return false;
    q.id = static_cast<uint16_t>((static_cast<uint8_t>(pkt[0]) << 8) | static_cast<uint8_t>(pkt[1]));
    size_t off = 12;
    std::string name;
    while (off < pkt.size()) {
        uint8_t len = static_cast<uint8_t>(pkt[off]);
        if (len == 0) {
            ++off;
            break;
        }
        if (len > 63 || off + 1 + len > pkt.size()) return false;
        if (!name.empty()) name.push_back('.');
        for (size_t k = 0; k < len; ++k) {
            unsigned char c = static_cast<unsigned char>(pkt[off + 1 + k]);
            if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
            name.push_back(static_cast<char>(c));
        }
        off += 1 + len;
    }
    if (name.empty() || off + 4 > pkt.size()) return false;
    q.name = name;
    q.qtype = static_cast<uint16_t>((static_cast<uint8_t>(pkt[off]) << 8) | static_cast<uint8_t>(pkt[off + 1]));
    q.qend = off + 4;
    return true;
}

// In-process mock DNS server for the native resolver tests.  Listens on a
// kernel-assigned 127.0.0.1 UDP port and, when free, the same port number on
// TCP (for the TC-truncation fallback).  Behaviour is selected by the query
// name; A answers point at 127.0.0.1 and AAAA answers at ::1, so the native
// client's TCP connect target is the test's own echo listener.
class MockDns {
public:
    int udpFd = -1;
    int tcpFd = -1;
    int udp6Fd = -1;
    uint16_t port = 0;
    std::atomic<bool> stop {false};
    std::atomic<int> udpQueries {0};
    std::atomic<int> tcpQueries {0};
    std::thread thread;

    MockDns() {
        for (int attempt = 0; attempt < 100; ++attempt) {
            int u = socket(AF_INET, SOCK_DGRAM, 0);
            if (u < 0) fail("mock dns udp socket failed: " + std::string(std::strerror(errno)));
            sockaddr_in a {};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = 0;
            if (bind(u, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
                int e = errno;
                close(u);
                fail("mock dns udp bind failed: " + std::string(std::strerror(e)));
            }
            socklen_t alen = sizeof a;
            if (getsockname(u, reinterpret_cast<sockaddr*>(&a), &alen) != 0) {
                int e = errno;
                close(u);
                fail("mock dns udp getsockname failed: " + std::string(std::strerror(e)));
            }
            uint16_t p = ntohs(a.sin_port);
            int t = socket(AF_INET, SOCK_STREAM, 0);
            if (t < 0) {
                int e = errno;
                close(u);
                fail("mock dns tcp socket failed: " + std::string(std::strerror(e)));
            }
            int one = 1;
            setsockopt(t, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
            sockaddr_in ta {};
            ta.sin_family = AF_INET;
            ta.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            ta.sin_port = htons(p);
            if (bind(t, reinterpret_cast<sockaddr*>(&ta), sizeof ta) != 0 || listen(t, 8) != 0) {
                close(u);
                close(t);
                continue;
            }
            udpFd = u;
            tcpFd = t;
            port = p;
            break;
        }
        if (udpFd < 0) fail("mock dns: cannot bind UDP and TCP on the same ephemeral port");
        // Optional IPv6 UDP listener on ::1:port for "nameserver ::1" tests.
        int u6 = socket(AF_INET6, SOCK_DGRAM, 0);
        if (u6 >= 0) {
            int one = 1;
            setsockopt(u6, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one);
            sockaddr_in6 a6 {};
            a6.sin6_family = AF_INET6;
            a6.sin6_addr = in6addr_loopback;
            a6.sin6_port = htons(port);
            if (bind(u6, reinterpret_cast<sockaddr*>(&a6), sizeof a6) == 0) {
                udp6Fd = u6;
            } else {
                close(u6);
            }
        }
        thread = std::thread([this] { serve(); });
    }

    ~MockDns() {
        stop = true;
        if (thread.joinable()) thread.join();
        if (udpFd >= 0) close(udpFd);
        if (tcpFd >= 0) close(tcpFd);
        if (udp6Fd >= 0) close(udp6Fd);
    }

    MockDns(const MockDns&) = delete;
    MockDns& operator=(const MockDns&) = delete;

    bool saw(const std::string& entry) {
        std::lock_guard<std::mutex> lk(mu_);
        for (const std::string& s : seen_) {
            if (s == entry) return true;
        }
        return false;
    }

private:
    std::mutex mu_;
    std::vector<std::string> seen_;

    void record(const std::string& entry) {
        std::lock_guard<std::mutex> lk(mu_);
        seen_.push_back(entry);
    }

    static bool readExact(int fd, char* dst, size_t want) {
        size_t got = 0;
        while (got < want) {
            ssize_t n = recv(fd, dst + got, want - got, 0);
            if (n > 0) {
                got += static_cast<size_t>(n);
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        return true;
    }

    void serve() {
        while (!stop.load()) {
            pollfd fds[3] = {{udpFd, POLLIN, 0}, {tcpFd, POLLIN, 0}, {udp6Fd, POLLIN, 0}};
            int pr = poll(fds, 3, 20);
            if (pr <= 0) continue;
            if ((fds[0].revents & POLLIN) != 0) {
                char buf[4096];
                sockaddr_storage from {};
                socklen_t flen = sizeof from;
                ssize_t n = recvfrom(udpFd, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &flen);
                if (n > 0) handleUdp(std::string(buf, static_cast<size_t>(n)), from, flen, udpFd);
            }
            if ((fds[1].revents & POLLIN) != 0) {
                int c = accept(tcpFd, nullptr, nullptr);
                if (c >= 0) {
                    handleTcp(c);
                    close(c);
                }
            }
            if (udp6Fd >= 0 && (fds[2].revents & POLLIN) != 0) {
                char buf[4096];
                sockaddr_storage from {};
                socklen_t flen = sizeof from;
                ssize_t n = recvfrom(udp6Fd, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &flen);
                if (n > 0) handleUdp(std::string(buf, static_cast<size_t>(n)), from, flen, udp6Fd);
            }
        }
    }

    void handleUdp(const std::string& pkt, const sockaddr_storage& from, socklen_t flen, int replyFd) {
        DnsQuestion q;
        if (!dnsParseQuestion(pkt, q)) return;
        record(q.name + "/" + std::to_string(q.qtype));
        udpQueries++;
        for (const std::string& r : buildReplies(pkt, q, false)) {
            if (r.empty()) continue;
            sendto(replyFd, r.data(), r.size(), 0, reinterpret_cast<const sockaddr*>(&from), flen);
        }
    }

    void handleTcp(int fd) {
        timeval tv {1, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        char hdr[2];
        if (!readExact(fd, hdr, 2)) return;
        size_t len = (static_cast<size_t>(static_cast<uint8_t>(hdr[0])) << 8) |
                     static_cast<size_t>(static_cast<uint8_t>(hdr[1]));
        if (len == 0 || len > 4096) return;
        std::string pkt(len, '\0');
        if (!readExact(fd, pkt.data(), len)) return;
        DnsQuestion q;
        if (!dnsParseQuestion(pkt, q)) return;
        record("tcp:" + q.name + "/" + std::to_string(q.qtype));
        tcpQueries++;
        std::vector<std::string> replies = buildReplies(pkt, q, true);
        if (replies.empty() || replies[0].empty()) return;
        std::string framed;
        dnsPut16(framed, static_cast<uint16_t>(replies[0].size()));
        framed += replies[0];
        sendAll(fd, framed);
    }

    static std::string replyHeader(const std::string& query, const DnsQuestion& q, uint16_t flags,
                                   uint16_t ancount) {
        std::string r;
        r.push_back(query[0]);
        r.push_back(query[1]);
        dnsPut16(r, flags);
        dnsPut16(r, 1);  // QDCOUNT
        dnsPut16(r, ancount);
        dnsPut16(r, 0);  // NSCOUNT
        dnsPut16(r, 0);  // ARCOUNT
        r.append(query, 12, q.qend - 12);
        return r;
    }

    static std::string replyEmpty(const std::string& query, const DnsQuestion& q,
                                  uint16_t flags = 0x8180) {
        return replyHeader(query, q, flags, 0);
    }

    // Answer whose owner name is a compression pointer to the question name.
    static std::string replyAddr(const std::string& query, const DnsQuestion& q, bool v4) {
        std::string r = replyHeader(query, q, 0x8180, 1);
        r.push_back(static_cast<char>(0xC0));
        r.push_back(0x0C);
        dnsPut16(r, v4 ? 1 : 28);
        dnsPut16(r, 1);
        dnsPut32(r, 30);
        dnsPut16(r, v4 ? 4 : 16);
        if (v4) {
            r.push_back('\x7F');
            r.push_back('\0');
            r.push_back('\0');
            r.push_back('\x01');
        } else {
            for (int i = 0; i < 15; ++i) r.push_back('\0');
            r.push_back('\x01');
        }
        return r;
    }

    static void pushPtr(std::string& s, size_t off) {
        s.push_back(static_cast<char>(0xC0 | ((off >> 8) & 0x3F)));
        s.push_back(static_cast<char>(off & 0xFF));
    }

    // Returns the UDP datagrams to send (empty = deliberate timeout); for TCP
    // the first entry is framed by the caller.
    static std::vector<std::string> buildReplies(const std::string& query, const DnsQuestion& q,
                                                 bool tcp) {
        if (q.name == "v4.test" || q.name == "uppercase.test") {
            if (q.qtype == 1) return {replyAddr(query, q, true)};
            return {replyEmpty(query, q)};
        }
        if (q.name == "badid.test") {
            if (q.qtype != 1) return {replyEmpty(query, q)};
            std::string good = replyAddr(query, q, true);
            std::string bad = good;
            bad[0] = static_cast<char>(static_cast<uint8_t>(bad[0]) ^ 0x5A);
            return {bad, good};  // wrong-ID datagram first, then the valid reply
        }
        if (q.name == "v6.test") {
            if (q.qtype == 28) return {replyAddr(query, q, false)};
            return {replyEmpty(query, q)};
        }
        if (q.name == "both.test") {
            if (q.qtype == 1) return {replyAddr(query, q, true)};
            if (q.qtype == 28) return {replyAddr(query, q, false)};
            return {replyEmpty(query, q)};
        }
        if (q.name == "cname.test") {
            if (q.qtype != 1) return {replyEmpty(query, q)};
            // Question: 05 cname 04 test 00 -> the "test" label starts at 18.
            std::string r = replyHeader(query, q, 0x8180, 2);
            std::string rdata;
            dnsAppendLabel(rdata, "alias");
            dnsAppendLabel(rdata, "target");
            pushPtr(rdata, 18);
            // Answer 1: cname.test CNAME alias.target.test (compressed suffix)
            pushPtr(r, 12);
            dnsPut16(r, 5);
            dnsPut16(r, 1);
            dnsPut32(r, 60);
            dnsPut16(r, static_cast<uint16_t>(rdata.size()));
            size_t rdataOff = r.size();
            r += rdata;
            // Answer 2: owner = pointer to the CNAME target inside RDATA
            pushPtr(r, rdataOff);
            dnsPut16(r, 1);
            dnsPut16(r, 1);
            dnsPut32(r, 60);
            dnsPut16(r, 4);
            r.push_back('\x7F');
            r.push_back('\0');
            r.push_back('\0');
            r.push_back('\x01');
            return {r};
        }
        if (q.name == "chain.test") {
            if (q.qtype != 1) return {replyEmpty(query, q)};
            // Two CNAME hops (chain.test -> hop1.test -> hop2.test -> A),
            // every owner and the "test" suffix compressed.
            std::string r = replyHeader(query, q, 0x8180, 3);
            std::string rd1;
            dnsAppendLabel(rd1, "hop1");
            pushPtr(rd1, 18);
            pushPtr(r, 12);
            dnsPut16(r, 5);
            dnsPut16(r, 1);
            dnsPut32(r, 60);
            dnsPut16(r, static_cast<uint16_t>(rd1.size()));
            size_t rd1Off = r.size();
            r += rd1;
            std::string rd2;
            dnsAppendLabel(rd2, "hop2");
            pushPtr(rd2, 18);
            pushPtr(r, rd1Off);
            dnsPut16(r, 5);
            dnsPut16(r, 1);
            dnsPut32(r, 60);
            dnsPut16(r, static_cast<uint16_t>(rd2.size()));
            size_t rd2Off = r.size();
            r += rd2;
            pushPtr(r, rd2Off);
            dnsPut16(r, 1);
            dnsPut16(r, 1);
            dnsPut32(r, 60);
            dnsPut16(r, 4);
            r.push_back('\x7F');
            r.push_back('\0');
            r.push_back('\0');
            r.push_back('\x01');
            return {r};
        }
        if (q.name == "loop.test") {
            // CNAME whose target is the queried name itself (chain loop).
            std::string r = replyHeader(query, q, 0x8180, 1);
            pushPtr(r, 12);
            dnsPut16(r, 5);
            dnsPut16(r, 1);
            dnsPut32(r, 60);
            dnsPut16(r, 2);
            pushPtr(r, 12);
            return {r};
        }
        if (q.name == "ptrloop.test") {
            // Answer owner name is a compression pointer to itself.
            std::string r = replyHeader(query, q, 0x8180, 1);
            size_t ansOff = r.size();
            pushPtr(r, ansOff);
            dnsPut16(r, 1);
            dnsPut16(r, 1);
            dnsPut32(r, 60);
            dnsPut16(r, 4);
            r.push_back('\x7F');
            r.push_back('\0');
            r.push_back('\0');
            r.push_back('\x01');
            return {r};
        }
        if (q.name == "badptr.test") {
            // Answer owner name is a compression pointer past the packet end.
            std::string r = replyHeader(query, q, 0x8180, 1);
            r.push_back(static_cast<char>(0xFF));
            r.push_back(static_cast<char>(0xFF));
            dnsPut16(r, 1);
            dnsPut16(r, 1);
            dnsPut32(r, 60);
            dnsPut16(r, 4);
            r.push_back('\x7F');
            r.push_back('\0');
            r.push_back('\0');
            r.push_back('\x01');
            return {r};
        }
        if (q.name == "trunc.test") {
            // Answer record truncated after the owner name.
            std::string r = replyHeader(query, q, 0x8180, 1);
            pushPtr(r, 12);
            return {r};
        }
        if (q.name == "tc.test") {
            if (!tcp) return {replyEmpty(query, q, 0x8380)};  // QR|RD|RA|TC
            if (q.qtype == 1) return {replyAddr(query, q, true)};
            return {replyEmpty(query, q)};
        }
        if (q.name == "nxdomain.test") return {replyEmpty(query, q, 0x8183)};
        if (q.name == "timeout.test") return {};
        return {replyEmpty(query, q, 0x8183)};
    }
};

struct HostsName {
    std::string ip;
    std::string name;
};

std::vector<HostsName> readEtcHostsNames() {
    std::vector<HostsName> out;
    FILE* f = fopen("/etc/hosts", "rb");
    if (!f) return out;
    std::string data;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) data.append(buf, n);
    fclose(f);
    size_t pos = 0;
    while (pos < data.size()) {
        size_t nl = data.find('\n', pos);
        if (nl == std::string::npos) nl = data.size();
        std::string line = data.substr(pos, nl - pos);
        pos = nl + 1;
        size_t hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        std::vector<std::string> toks;
        size_t i = 0;
        while (i < line.size()) {
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
            size_t j = i;
            while (j < line.size() && line[j] != ' ' && line[j] != '\t' && line[j] != '\r') ++j;
            if (j > i) toks.push_back(line.substr(i, j - i));
            i = j;
        }
        if (toks.size() < 2) continue;
        for (size_t k = 1; k < toks.size(); ++k) out.push_back({toks[0], toks[k]});
    }
    return out;
}

// IPv6 literals, bracketed literals, IPv4-mapped IPv6, localhost fallback to
// ::1, trailing-dot/uppercase localhost, and IPv6 failure paths.
void testIpv6Connect(const TempDir& dir) {
    const std::string ctx = "ipv6";
    runNativeClientSuccess(dir, "::1", "ipv6_loopback", patternData(9000, 61), true);
    runNativeClientSuccess(dir, "[::1]", "ipv6_brackets", patternData(5000, 62), true);
    runNativeClientSuccess(dir, "0:0:0:0:0:0:0:1", "ipv6_full", patternData(2000, 63), true);
    runNativeClientSuccess(dir, "::FFFF:127.0.0.1", "ipv6_mapped_v4", patternData(2000, 64), false);
    // localhost tries 127.0.0.1 first; with only an IPv6 listener it must fall
    // back to ::1.
    runNativeClientSuccess(dir, "localhost", "localhost_v6_fallback", patternData(3000, 65), true);
    runNativeClientSuccess(dir, "LOCALHOST.", "localhost_dot_case", patternData(1500, 66), false);
    int refused6 = pickFreePort6();
    runNativeClientFailure(dir, "::1", refused6, "connect=err:connect: Connection refused",
                           "ipv6_refused");
    runNativeClientFailure(dir, "[::1]", refused6, "connect=err:connect: Connection refused",
                           "ipv6_refused_brackets");
    const char* bad[] = {"::g", "1:2:3:4:5:6:7:8:9", "[::1", "1:2:3:4:5:6:7", "::1::2",
                         "[127.0.0.1]", "1:2:3:4:5:6:7:8:", "[]", "[::1]x"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        runNativeClientFailure(dir, bad[i], 80,
                               std::string("connect=err:connect: cannot resolve host ") + bad[i],
                               "bad_ipv6_" + std::to_string(i));
    }
    check(true, ctx + ": ipv6 literal/failure probes completed");
}

// Names in /etc/hosts (non-localhost aliases) must resolve via the hosts file
// and take precedence over DNS (zero mock DNS queries).
void testEtcHosts(const TempDir& dir) {
    const std::string ctx = "etc_hosts";
    std::vector<HostsName> names = readEtcHostsNames();
    std::string v6Name;
    std::string v4Name;
    for (const HostsName& e : names) {
        if (e.name == "localhost") continue;
        if (v6Name.empty() && e.ip == "::1") v6Name = e.name;
        if (v4Name.empty() && e.ip.rfind("127.", 0) == 0) v4Name = e.name;
    }
    check(!v6Name.empty(),
          ctx + ": /etc/hosts has no ::1 alias besides localhost (e.g. ip6-localhost)");
    check(!v4Name.empty(),
          ctx + ": /etc/hosts has no 127.x alias besides localhost (e.g. raspberrypi)");
    MockDns mock;
    std::string resolv = writeTextFile(dir, "resolv_hosts.conf", "nameserver 127.0.0.1\n");
    EnvPairs env = {{"H_RESOLV_CONF", resolv}, {"H_DNS_PORT", std::to_string(mock.port)}};
    if (!v6Name.empty()) {
        runNativeClientSuccess(dir, v6Name, "etc_hosts_v6", patternData(3000, 51), true,
                               INADDR_ANY, env);
        std::string upper = v6Name;
        for (char& c : upper) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
        runNativeClientSuccess(dir, upper, "etc_hosts_v6_upper", patternData(1000, 52), true,
                               INADDR_ANY, env);
    }
    if (!v4Name.empty()) {
        runNativeClientSuccess(dir, v4Name, "etc_hosts_v4", patternData(2500, 53), false,
                               INADDR_ANY, env);
    }
    check(mock.udpQueries.load() == 0,
          ctx + ": /etc/hosts hits must not query DNS (got " +
              std::to_string(mock.udpQueries.load()) + " queries)");
}

// Mock-DNS resolution: A/AAAA, CNAME (single and chained, compressed names
// and owner pointers), case/trailing-dot normalization, wrong-ID rejection,
// TC -> DNS-over-TCP fallback, NXDOMAIN, CNAME loop, compression-pointer
// loops/out-of-bounds/truncation, timeout retry, no-nameserver and
// multi-nameserver fallback.
void testDnsResolution(const TempDir& dir) {
    const std::string ctx = "dns";
    MockDns mock;
    std::string resolv = writeTextFile(dir, "resolv_dns.conf", "nameserver 127.0.0.1\n");
    EnvPairs env = {{"H_RESOLV_CONF", resolv}, {"H_DNS_PORT", std::to_string(mock.port)}};
    {
        Listener v4;
        runNativeClientSuccess(dir, "v4.test", "dns_a", patternData(6000, 71), false,
                               INADDR_LOOPBACK, env);
        check(mock.saw("v4.test/1"), ctx + ": mock did not see the A query for v4.test");
        check(mock.saw("v4.test/28"), ctx + ": mock did not see the AAAA query for v4.test");
    }
    {
        Listener v4;
        runNativeClientSuccess(dir, "V4.Test.", "dns_case_dot", patternData(2000, 72), false,
                               INADDR_LOOPBACK, env);
        check(mock.saw("v4.test/1"),
              ctx + ": hostname was not lowercased/trailing-dot-stripped before the query");
    }
    {
        runNativeClientSuccess(dir, "v6.test", "dns_aaaa", patternData(4000, 73), true, INADDR_ANY,
                               env);
        check(mock.saw("v6.test/28"), ctx + ": mock did not see the AAAA query for v6.test");
        check(mock.saw("v6.test/1"), ctx + ": mock did not see the A query for v6.test");
    }
    {
        // A -> 127.0.0.1 (nothing listening there), AAAA -> ::1: the client
        // must try the addresses in order and fall back to the IPv6 answer.
        runNativeClientSuccess(dir, "both.test", "dns_a_then_aaaa", patternData(3000, 74), true,
                               INADDR_ANY, env);
        check(mock.saw("both.test/1") && mock.saw("both.test/28"),
              ctx + ": both.test A/AAAA queries missing");
    }
    {
        Listener v4;
        runNativeClientSuccess(dir, "cname.test", "dns_cname", patternData(3500, 75), false,
                               INADDR_LOOPBACK, env);
        check(mock.saw("cname.test/1"), ctx + ": cname.test query missing");
    }
    {
        Listener v4;
        runNativeClientSuccess(dir, "chain.test", "dns_cname_chain", patternData(1500, 76), false,
                               INADDR_LOOPBACK, env);
        check(mock.saw("chain.test/1"), ctx + ": chain.test query missing");
    }
    {
        Listener v4;
        runNativeClientSuccess(dir, "badid.test", "dns_badid", patternData(1200, 77), false,
                               INADDR_LOOPBACK, env);
    }
    {
        Listener v4;
        int before = mock.tcpQueries.load();
        runNativeClientSuccess(dir, "tc.test", "dns_tc_tcp_fallback", patternData(1300, 78), false,
                               INADDR_LOOPBACK, env);
        check(mock.tcpQueries.load() > before,
              ctx + ": TC-truncated UDP reply did not trigger DNS-over-TCP fallback");
        check(mock.saw("tcp:tc.test/1"), ctx + ": mock TCP handler did not see tc.test");
    }
    {
        Listener v4;
        const int port = v4.port;
        runNativeClientFailure(dir, "loop.test", port,
                               "connect=err:connect: cannot resolve host loop.test",
                               "dns_cname_loop", env);
        runNativeClientFailure(dir, "ptrloop.test", port,
                               "connect=err:connect: cannot resolve host ptrloop.test",
                               "dns_ptr_loop", env);
        runNativeClientFailure(dir, "badptr.test", port,
                               "connect=err:connect: cannot resolve host badptr.test",
                               "dns_bad_ptr", env);
        runNativeClientFailure(dir, "trunc.test", port,
                               "connect=err:connect: cannot resolve host trunc.test",
                               "dns_truncated", env);
        runNativeClientFailure(dir, "nxdomain.test", port,
                               "connect=err:connect: cannot resolve host nxdomain.test",
                               "dns_nxdomain", env);
        check(mock.saw("nxdomain.test/1"), ctx + ": nxdomain.test query missing");
    }
    {
        // H_RESOLV_CONF with no nameserver lines fails immediately (no query).
        std::string empty = writeTextFile(dir, "resolv_nons.conf",
                                          "# no nameserver here\nsearch example.test\n");
        int before = mock.udpQueries.load();
        EnvPairs envNoNs = {{"H_RESOLV_CONF", empty}, {"H_DNS_PORT", std::to_string(mock.port)}};
        long long t0 = nowMs();
        runNativeClientFailure(dir, "noresolv.test", 80,
                               "connect=err:connect: cannot resolve host noresolv.test",
                               "dns_no_nameserver", envNoNs);
        long long dt = nowMs() - t0;
        check(mock.udpQueries.load() == before,
              ctx + ": no-nameserver config must not send DNS queries");
        check(dt < 1000, ctx + ": no-nameserver failure took too long (" + std::to_string(dt) +
                               " ms)");
        // H_RESOLV_CONF pointing at a missing file behaves the same.
        EnvPairs envMissing = {{"H_RESOLV_CONF", dir.path + "/does-not-exist.conf"},
                               {"H_DNS_PORT", std::to_string(mock.port)}};
        runNativeClientFailure(dir, "noresolv.test", 80,
                               "connect=err:connect: cannot resolve host noresolv.test",
                               "dns_missing_resolv", envMissing);
    }
    {
        // First nameserver is unreachable (ICMP port unreachable on loopback),
        // second one answers.
        std::string multi = writeTextFile(dir, "resolv_multi.conf",
                                          "nameserver 127.0.0.2\nnameserver 127.0.0.1\n");
        EnvPairs envMulti = {{"H_RESOLV_CONF", multi}, {"H_DNS_PORT", std::to_string(mock.port)}};
        Listener v4;
        runNativeClientSuccess(dir, "v4.test", "dns_multi_server", patternData(800, 79), false,
                               INADDR_LOOPBACK, envMulti);
    }
    {
        // IPv6 nameserver entry ("nameserver ::1") shares the H_DNS_PORT.
        check(mock.udp6Fd >= 0, ctx + ": mock could not bind an IPv6 UDP listener on ::1");
        std::string resolv6 = writeTextFile(dir, "resolv_v6.conf", "nameserver ::1\n");
        EnvPairs env6 = {{"H_RESOLV_CONF", resolv6}, {"H_DNS_PORT", std::to_string(mock.port)}};
        Listener v4;
        runNativeClientSuccess(dir, "v4.test", "dns_v6_nameserver", patternData(700, 80), false,
                               INADDR_LOOPBACK, env6);
    }
    {
        // No reply: A query is retried (2 x 1 s) and the AAAA query is skipped
        // because no server answered the A query at all.
        Listener unused;
        auto bytes = buildNativeClient("timeout.test", static_cast<uint64_t>(unused.port));
        std::string path = writeElf(dir, "client_fail_dns_timeout.elf", bytes);
        long long t0 = nowMs();
        Child child = spawnElf(path, env);
        expectExactLines(child, {"connect=err:connect: cannot resolve host timeout.test"},
                         "native_client_fail_dns_timeout", 2);
        long long dt = nowMs() - t0;
        check(dt >= 1500, ctx + ": timeout test returned too early (" + std::to_string(dt) +
                               " ms); expected >= 1500 ms for 2 x 1 s retries");
        check(dt <= 8000, ctx + ": timeout test took too long (" + std::to_string(dt) + " ms)");
        check(mock.saw("timeout.test/1"), ctx + ": timeout.test A query not observed");
        check(!mock.saw("timeout.test/28"),
              ctx + ": AAAA query must be skipped after the A query timed out on every server");
    }
}

// Misc error / clamp / Unit-layout probe.  A host listener occupies one port;
// another ephemeral port is closed so connect gets ECONNREFUSED.
void testMiscProbe(const TempDir& dir) {
    const std::string ctx = "misc_probe";
    Listener occupied(INADDR_ANY);
    int refusedPort = pickFreePort(INADDR_LOOPBACK);
    check(refusedPort != occupied.port, ctx + ": refused port equals occupied port");
    auto bytes = buildMiscProbe(static_cast<uint64_t>(occupied.port),
                                static_cast<uint64_t>(refusedPort));
    std::string path = writeElf(dir, "misc_probe.elf", bytes);
    Child child = spawnElf(path);
    std::vector<std::string> patterns = {
        "listen_neg=err:invalid port",
        "listen_big=err:invalid port",
        "accept_bad=err:accept: Bad file descriptor",
        "read_bad=err:read: Bad file descriptor",
        "write_bad=err:write: Bad file descriptor",
        "close_bad=err:close: Bad file descriptor",
        "host_bad=err:connect: cannot resolve host not-an-ip",
        "host_bad2=err:connect: cannot resolve host 127.0.0.999",
        "host_bad3=err:connect: cannot resolve host 1.2.3",
        "host_bad4=err:connect: cannot resolve host ",
        "host_bad5=err:connect: cannot resolve host 127.0.0.1 ",
        "port_bad=err:connect: invalid port",
        "port_bad2=err:connect: invalid port",
        "bind_occupied=err:bind: Address already in use",
        "conn_refused=err:connect: Connection refused",
        "listen_zero=ok:#",
        "close_zero=ok",
        "close_zero_again=err:close: Bad file descriptor",
        "write_empty=ok",
        "read_zero_badfd=err:read: Bad file descriptor",
        "read_neg_badfd=err:read: Bad file descriptor",
        "read_huge_badfd=err:read: Bad file descriptor",
    };
    expectExactLines(child, patterns, ctx, 0);
}

}  // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    signal(SIGPIPE, SIG_IGN);
    TempDir tmp;
    int groups = 0;
    try {
        printf("[test] native client 127.0.0.1\n");
        runNativeClientSuccess(tmp, "127.0.0.1", "ipv4", patternData(10000, 11));
        ++groups;
        printf("[test] native client localhost\n");
        runNativeClientSuccess(tmp, "localhost", "localhost", patternData(5000, 23));
        ++groups;
        printf("[test] write after peer close (no SIGPIPE)\n");
        testWriteAfterPeerClose(tmp);
        ++groups;
        printf("[test] tcp_read maxBytes 0/negative/huge clamp\n");
        testReadZeroAndClamp(tmp);
        ++groups;
        printf("[test] SO_REUSEADDR re-listen\n");
        testReuseAddr(tmp);
        ++groups;
        printf("[test] echo empty/small/1MiB+\n");
        testEchoSmallAndLarge(tmp);
        ++groups;
        printf("[test] echo maxBytes chunking (7)\n");
        testEchoChunkedMaxRead(tmp);
        ++groups;
        printf("[test] native client error paths\n");
        testNativeClientFailures(tmp);
        ++groups;
        printf("[test] misc errors (invalid fds/ports/hosts, bind occupied, clamps)\n");
        testMiscProbe(tmp);
        ++groups;
        printf("[test] IPv6 literals, brackets, mapped IPv4, localhost fallback\n");
        testIpv6Connect(tmp);
        ++groups;
        printf("[test] /etc/hosts names (IPv4/IPv6, case-insensitive, DNS precedence)\n");
        testEtcHosts(tmp);
        ++groups;
        printf("[test] DNS resolution (mock server: A/AAAA/CNAME/TC/TCP/errors)\n");
        testDnsResolution(tmp);
        ++groups;
    } catch (const TestFailure& e) {
        fprintf(stderr, "FAIL: %s\n", e.what());
        fprintf(stderr, "rt_net_test: FAILED after %lld checks (%d groups passed)\n", gChecks, groups);
        return 1;
    } catch (const std::exception& e) {
        fprintf(stderr, "UNEXPECTED EXCEPTION: %s\n", e.what());
        fprintf(stderr, "rt_net_test: FAILED after %lld checks (%d groups passed)\n", gChecks, groups);
        return 1;
    }
    printf("rt_net_test: all %lld checks passed (%d groups)\n", gChecks, groups);
    return 0;
}
