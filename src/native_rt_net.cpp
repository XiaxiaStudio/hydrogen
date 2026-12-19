#include "native_rt_net.hpp"

#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

// Native AArch64 runtime for Hydrogen's TCP builtins.  See native_rt_net.hpp
// for the interface contract, ABI, Result/String layout, exact error texts,
// and the list of limitations (no DNS/IPv6/TLS, etc.).
//
// Only core runtime helpers are used: h_rt_alloc, h_rt_str_concat and
// h_rt_i64_to_str; plus Linux AArch64 syscalls.  No libc, no libm, no external
// runtime, and no symbols from the other extension modules.

namespace {

using namespace a64;

constexpr uint32_t kSysSocket = 198;
constexpr uint32_t kSysBind = 200;
constexpr uint32_t kSysListen = 201;
constexpr uint32_t kSysAccept = 202;
constexpr uint32_t kSysConnect = 203;
constexpr uint32_t kSysSendto = 206;
constexpr uint32_t kSysRecvfrom = 207;
constexpr uint32_t kSysSetsockopt = 208;
constexpr uint32_t kSysClose = 57;

constexpr uint64_t kMaxRead = 1u << 20;  // 1 MiB
constexpr uint64_t kMsgNoSignal = 0x4000;
constexpr uint64_t kEintrNeg = static_cast<uint64_t>(-4);  // -EINTR

// Stack helpers (same style as native_rt_io.cpp): push X29/X30 first, then
// register pairs (a trailing odd register is paired with XZR).  SP stays
// 16-byte aligned throughout.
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

// Emits a read-only H String (u64 length header + bytes + trailing NUL) under
// an explicit data label.  All module data labels use the h_net_ prefix.
std::string addNetString(Asm& a, const std::string& label, const std::string& s) {
    a.dataAlign(8);
    a.dataBind(label);
    uint64_t len = s.size();
    // u64 length header, little-endian (two u32 data words).
    a.dataDword(static_cast<uint32_t>(len & 0xFFFFFFFFu));
    a.dataDword(static_cast<uint32_t>(len >> 32));
    // Bytes are emitted verbatim (one byte per character), then a NUL.
    for (unsigned char c : s) a.data.push_back(c);
    a.data.push_back(0);  // NUL terminator (not required by H strings; harmless)
    return label;
}

// Linux errno -> glibc strerror() texts, limited to errors that socket and
// descriptor syscalls can realistically return.  Texts were taken verbatim
// from glibc on the target Linux/AArch64 host.
struct ErrnoText {
    int err;
    const char* name;
    const char* text;
};

constexpr ErrnoText kErrnoTexts[] = {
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

}  // namespace

void emitNativeTcpRuntime(Asm& a) {
    // -----------------------------------------------------------------------
    // Static data (all labels prefixed h_net_).
    // -----------------------------------------------------------------------
    const std::string sEmpty = addNetString(a, "h_net_empty_str", "");
    const std::string sLocalhost = addNetString(a, "h_net_localhost", "localhost");
    const std::string sInvalidPort = addNetString(a, "h_net_msg_invalid_port", "invalid port");
    const std::string sConnInvalidPort =
        addNetString(a, "h_net_msg_connect_invalid_port", "connect: invalid port");
    const std::string sCannotResolve =
        addNetString(a, "h_net_prefix_cannot_resolve", "connect: cannot resolve host ");
    const std::string sSocketPrefix = addNetString(a, "h_net_prefix_socket", "socket: ");
    const std::string sBindPrefix = addNetString(a, "h_net_prefix_bind", "bind: ");
    const std::string sListenPrefix = addNetString(a, "h_net_prefix_listen", "listen: ");
    const std::string sAcceptPrefix = addNetString(a, "h_net_prefix_accept", "accept: ");
    const std::string sReadPrefix = addNetString(a, "h_net_prefix_read", "read: ");
    const std::string sWritePrefix = addNetString(a, "h_net_prefix_write", "write: ");
    const std::string sClosePrefix = addNetString(a, "h_net_prefix_close", "close: ");
    const std::string sConnectPrefix = addNetString(a, "h_net_prefix_connect", "connect: ");
    const std::string sUnknownError =
        addNetString(a, "h_net_msg_unknown_error", "Unknown error ");

    std::vector<std::pair<int, std::string>> errnoLabels;
    errnoLabels.reserve(std::size(kErrnoTexts));
    for (const ErrnoText& e : kErrnoTexts) {
        std::string label = std::string("h_net_errmsg_") + e.name;
        addNetString(a, label, e.text);
        errnoLabels.emplace_back(e.err, std::move(label));
    }

    // Loads an H String pointer (static header + 8) into reg.
    auto hstr = [&](int reg, const std::string& header) {
        a.movAbs(reg, header);
        a.addi(reg, reg, 8);
    };
    // Loads a 64-bit immediate (readability helper; same as a.movImm).
    auto imm = [&](int reg, uint64_t v) { a.movImm(reg, v); };

    // =======================================================================
    // Internal helpers
    // =======================================================================

    // h_rt_tcp_make_block(x0=tag, x1=payload) -> x0=16-byte Result block
    {
        a.bind("h_rt_tcp_make_block");
        saveRegs(a, {X19, X20});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.movz(X0, 16);
        a.bl("h_rt_alloc");
        a.str(X19, X0, 0);
        a.str(X20, X0, 8);
        restoreRegs(a, {X19, X20});
        a.ret();
    }

    // h_rt_tcp_make_err1(x0=message String) -> x0=Result Err(message)
    {
        a.bind("h_rt_tcp_make_err1");
        a.mov(X1, X0);
        a.movz(X0, 1);
        a.b("h_rt_tcp_make_block");
    }

    // h_rt_tcp_errno_msg(x0=positive errno) -> x0=H String with strerror text
    {
        a.bind("h_rt_tcp_errno_msg");
        saveRegs(a, {X19, X20});
        a.mov(X19, X0);
        std::string fallback = a.newLabel("em_fallback");
        std::string ret = a.newLabel("em_ret");
        std::vector<std::string> targets;
        targets.reserve(errnoLabels.size());
        for (const auto& entry : errnoLabels) {
            std::string t = a.newLabel("em_e" + std::to_string(entry.first));
            a.cmpi(X0, static_cast<uint32_t>(entry.first));
            a.bcond(EQ, t);
            targets.push_back(std::move(t));
        }
        a.b(fallback);
        for (size_t i = 0; i < errnoLabels.size(); ++i) {
            a.bind(targets[i]);
            hstr(X0, errnoLabels[i].second);
            a.b(ret);
        }
        a.bind(fallback);
        // "Unknown error " + decimal(errno)
        a.mov(X0, X19);
        a.bl("h_rt_i64_to_str");
        a.mov(X20, X0);
        hstr(X0, sUnknownError);
        a.mov(X1, X20);
        a.bl("h_rt_str_concat");
        a.bind(ret);
        restoreRegs(a, {X19, X20});
        a.ret();
    }

    // h_rt_tcp_make_errno(x0=prefix String, x1=negative errno)
    //     -> x0=Result Err(prefix + strerror(-x1))
    {
        a.bind("h_rt_tcp_make_errno");
        saveRegs(a, {X19, X20});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.neg(X0, X20);  // positive errno
        a.bl("h_rt_tcp_errno_msg");
        a.mov(X1, X0);
        a.mov(X0, X19);
        a.bl("h_rt_str_concat");
        a.mov(X1, X0);
        a.movz(X0, 1);
        a.bl("h_rt_tcp_make_block");
        restoreRegs(a, {X19, X20});
        a.ret();
    }

    // h_rt_tcp_str_from_buf(x0=src, x1=len) -> x0=H String (copied bytes)
    {
        a.bind("h_rt_tcp_str_from_buf");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.addi(X0, X20, 8);
        a.bl("h_rt_alloc");
        a.mov(X21, X0);  // header base
        a.str(X20, X21, 0);
        a.movz(X22, 0);  // index
        std::string loop = a.newLabel("s2b_loop");
        std::string done = a.newLabel("s2b_done");
        a.bind(loop);
        a.cmp(X22, X20);
        a.bcond(GE, done);
        a.add(X9, X19, X22);
        a.ldrb(X10, X9, 0);
        a.addi(X11, X21, 8);
        a.add(X11, X11, X22);
        a.strb(X10, X11, 0);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(done);
        a.addi(X0, X21, 8);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_tcp_parse_host(x0=host String) -> x0=packed IPv4, x1=ok(0/1)
    // Packed form: octet0 in bits 0..7, octet1 in bits 8..15, octet2 in bits
    // 16..23, octet3 in bits 24..31.  Shifting the packed word left by 32
    // yields the network-order address bytes in a little-endian 64-bit store.
    // Accepts exact "localhost" and strict dotted-quad IPv4 literals.
    {
        a.bind("h_rt_tcp_parse_host");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.mov(X19, X0);          // host bytes
        a.ldur(X20, X19, -8);    // host length
        std::string notLocal = a.newLabel("ph_notlocal");
        std::string localOk = a.newLabel("ph_localok");
        std::string lhLoop = a.newLabel("ph_lh_loop");
        std::string octOuter = a.newLabel("ph_oct_outer");
        std::string octDigits = a.newLabel("ph_oct_digits");
        std::string octEnd = a.newLabel("ph_oct_end");
        std::string atDot = a.newLabel("ph_at_dot");
        std::string fail = a.newLabel("ph_fail");
        std::string ret = a.newLabel("ph_ret");

        // "localhost" (exact, 9 bytes) -> 127.0.0.1
        a.cmpi(X20, 9);
        a.bcond(NE, notLocal);
        hstr(X26, sLocalhost);
        a.movz(X21, 0);
        a.bind(lhLoop);
        a.cmpi(X21, 9);
        a.bcond(GE, localOk);
        a.add(X9, X19, X21);
        a.ldrb(X10, X9, 0);
        a.add(X11, X26, X21);
        a.ldrb(X12, X11, 0);
        a.cmp(X10, X12);
        a.bcond(NE, notLocal);
        a.addi(X21, X21, 1);
        a.b(lhLoop);
        a.bind(localOk);
        imm(X0, 0x0100007FULL);  // 127.0.0.1 in packed form
        a.movz(X1, 1);
        a.b(ret);

        a.bind(notLocal);
        a.movz(X21, 0);  // i (byte index)
        a.movz(X22, 0);  // packed address
        a.movz(X23, 0);  // octet index (0..3)
        a.bind(octOuter);
        a.movz(X24, 0);  // digit count
        a.movz(X25, 0);  // octet value
        a.bind(octDigits);
        a.cmp(X21, X20);
        a.bcond(GE, octEnd);
        a.add(X9, X19, X21);
        a.ldrb(X26, X9, 0);
        a.cmpi(X26, 46);  // '.'
        a.bcond(EQ, octEnd);
        a.cmpi(X26, 48);
        a.bcond(LT, fail);
        a.cmpi(X26, 57);
        a.bcond(GT, fail);
        a.cmpi(X24, 3);
        a.bcond(GE, fail);
        a.movz(X9, 10);
        a.mul(X25, X25, X9);
        a.subi(X26, X26, 48);
        a.add(X25, X25, X26);
        a.cmpi(X25, 255);
        a.bcond(GT, fail);
        a.addi(X24, X24, 1);
        a.addi(X21, X21, 1);
        a.b(octDigits);
        a.bind(octEnd);
        a.cbz(X24, fail);  // empty octet
        a.movz(X9, 8);
        a.mul(X27, X23, X9);
        a.lslv(X25, X25, X27);
        a.orr(X22, X22, X25);
        a.addi(X23, X23, 1);
        a.cmp(X21, X20);
        a.bcond(NE, atDot);
        // At end of string: exactly four octets must have been parsed.
        a.cmpi(X23, 4);
        a.bcond(NE, fail);
        a.mov(X0, X22);
        a.movz(X1, 1);
        a.b(ret);
        a.bind(atDot);
        // A dot follows the octet: valid only before the fourth octet.
        a.cmpi(X23, 4);
        a.bcond(GE, fail);
        a.addi(X21, X21, 1);
        a.b(octOuter);

        a.bind(fail);
        a.movz(X0, 0);
        a.movz(X1, 0);
        a.bind(ret);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // =======================================================================
    // Public: tcp_listen
    // =======================================================================

    // h_rt_tcp_listen(x0=port Int) -> x0=Result<Int,String>
    // Local frame (32 bytes, 16-byte aligned):
    //   [SP+0..15]  struct sockaddr_in
    //   [SP+16..19] int one = 1 (for SO_REUSEADDR)
    {
        a.bind("h_rt_tcp_listen");
        saveRegs(a, {X19, X20, X21});
        a.subi(SP, SP, 32);
        a.mov(X19, X0);  // port
        std::string invalid = a.newLabel("tl_invalid");
        std::string socketFail = a.newLabel("tl_socketfail");
        std::string bindFail = a.newLabel("tl_bindfail");
        std::string listenFail = a.newLabel("tl_listenfail");
        std::string ret = a.newLabel("tl_ret");

        // Port range check (signed): 0 <= port <= 65535.
        a.cmpi(X19, 0);
        a.bcond(LT, invalid);
        imm(X9, 65535);
        a.cmp(X19, X9);
        a.bcond(GT, invalid);

        // socket(AF_INET=2, SOCK_STREAM=1, 0)
        a.movz(X0, 2);
        a.movz(X1, 1);
        a.movz(X2, 0);
        a.movz(X8, kSysSocket);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, socketFail);
        a.mov(X20, X0);  // fd

        // one = 1; setsockopt(fd, SOL_SOCKET=1, SO_REUSEADDR=2, &one, 4)
        a.movz(X9, 1);
        a.str(X9, SP, 16);
        a.mov(X0, X20);
        a.movz(X1, 1);
        a.movz(X2, 2);
        a.addi(X3, SP, 16);
        a.movz(X4, 4);
        a.movz(X5, 0);
        a.movz(X8, kSysSetsockopt);
        a.svc(0);
        // Return value intentionally ignored (matches runtime/h_runtime.hpp).

        // sockaddr_in: zero 16 bytes, family=AF_INET(2) LE, port big-endian.
        a.str(XZR, SP, 0);
        a.str(XZR, SP, 8);
        a.movz(X9, 2);
        a.strb(X9, SP, 0);
        a.movz(X10, 8);
        a.lsrv(X11, X19, X10);  // port >> 8
        a.strb(X11, SP, 2);
        imm(X12, 0xFF);
        a.and_(X11, X19, X12);  // port & 0xff
        a.strb(X11, SP, 3);

        // bind(fd, &addr, 16)
        a.mov(X0, X20);
        a.addi(X1, SP, 0);
        a.movz(X2, 16);
        a.movz(X8, kSysBind);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, bindFail);

        // listen(fd, 128)
        a.mov(X0, X20);
        a.movz(X1, 128);
        a.movz(X8, kSysListen);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, listenFail);

        // Ok(fd)
        a.mov(X1, X20);
        a.movz(X0, 0);
        a.bl("h_rt_tcp_make_block");
        a.b(ret);

        a.bind(invalid);
        hstr(X0, sInvalidPort);
        a.bl("h_rt_tcp_make_err1");
        a.b(ret);

        a.bind(socketFail);
        a.mov(X1, X0);
        hstr(X0, sSocketPrefix);
        a.bl("h_rt_tcp_make_errno");
        a.b(ret);

        a.bind(bindFail);
        a.mov(X21, X0);  // negative errno
        a.mov(X0, X20);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.mov(X1, X21);
        hstr(X0, sBindPrefix);
        a.bl("h_rt_tcp_make_errno");
        a.b(ret);

        a.bind(listenFail);
        a.mov(X21, X0);
        a.mov(X0, X20);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.mov(X1, X21);
        hstr(X0, sListenPrefix);
        a.bl("h_rt_tcp_make_errno");

        a.bind(ret);
        a.addi(SP, SP, 32);
        restoreRegs(a, {X19, X20, X21});
        a.ret();
    }

    // =======================================================================
    // Public: tcp_accept
    // =======================================================================

    // h_rt_tcp_accept(x0=listener Int) -> x0=Result<Int,String>
    {
        a.bind("h_rt_tcp_accept");
        saveRegs(a, {});
        std::string fail = a.newLabel("ta_fail");
        std::string ret = a.newLabel("ta_ret");
        a.movz(X1, 0);  // addr = NULL
        a.movz(X2, 0);  // addrlen = NULL
        a.movz(X8, kSysAccept);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, fail);
        a.mov(X1, X0);  // connfd
        a.movz(X0, 0);
        a.bl("h_rt_tcp_make_block");
        a.b(ret);
        a.bind(fail);
        a.mov(X1, X0);
        hstr(X0, sAcceptPrefix);
        a.bl("h_rt_tcp_make_errno");
        a.bind(ret);
        restoreRegs(a, {});
        a.ret();
    }

    // =======================================================================
    // Public: tcp_read
    // =======================================================================

    // h_rt_tcp_read(x0=fd Int, x1=maxBytes Int) -> x0=Result<String,String>
    {
        a.bind("h_rt_tcp_read");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);  // fd
        a.mov(X20, X1);  // maxBytes
        std::string doRead = a.newLabel("tr_doread");
        std::string loop = a.newLabel("tr_loop");
        std::string recvOk = a.newLabel("tr_recvok");
        std::string recvZero = a.newLabel("tr_recvzero");
        std::string recvFail = a.newLabel("tr_recvfail");
        std::string ret = a.newLabel("tr_ret");

        // C++ reference semantics: maxBytes <= 0 maps to 4096; then clamp to
        // 1 MiB.  (runtime/h_runtime.hpp tcp_read.)
        std::string positive = a.newLabel("tr_positive");
        a.cmpi(X20, 0);
        a.bcond(GT, positive);
        a.movImm(X20, 4096);
        a.bind(positive);
        imm(X9, kMaxRead);
        a.cmp(X20, X9);
        a.bcond(LE, doRead);
        a.mov(X20, X9);
        a.bind(doRead);
        a.mov(X0, X20);
        a.bl("h_rt_alloc");
        a.mov(X21, X0);  // receive buffer (size maxBytes)

        a.bind(loop);
        a.mov(X0, X19);
        a.mov(X1, X21);
        a.mov(X2, X20);
        a.movz(X3, 0);  // flags
        a.movz(X4, 0);  // src_addr = NULL
        a.movz(X5, 0);  // addrlen = NULL
        a.movz(X8, kSysRecvfrom);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GT, recvOk);
        a.bcond(EQ, recvZero);
        imm(X9, kEintrNeg);
        a.cmp(X0, X9);
        a.bcond(EQ, loop);  // EINTR -> retry
        a.b(recvFail);

        a.bind(recvOk);
        a.mov(X22, X0);  // n > 0
        a.mov(X0, X21);
        a.mov(X1, X22);
        a.bl("h_rt_tcp_str_from_buf");
        a.mov(X1, X0);
        a.movz(X0, 0);
        a.bl("h_rt_tcp_make_block");
        a.b(ret);

        // n == 0 (EOF) yields Ok("").
        a.bind(recvZero);
        hstr(X1, sEmpty);
        a.movz(X0, 0);
        a.bl("h_rt_tcp_make_block");
        a.b(ret);

        a.bind(recvFail);
        a.mov(X1, X0);  // negative errno
        hstr(X0, sReadPrefix);
        a.bl("h_rt_tcp_make_errno");

        a.bind(ret);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // =======================================================================
    // Public: tcp_write
    // =======================================================================

    // h_rt_tcp_write(x0=fd Int, x1=data String) -> x0=Result<Unit,String>
    {
        a.bind("h_rt_tcp_write");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);          // fd
        a.mov(X20, X1);          // data bytes
        a.ldur(X21, X20, -8);    // length
        a.movz(X22, 0);          // offset
        std::string loop = a.newLabel("tw_loop");
        std::string done = a.newLabel("tw_done");
        std::string sentPos = a.newLabel("tw_pos");
        std::string fail = a.newLabel("tw_fail");
        std::string ret = a.newLabel("tw_ret");

        a.bind(loop);
        a.cmp(X22, X21);
        a.bcond(GE, done);
        a.mov(X0, X19);
        a.add(X1, X20, X22);
        a.sub(X2, X21, X22);
        imm(X3, kMsgNoSignal);
        a.movz(X4, 0);  // dest_addr = NULL
        a.movz(X5, 0);  // addrlen = 0
        a.movz(X8, kSysSendto);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GT, sentPos);
        a.bcond(EQ, done);  // sendto returned 0: stop, like the C++ loop
        imm(X9, kEintrNeg);
        a.cmp(X0, X9);
        a.bcond(EQ, loop);  // EINTR -> retry
        a.b(fail);

        a.bind(sentPos);
        a.add(X22, X22, X0);
        a.b(loop);

        // All bytes sent (or zero length / sendto == 0): Ok(Unit).
        a.bind(done);
        a.movz(X0, 0);
        a.movz(X1, 0);
        a.bl("h_rt_tcp_make_block");
        a.b(ret);

        a.bind(fail);
        a.mov(X1, X0);  // negative errno
        hstr(X0, sWritePrefix);
        a.bl("h_rt_tcp_make_errno");

        a.bind(ret);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // =======================================================================
    // Public: tcp_close
    // =======================================================================

    // h_rt_tcp_close(x0=fd Int) -> x0=Result<Unit,String>
    {
        a.bind("h_rt_tcp_close");
        saveRegs(a, {});
        std::string fail = a.newLabel("tc_fail");
        std::string ret = a.newLabel("tc_ret");
        a.movz(X8, kSysClose);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, fail);
        a.movz(X0, 0);
        a.movz(X1, 0);
        a.bl("h_rt_tcp_make_block");
        a.b(ret);
        a.bind(fail);
        a.mov(X1, X0);
        hstr(X0, sClosePrefix);
        a.bl("h_rt_tcp_make_errno");
        a.bind(ret);
        restoreRegs(a, {});
        a.ret();
    }

    // =======================================================================
    // Public: tcp_connect
    // =======================================================================

    // h_rt_tcp_connect(x0=host String, x1=port Int) -> x0=Result<Int,String>
    // Local frame (32 bytes, 16-byte aligned): [SP+0..15] sockaddr_in.
    {
        a.bind("h_rt_tcp_connect");
        saveRegs(a, {X19, X20, X21, X22});
        a.subi(SP, SP, 32);
        a.mov(X19, X0);  // host String bytes
        a.mov(X20, X1);  // port
        std::string badPort = a.newLabel("tcn_badport");
        std::string badHost = a.newLabel("tcn_badhost");
        std::string hostOk = a.newLabel("tcn_hostok");
        std::string socketFail = a.newLabel("tcn_socketfail");
        std::string connectFail = a.newLabel("tcn_connectfail");
        std::string ret = a.newLabel("tcn_ret");

        // Port range check (signed): 0 <= port <= 65535.
        a.cmpi(X20, 0);
        a.bcond(LT, badPort);
        imm(X9, 65535);
        a.cmp(X20, X9);
        a.bcond(GT, badPort);

        // Resolve host to packed IPv4 (literal / localhost only).
        a.mov(X0, X19);
        a.bl("h_rt_tcp_parse_host");
        a.cbnz(X1, hostOk);
        a.b(badHost);
        a.bind(hostOk);
        a.mov(X21, X0);  // packed IPv4

        // sockaddr_in: [SP+0..1] family=2 LE; [SP+2..3] port big-endian;
        // [SP+4..7] address bytes; [SP+8..15] zero.
        // low32 = ((port>>8) | ((port&0xff)<<8)) << 16 | 2
        a.movz(X9, 8);
        a.lsrv(X10, X20, X9);  // port >> 8
        imm(X11, 0xFF);
        a.and_(X11, X20, X11);  // port & 0xff
        a.lslv(X11, X11, X9);   // << 8
        a.orr(X10, X10, X11);   // 16-bit byte-swapped port
        a.movz(X12, 16);
        a.lslv(X10, X10, X12);  // position at bits 16..31
        a.movz(X12, 2);
        a.orr(X10, X10, X12);   // | family
        a.movz(X12, 32);
        a.lslv(X9, X21, X12);   // packed IPv4 at bits 32..63
        a.orr(X9, X9, X10);
        a.str(X9, SP, 0);
        a.str(XZR, SP, 8);

        // socket(AF_INET=2, SOCK_STREAM=1, 0)
        a.movz(X0, 2);
        a.movz(X1, 1);
        a.movz(X2, 0);
        a.movz(X8, kSysSocket);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, socketFail);
        a.mov(X22, X0);  // fd

        // connect(fd, &addr, 16)
        a.mov(X0, X22);
        a.addi(X1, SP, 0);
        a.movz(X2, 16);
        a.movz(X8, kSysConnect);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, connectFail);

        // Ok(fd)
        a.mov(X1, X22);
        a.movz(X0, 0);
        a.bl("h_rt_tcp_make_block");
        a.b(ret);

        a.bind(badPort);
        hstr(X0, sConnInvalidPort);
        a.bl("h_rt_tcp_make_err1");
        a.b(ret);

        a.bind(badHost);
        // Err("connect: cannot resolve host " + host)
        hstr(X0, sCannotResolve);
        a.mov(X1, X19);
        a.bl("h_rt_str_concat");
        a.mov(X1, X0);
        a.movz(X0, 1);
        a.bl("h_rt_tcp_make_block");
        a.b(ret);

        a.bind(socketFail);
        a.mov(X1, X0);
        hstr(X0, sSocketPrefix);
        a.bl("h_rt_tcp_make_errno");
        a.b(ret);

        a.bind(connectFail);
        a.mov(X21, X0);  // negative errno
        a.mov(X0, X22);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.mov(X1, X21);
        hstr(X0, sConnectPrefix);
        a.bl("h_rt_tcp_make_errno");

        a.bind(ret);
        a.addi(SP, SP, 32);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }
}
