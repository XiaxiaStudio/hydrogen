#include "native_rt_net.hpp"

#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

// Native AArch64 runtime for Hydrogen's TCP builtins, including the pure
// syscall-based hostname resolver (IPv4/IPv6 literals, /etc/hosts,
// /etc/resolv.conf, UDP DNS with CNAME/compression handling and TCP fallback).
// See native_rt_net.hpp for the interface contract, ABI, Result/String
// layout, exact error texts, DNS policy and the list of limitations (no TLS,
// IPv6 client-connect only, etc.).
//
// Only core runtime helpers are used: h_rt_alloc, h_rt_str_concat and
// h_rt_i64_to_str; plus Linux AArch64 syscalls.  No libc, no libm, no
// getaddrinfo/resolver library, no external runtime, and no symbols from the
// other extension modules.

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
constexpr uint32_t kSysOpenat = 56;
constexpr uint32_t kSysRead = 63;
constexpr uint32_t kSysPpoll = 73;
constexpr uint32_t kSysClockGettime = 113;
constexpr uint32_t kSysGetpid = 172;
constexpr uint32_t kSysGetrandom = 278;

// Workspace layout inside h_rt_tcp_connect's 7168-byte stack frame (passed to
// the resolver helpers as `ws`).  All multi-byte fields are little-endian
// u64 slots unless noted; addresses are stored in network byte order.
constexpr uint32_t kWsSize = 7168;
constexpr uint32_t kOffServers = 0;      // 4 * 24: u64 family, 16-byte addr
constexpr uint32_t kOffSrvCnt = 96;      // u64
constexpr uint32_t kOffDnsPort = 104;    // u64
constexpr uint32_t kOffHost = 368;       // 256 bytes (normalized lowercase)
constexpr uint32_t kOffHostLen = 624;    // u64
constexpr uint32_t kOffKind = 632;       // u64: 1=v4 lit, 2=v6 lit, 3=localhost, 4=hostname
constexpr uint32_t kOffLitAddr = 640;    // 16 bytes
constexpr uint32_t kOffQuery = 656;      // 512 bytes
constexpr uint32_t kOffResp = 1168;      // 4096 bytes
constexpr uint32_t kOffCurName = 5264;   // 256 bytes
constexpr uint32_t kOffCname = 5520;     // 256 bytes
constexpr uint32_t kOffScratch = 5776;   // 256 bytes
constexpr uint32_t kOffCands = 6544;     // u64 count + 16 * 24: u64 family, 16-byte addr
constexpr uint32_t kMaxCands = 16;

// DNS resolution policy.
constexpr uint64_t kDnsTimeoutSec = 1;   // per ppoll wait / TCP read timeout
constexpr uint64_t kDnsAttempts = 2;     // UDP send attempts per query per server
constexpr uint64_t kMaxDnsServers = 4;
constexpr uint64_t kMaxCnameChain = 8;
constexpr uint64_t kDnsTypeA = 1;
constexpr uint64_t kDnsTypeCname = 5;
constexpr uint64_t kDnsTypeAaaa = 28;
constexpr uint64_t kSoRcvtimeo = 20;
constexpr uint64_t kAtFdcwd = static_cast<uint64_t>(-100);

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
    const std::string sEtcHosts = addNetString(a, "h_net_path_etc_hosts", "/etc/hosts");
    const std::string sResolvConf =
        addNetString(a, "h_net_path_resolv_conf", "/etc/resolv.conf");
    const std::string sProcEnviron =
        addNetString(a, "h_net_path_proc_environ", "/proc/self/environ");
    const std::string sEnvResolvConf =
        addNetString(a, "h_net_env_resolv_conf", "H_RESOLV_CONF");
    const std::string sEnvDnsPort = addNetString(a, "h_net_env_dns_port", "H_DNS_PORT");
    const std::string sKeywordNameserver =
        addNetString(a, "h_net_keyword_nameserver", "nameserver");
    // Loopback addresses (16 bytes, zero padded) for the "localhost" alias.
    a.dataAlign(8);
    a.dataBind("h_net_addr_v4_loopback");
    for (unsigned char c : {127, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0})
        a.data.push_back(c);
    a.dataAlign(8);
    a.dataBind("h_net_addr_v6_loopback");
    for (int i = 0; i < 15; ++i) a.data.push_back(0);
    a.data.push_back(1);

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

    // Materializes base + off into rd.  addi encodes 12-bit unsigned
    // immediates only, so larger offsets are split into <=4095 chunks.  Can
    // move SP into a GPR (rd != SP) whenever rn is SP.
    auto lea = [&](int rd, int rn, uint32_t off) {
        uint32_t first = off > 4095u ? 4095u : off;
        a.addi(rd, rn, first);
        off -= first;
        while (off != 0) {
            uint32_t chunk = off > 4095u ? 4095u : off;
            a.addi(rd, rd, chunk);
            off -= chunk;
        }
    };
    // Scaled-offset / unscaled-offset memory accessors that accept any
    // non-negative offset.  X16 is reserved as an address scratch; never pass
    // X16 as rt.
    auto ldrbAt = [&](int rt, int rn, int32_t off) {
        if (off >= 0 && off <= 4095) {
            a.ldrb(rt, rn, static_cast<uint32_t>(off));
        } else {
            lea(X16, rn, static_cast<uint32_t>(off));
            a.ldrb(rt, X16, 0);
        }
    };
    auto cmpImm = [&](int rn, uint64_t v) {
        if (v <= 4095) {
            a.cmpi(rn, static_cast<uint32_t>(v));
        } else {
            a.movImm(X16, v);
            a.cmp(rn, X16);
        }
    };
    // SP adjustments larger than the 12-bit addi/subi immediate.
    auto spSub = [&](uint32_t n) {
        while (n != 0) {
            uint32_t chunk = n > 4095u ? 4095u : n;
            a.subi(SP, SP, chunk);
            n -= chunk;
        }
    };
    auto spAdd = [&](uint32_t n) {
        while (n != 0) {
            uint32_t chunk = n > 4095u ? 4095u : n;
            a.addi(SP, SP, chunk);
            n -= chunk;
        }
    };
    // rd = SP + rm (a.add with SP as Rn would encode XZR).
    auto addSp = [&](int rd, int rm) {
        if (rd == rm) {
            a.mov(X16, rm);
            a.addi(rd, SP, 0);
            a.add(rd, rd, X16);
        } else {
            a.addi(rd, SP, 0);
            a.add(rd, rd, rm);
        }
    };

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
    // h_rt_tcp_memeq(x0=a, x1=b, x2=len) -> x0=1 equal / 0 different
    {
        a.bind("h_rt_tcp_memeq");
        std::string loop = a.newLabel("meq_loop");
        std::string diff = a.newLabel("meq_diff");
        std::string done = a.newLabel("meq_done");
        a.movz(X9, 0);
        a.bind(loop);
        a.cmp(X9, X2);
        a.bcond(GE, done);
        a.add(X10, X0, X9);
        a.ldrb(X11, X10, 0);
        a.add(X12, X1, X9);
        a.ldrb(X13, X12, 0);
        a.cmp(X11, X13);
        a.bcond(NE, diff);
        a.addi(X9, X9, 1);
        a.b(loop);
        a.bind(done);
        a.movz(X0, 1);
        a.ret();
        a.bind(diff);
        a.movz(X0, 0);
        a.ret();
    }

    // h_rt_tcp_memeq_ci(x0=a, x1=b, x2=len) -> x0=1 equal / 0 different
    // ASCII case-insensitive comparison.
    {
        a.bind("h_rt_tcp_memeq_ci");
        std::string loop = a.newLabel("meqi_loop");
        std::string diff = a.newLabel("meqi_diff");
        std::string done = a.newLabel("meqi_done");
        std::string noUpA = a.newLabel("meqi_noupa");
        std::string noUpB = a.newLabel("meqi_noupb");
        a.movz(X9, 0);
        a.bind(loop);
        a.cmp(X9, X2);
        a.bcond(GE, done);
        a.add(X10, X0, X9);
        a.ldrb(X11, X10, 0);
        a.add(X12, X1, X9);
        a.ldrb(X13, X12, 0);
        a.cmpi(X11, 65);
        a.bcond(LT, noUpA);
        a.cmpi(X11, 90);
        a.bcond(GT, noUpA);
        a.addi(X11, X11, 32);
        a.bind(noUpA);
        a.cmpi(X13, 65);
        a.bcond(LT, noUpB);
        a.cmpi(X13, 90);
        a.bcond(GT, noUpB);
        a.addi(X13, X13, 32);
        a.bind(noUpB);
        a.cmp(X11, X13);
        a.bcond(NE, diff);
        a.addi(X9, X9, 1);
        a.b(loop);
        a.bind(done);
        a.movz(X0, 1);
        a.ret();
        a.bind(diff);
        a.movz(X0, 0);
        a.ret();
    }

    // h_rt_tcp_memcpy(x0=dst, x1=src, x2=len) -> x0=dst
    {
        a.bind("h_rt_tcp_memcpy");
        std::string loop = a.newLabel("mc_loop");
        std::string done = a.newLabel("mc_done");
        a.movz(X9, 0);
        a.bind(loop);
        a.cmp(X9, X2);
        a.bcond(GE, done);
        a.add(X10, X0, X9);
        a.add(X11, X1, X9);
        a.ldrb(X12, X11, 0);
        a.strb(X12, X10, 0);
        a.addi(X9, X9, 1);
        a.b(loop);
        a.bind(done);
        a.ret();
    }

    // h_rt_tcp_memzero(x0=dst, x1=len)
    {
        a.bind("h_rt_tcp_memzero");
        std::string loop = a.newLabel("mz_loop");
        std::string done = a.newLabel("mz_done");
        a.movz(X9, 0);
        a.bind(loop);
        a.cmp(X9, X1);
        a.bcond(GE, done);
        a.add(X10, X0, X9);
        a.strb(XZR, X10, 0);
        a.addi(X9, X9, 1);
        a.b(loop);
        a.bind(done);
        a.ret();
    }

    // h_rt_tcp_parse_ipv4(x0=ptr, x1=len, x2=out4) -> x0=1 ok / 0 fail
    // Strict dotted-quad: exactly four decimal octets 0..255 (1-3 digits,
    // leading zeros read as decimal), no trailing dot, input length 1..15.
    // Output bytes are in network order.
    {
        a.bind("h_rt_tcp_parse_ipv4");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X21, X2);
        std::string outer = a.newLabel("pi4_outer");
        std::string digits = a.newLabel("pi4_digits");
        std::string octEnd = a.newLabel("pi4_octend");
        std::string atDot = a.newLabel("pi4_atdot");
        std::string fail = a.newLabel("pi4_fail");
        std::string ok = a.newLabel("pi4_ok");
        std::string ret = a.newLabel("pi4_ret");
        a.cmpi(X20, 0);
        a.bcond(EQ, fail);
        a.cmpi(X20, 15);
        a.bcond(GT, fail);
        a.movz(X22, 0);
        a.movz(X23, 0);
        a.bind(outer);
        a.movz(X24, 0);
        a.movz(X25, 0);
        a.bind(digits);
        a.cmp(X22, X20);
        a.bcond(GE, octEnd);
        a.add(X9, X19, X22);
        a.ldrb(X26, X9, 0);
        a.cmpi(X26, 46);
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
        a.addi(X22, X22, 1);
        a.b(digits);
        a.bind(octEnd);
        a.cbz(X24, fail);
        a.cmpi(X23, 4);
        a.bcond(GE, fail);
        a.add(X9, X21, X23);
        a.strb(X25, X9, 0);
        a.addi(X23, X23, 1);
        a.cmp(X22, X20);
        a.bcond(NE, atDot);
        a.cmpi(X23, 4);
        a.bcond(NE, fail);
        a.b(ok);
        a.bind(atDot);
        a.addi(X22, X22, 1);
        a.cmp(X22, X20);
        a.bcond(LT, outer);
        a.b(fail);
        a.bind(ok);
        a.movz(X0, 1);
        a.b(ret);
        a.bind(fail);
        a.movz(X0, 0);
        a.bind(ret);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26});
        a.ret();
    }

    // h_rt_tcp_hexval(x0=byte) -> x0=0..15 or -1
    {
        a.bind("h_rt_tcp_hexval");
        std::string alpha = a.newLabel("hv_alpha");
        std::string lower = a.newLabel("hv_lower");
        std::string fail = a.newLabel("hv_fail");
        a.cmpi(X0, 48);
        a.bcond(LT, fail);
        a.cmpi(X0, 57);
        a.bcond(GT, alpha);
        a.subi(X0, X0, 48);
        a.ret();
        a.bind(alpha);
        a.cmpi(X0, 65);
        a.bcond(LT, fail);
        a.cmpi(X0, 70);
        a.bcond(GT, lower);
        a.subi(X0, X0, 55);
        a.ret();
        a.bind(lower);
        a.cmpi(X0, 97);
        a.bcond(LT, fail);
        a.cmpi(X0, 102);
        a.bcond(GT, fail);
        a.subi(X0, X0, 87);
        a.ret();
        a.bind(fail);
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.ret();
    }

    // h_rt_tcp_parse_ipv6(x0=ptr, x1=len, x2=out16) -> x0=1 ok / 0 fail
    // inet_pton-style parser: up to 8 groups, at most one "::", optional
    // embedded dotted-quad tail, upper/lowercase hex.  No scope/zone suffixes.
    {
        a.bind("h_rt_tcp_parse_ipv6");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.subi(SP, SP, 96);
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X21, X2);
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
        std::string seenDouble = a.newLabel("pi6_seendouble");
        std::string expand = a.newLabel("pi6_expand");
        std::string gLoop = a.newLabel("pi6_gloop");
        std::string gDone = a.newLabel("pi6_gdone");
        std::string noShift = a.newLabel("pi6_noshift");
        std::string ok = a.newLabel("pi6_ok");
        std::string ret = a.newLabel("pi6_ret");
        std::string startCheck = a.newLabel("pi6_start");
        a.str(XZR, SP, 64);
        a.str(XZR, SP, 72);
        a.movz(X22, 0);  // i
        a.movz(X23, 0);  // n
        a.movz(X24, 0);  // seenDouble
        a.movz(X25, 0);  // dpos
        a.cmpi(X20, 2);
        a.bcond(LT, fail);
        a.ldrb(X10, X19, 0);
        a.cmpi(X10, 58);
        a.bcond(NE, startCheck);
        a.ldrb(X11, X19, 1);
        a.cmpi(X11, 58);
        a.bcond(NE, fail);
        a.movz(X24, 1);
        a.movz(X25, 0);
        a.movz(X22, 2);
        a.cmp(X22, X20);
        a.bcond(EQ, loopDone);
        a.b(loop);
        a.bind(startCheck);
        a.cmpi(X10, 58);
        a.bcond(EQ, fail);
        a.bind(loop);
        a.mov(X26, X22);
        a.bind(scan);
        a.cmp(X26, X20);
        a.bcond(GE, scanEnd);
        a.add(X9, X19, X26);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 58);
        a.bcond(EQ, scanEnd);
        a.cmpi(X10, 46);
        a.bcond(EQ, isV4);
        a.addi(X26, X26, 1);
        a.b(scan);
        a.bind(scanEnd);
        a.movz(X27, 0);
        a.movz(X28, 0);
        a.bind(hexLoop);
        a.cmp(X22, X20);
        a.bcond(GE, hexEnd);
        a.add(X9, X19, X22);
        a.ldrb(X0, X9, 0);
        a.bl("h_rt_tcp_hexval");
        a.cmpi(X0, 0);
        a.bcond(LT, hexEnd);
        a.cmpi(X28, 4);
        a.bcond(GE, fail);
        a.movz(X9, 4);
        a.lslv(X27, X27, X9);
        a.orr(X27, X27, X0);
        a.addi(X28, X28, 1);
        a.addi(X22, X22, 1);
        a.b(hexLoop);
        a.bind(hexEnd);
        a.cbz(X28, fail);
        a.cmp(X22, X20);
        a.bcond(EQ, groupStore);
        a.add(X9, X19, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 58);
        a.bcond(NE, fail);
        a.bind(groupStore);
        a.cmpi(X23, 8);
        a.bcond(GE, fail);
        a.movz(X9, 3);
        a.lslv(X9, X23, X9);
        addSp(X11, X9);
        a.str(X27, X11, 0);
        a.addi(X23, X23, 1);
        a.cmp(X22, X20);
        a.bcond(EQ, loopDone);
        a.addi(X26, X22, 1);
        a.cmp(X26, X20);
        a.bcond(GE, fail);
        a.add(X9, X19, X26);
        a.ldrb(X11, X9, 0);
        a.cmpi(X11, 58);
        a.bcond(NE, singleColon);
        a.cbnz(X24, fail);
        a.movz(X24, 1);
        a.mov(X25, X23);
        a.addi(X22, X22, 2);
        a.cmp(X22, X20);
        a.bcond(EQ, loopDone);
        a.b(loop);
        a.bind(singleColon);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(isV4);
        a.cmpi(X23, 6);
        a.bcond(GT, fail);
        a.add(X0, X19, X22);
        a.sub(X1, X20, X22);
        a.addi(X2, SP, 64);
        a.bl("h_rt_tcp_parse_ipv4");
        a.cbz(X0, fail);
        a.ldrb(X9, SP, 64);
        a.movz(X10, 8);
        a.lslv(X9, X9, X10);
        a.ldrb(X11, SP, 65);
        a.orr(X9, X9, X11);
        a.ldrb(X12, SP, 66);
        a.lslv(X12, X12, X10);
        a.ldrb(X13, SP, 67);
        a.orr(X12, X12, X13);
        a.movz(X10, 3);
        a.lslv(X11, X23, X10);
        addSp(X11, X11);
        a.str(X9, X11, 0);
        a.str(X12, X11, 8);
        a.addi(X23, X23, 2);
        a.b(loopDone);
        a.bind(loopDone);
        a.cbnz(X24, seenDouble);
        a.cmpi(X23, 8);
        a.bcond(NE, fail);
        a.movz(X26, 0);
        a.b(expand);
        a.bind(seenDouble);
        a.cmpi(X23, 8);
        a.bcond(GE, fail);
        a.movz(X9, 8);
        a.sub(X26, X9, X23);
        a.bind(expand);
        a.str(XZR, X21, 0);
        a.str(XZR, X21, 8);
        a.movz(X27, 0);
        a.bind(gLoop);
        a.cmp(X27, X23);
        a.bcond(GE, gDone);
        a.mov(X9, X27);
        a.cbz(X24, noShift);
        a.cmp(X27, X25);
        a.bcond(LT, noShift);
        a.add(X9, X9, X26);
        a.bind(noShift);
        a.movz(X10, 1);
        a.lslv(X9, X9, X10);
        a.add(X11, X21, X9);
        a.movz(X10, 3);
        a.lslv(X9, X27, X10);
        addSp(X12, X9);
        a.ldr(X13, X12, 0);
        a.movz(X10, 8);
        a.lsrv(X14, X13, X10);
        a.strb(X14, X11, 0);
        a.strb(X13, X11, 1);
        a.addi(X27, X27, 1);
        a.b(gLoop);
        a.bind(gDone);
        a.movz(X0, 1);
        a.b(ret);
        a.bind(fail);
        a.movz(X0, 0);
        a.bind(ret);
        a.addi(SP, SP, 96);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // h_rt_tcp_add_cand(x0=ws, x1=family, x2=addrPtr)
    // Appends a 24-byte candidate {u64 family; 16-byte addr} after the u64
    // count at ws+kOffCands.  IPv4 addresses are zero padded.  Silent once
    // 16 candidates exist.
    {
        a.bind("h_rt_tcp_add_cand");
        std::string done = a.newLabel("ac_done");
        std::string copy16 = a.newLabel("ac_copy16");
        std::string afterCopy = a.newLabel("ac_after");
        a.ldr(X9, X0, kOffCands);
        a.cmpi(X9, static_cast<uint32_t>(kMaxCands));
        a.bcond(GE, done);
        a.movz(X10, 24);
        a.mul(X10, X9, X10);
        lea(X11, X0, kOffCands + 8);
        a.add(X11, X11, X10);
        a.str(X1, X11, 0);
        a.addi(X12, X11, 8);
        a.cmpi(X1, 4);
        a.bcond(NE, copy16);
        a.str(XZR, X12, 0);
        a.str(XZR, X12, 8);
        for (int k = 0; k < 4; ++k) {
            a.ldrb(X13, X2, static_cast<uint32_t>(k));
            a.strb(X13, X12, static_cast<uint32_t>(k));
        }
        a.b(afterCopy);
        a.bind(copy16);
        a.ldr(X13, X2, 0);
        a.ldr(X14, X2, 8);
        a.str(X13, X12, 0);
        a.str(X14, X12, 8);
        a.bind(afterCopy);
        a.addi(X9, X9, 1);
        a.str(X9, X0, kOffCands);
        a.bind(done);
        a.ret();
    }

    // h_rt_tcp_prepare_host(x0=ws, x1=hostPtr, x2=hostLen) -> x0=1 ok / 0 fail
    // Normalizes the host into ws+kOffHost (lowercase, one optional trailing
    // dot stripped, optional [brackets] stripped) and classifies it into
    // ws+kOffKind: 1 IPv4 literal, 2 IPv6 literal, 3 "localhost", 4 hostname.
    {
        a.bind("h_rt_tcp_prepare_host");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X21, X2);
        std::string fail = a.newLabel("ph2_fail");
        std::string ok = a.newLabel("ph2_ok");
        std::string ret = a.newLabel("ph2_ret");
        std::string noBracket = a.newLabel("ph2_nobracket");
        std::string copyLoop = a.newLabel("ph2_copy");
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
        std::string scanLoop = a.newLabel("ph2_scanloop");
        a.cmpi(X21, 0);
        a.bcond(EQ, fail);
        a.cmpi(X21, 255);
        a.bcond(GT, fail);
        a.movz(X22, 0);
        a.mov(X23, X21);
        a.movz(X26, 0);
        a.ldrb(X10, X20, 0);
        a.cmpi(X10, 91);
        a.bcond(NE, noBracket);
        a.cmpi(X21, 3);
        a.bcond(LT, fail);
        a.add(X9, X20, X21);
        a.subi(X9, X9, 1);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 93);
        a.bcond(NE, fail);
        a.movz(X26, 1);
        a.movz(X22, 1);
        a.subi(X23, X21, 2);
        a.bind(noBracket);
        a.movz(X24, 0);
        a.bind(copyLoop);
        a.cmp(X24, X23);
        a.bcond(GE, copyDone);
        a.add(X9, X20, X22);
        a.add(X9, X9, X24);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 65);
        a.bcond(LT, noUp);
        a.cmpi(X10, 90);
        a.bcond(GT, noUp);
        a.addi(X10, X10, 32);
        a.bind(noUp);
        a.cmpi(X10, 32);
        a.bcond(LE, fail);
        a.cmpi(X10, 126);
        a.bcond(GT, fail);
        a.add(X11, X19, X24);
        a.strb(X10, X11, kOffHost);
        a.addi(X24, X24, 1);
        a.b(copyLoop);
        a.bind(copyDone);
        a.cmpi(X23, 0);
        a.bcond(EQ, fail);
        a.add(X9, X19, X23);
        a.subi(X9, X9, 1);
        a.ldrb(X10, X9, kOffHost);
        a.cmpi(X10, 46);
        a.bcond(NE, noStrip);
        a.subi(X23, X23, 1);
        a.cmpi(X23, 0);
        a.bcond(EQ, fail);
        a.bind(noStrip);
        a.str(X23, X19, kOffHostLen);
        a.cbnz(X26, bracketPath);
        a.b(scanColon);
        a.bind(bracketPath);
        lea(X0, X19, kOffHost);
        a.mov(X1, X23);
        lea(X2, X19, kOffLitAddr);
        a.bl("h_rt_tcp_parse_ipv6");
        a.cbz(X0, fail);
        a.movz(X9, 2);
        a.str(X9, X19, kOffKind);
        a.b(ok);
        a.bind(scanColon);
        a.movz(X24, 0);
        a.bind(scanLoop);
        a.cmp(X24, X23);
        a.bcond(GE, noColon);
        a.add(X9, X19, X24);
        a.ldrb(X10, X9, kOffHost);
        a.cmpi(X10, 58);
        a.bcond(EQ, hasColon);
        a.addi(X24, X24, 1);
        a.b(scanLoop);
        a.bind(hasColon);
        lea(X0, X19, kOffHost);
        a.mov(X1, X23);
        lea(X2, X19, kOffLitAddr);
        a.bl("h_rt_tcp_parse_ipv6");
        a.cbz(X0, fail);
        a.movz(X9, 2);
        a.str(X9, X19, kOffKind);
        a.b(ok);
        a.bind(noColon);
        lea(X0, X19, kOffHost);
        a.mov(X1, X23);
        lea(X2, X19, kOffLitAddr);
        a.bl("h_rt_tcp_parse_ipv4");
        a.cbz(X0, notV4);
        a.movz(X9, 1);
        a.str(X9, X19, kOffKind);
        a.b(ok);
        a.bind(notV4);
        a.cmpi(X23, 9);
        a.bcond(NE, notLocal);
        lea(X0, X19, kOffHost);
        hstr(X1, sLocalhost);
        a.movz(X2, 9);
        a.bl("h_rt_tcp_memeq");
        a.cbz(X0, notLocal);
        a.movz(X9, 3);
        a.str(X9, X19, kOffKind);
        a.b(ok);
        a.bind(notLocal);
        a.movz(X24, 0);
        a.bind(numCheck);
        a.cmp(X24, X23);
        a.bcond(GE, fail);
        a.add(X9, X19, X24);
        a.ldrb(X10, X9, kOffHost);
        a.cmpi(X10, 48);
        a.bcond(LT, numBreak);
        a.cmpi(X10, 57);
        a.bcond(GT, numDot);
        a.addi(X24, X24, 1);
        a.b(numCheck);
        a.bind(numDot);
        a.cmpi(X10, 46);
        a.bcond(NE, numBreak);
        a.addi(X24, X24, 1);
        a.b(numCheck);
        a.bind(numBreak);
        a.cmpi(X23, 253);
        a.bcond(GT, fail);
        a.movz(X24, 0);
        a.movz(X25, 0);
        a.bind(validLoop);
        a.cmp(X24, X23);
        a.bcond(GE, validEnd);
        a.add(X9, X19, X24);
        a.ldrb(X10, X9, kOffHost);
        a.cmpi(X10, 46);
        a.bcond(NE, validChar);
        a.cmpi(X25, 0);
        a.bcond(EQ, fail);
        a.movz(X25, 0);
        a.addi(X24, X24, 1);
        a.b(validLoop);
        a.bind(validChar);
        a.cmpi(X10, 97);
        a.bcond(LT, validOther);
        a.cmpi(X10, 122);
        a.bcond(LE, validAccept);
        a.bind(validOther);
        a.cmpi(X10, 48);
        a.bcond(LT, validPunct);
        a.cmpi(X10, 57);
        a.bcond(LE, validAccept);
        a.bind(validPunct);
        a.cmpi(X10, 45);
        a.bcond(EQ, validAccept);
        a.cmpi(X10, 95);
        a.bcond(NE, fail);
        a.bind(validAccept);
        a.addi(X25, X25, 1);
        a.cmpi(X25, 63);
        a.bcond(GT, fail);
        a.addi(X24, X24, 1);
        a.b(validLoop);
        a.bind(validEnd);
        a.cmpi(X25, 0);
        a.bcond(EQ, fail);
        a.movz(X9, 4);
        a.str(X9, X19, kOffKind);
        a.b(ok);
        a.bind(ok);
        a.movz(X0, 1);
        a.b(ret);
        a.bind(fail);
        a.movz(X0, 0);
        a.bind(ret);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // h_rt_tcp_connect_candidates(x0=ws, x1=port) -> x0=fd or -1, x1=errno
    // Tries every resolved address in order (IPv4 first, then IPv6) until one
    // connects; the socket is closed after each failed connect.  A socket()
    // failure only records the errno when no earlier error exists, so
    // "localhost" still reports the IPv4 connect error if IPv6 is disabled.
    {
        a.bind("h_rt_tcp_connect_candidates");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.subi(SP, SP, 48);
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.ldr(X21, X19, kOffCands);
        a.movz(X22, 0);
        a.movz(X23, 0);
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
        a.cmp(X22, X21);
        a.bcond(GE, allFailed);
        a.movz(X9, 24);
        a.mul(X10, X22, X9);
        lea(X25, X19, kOffCands + 8);
        a.add(X25, X25, X10);
        a.ldr(X27, X25, 0);
        a.str(XZR, SP, 0);
        a.str(XZR, SP, 8);
        a.str(XZR, SP, 16);
        a.str(XZR, SP, 24);
        a.cmpi(X27, 4);
        a.bcond(NE, isV6);
        a.movz(X9, 2);
        a.strb(X9, SP, 0);
        a.movz(X26, 16);
        a.movz(X9, 8);
        a.lsrv(X10, X20, X9);
        a.strb(X10, SP, 2);
        a.movz(X9, 255);
        a.and_(X10, X20, X9);
        a.strb(X10, SP, 3);
        for (int k = 0; k < 4; ++k) {
            a.ldrb(X11, X25, 8 + k);
            a.strb(X11, SP, 4 + k);
        }
        a.movz(X9, 2);
        a.b(doSocket);
        a.bind(isV6);
        a.movz(X9, 10);
        a.strb(X9, SP, 0);
        a.movz(X26, 28);
        a.movz(X9, 8);
        a.lsrv(X10, X20, X9);
        a.strb(X10, SP, 2);
        a.movz(X9, 255);
        a.and_(X10, X20, X9);
        a.strb(X10, SP, 3);
        a.ldr(X11, X25, 8);
        a.str(X11, SP, 8);
        a.ldr(X11, X25, 16);
        a.str(X11, SP, 16);
        a.movz(X9, 10);
        a.bind(doSocket);
        a.mov(X0, X9);
        a.movz(X1, 1);
        a.movz(X2, 0);
        a.movz(X8, kSysSocket);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, socketFail);
        a.mov(X24, X0);
        a.mov(X0, X24);
        a.addi(X1, SP, 0);
        a.mov(X2, X26);
        a.movz(X8, kSysConnect);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GE, success);
        a.neg(X23, X0);
        a.mov(X0, X24);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.b(iNext);
        a.bind(socketFail);
        a.neg(X9, X0);
        a.cbnz(X23, iNext);
        a.mov(X23, X9);
        a.bind(iNext);
        a.addi(X22, X22, 1);
        a.b(iLoop);
        a.bind(success);
        a.mov(X0, X24);
        a.movz(X1, 0);
        a.b(ret);
        a.bind(allFailed);
        a.cbnz(X23, haveErr);
        a.movz(X23, 111);
        a.bind(haveErr);
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.mov(X1, X23);
        a.bind(ret);
        a.addi(SP, SP, 48);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // h_rt_tcp_read_file(x0=pathPtr, x1=pathLen, x2=destBuf, x3=cap)
    //     -> x0 = bytes read, or -1 on any failure
    // Reads up to cap bytes of the file; the path is copied to a NUL-terminated
    // stack buffer (paths longer than 500 bytes are rejected).
    {
        a.bind("h_rt_tcp_read_file");
        saveRegs(a, {X19, X20, X21, X22, X23, X24});
        a.subi(SP, SP, 512);
        a.mov(X19, X2);
        a.mov(X20, X3);
        std::string fail = a.newLabel("rf_fail");
        std::string copy = a.newLabel("rf_copy");
        std::string copyDone = a.newLabel("rf_copydone");
        std::string readLoop = a.newLabel("rf_readloop");
        std::string readDone = a.newLabel("rf_readdone");
        std::string readErr = a.newLabel("rf_readerr");
        std::string readAdvance = a.newLabel("rf_readadv");
        std::string ret = a.newLabel("rf_ret");
        a.cmpi(X1, 500);
        a.bcond(GT, fail);
        a.movz(X9, 0);
        a.bind(copy);
        a.cmp(X9, X1);
        a.bcond(GE, copyDone);
        a.add(X10, X0, X9);
        a.ldrb(X11, X10, 0);
        addSp(X12, X9);
        a.strb(X11, X12, 0);
        a.addi(X9, X9, 1);
        a.b(copy);
        a.bind(copyDone);
        addSp(X12, X1);
        a.strb(XZR, X12, 0);
        // openat(AT_FDCWD, path, O_RDONLY, 0)
        a.movImm(X0, kAtFdcwd);
        a.addi(X1, SP, 0);
        a.movz(X2, 0);
        a.movz(X3, 0);
        a.movz(X8, kSysOpenat);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, fail);
        a.mov(X21, X0);
        a.movz(X22, 0);
        a.bind(readLoop);
        a.cmp(X22, X20);
        a.bcond(GE, readDone);
        a.mov(X0, X21);
        a.add(X1, X19, X22);
        a.sub(X2, X20, X22);
        a.movz(X8, kSysRead);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GT, readAdvance);
        a.bcond(EQ, readDone);
        a.neg(X9, X0);
        a.cmpi(X9, 4);
        a.bcond(EQ, readLoop);
        a.b(readErr);
        a.bind(readAdvance);
        a.add(X22, X22, X0);
        a.b(readLoop);
        a.bind(readDone);
        a.mov(X0, X21);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.mov(X0, X22);
        a.b(ret);
        a.bind(readErr);
        a.mov(X0, X21);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.bind(fail);
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.bind(ret);
        a.addi(SP, SP, 512);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24});
        a.ret();
    }

    // h_rt_tcp_getenv(x0=namePtr, x1=nameLen, x2=dest, x3=cap)
    //     -> x0 = value length (>=0), or -1 if unset / unreadable / too big
    // Reads /proc/self/environ (the process environment snapshot) so no libc
    // getenv/environ access is needed.
    {
        a.bind("h_rt_tcp_getenv");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        spSub(16400);
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X21, X2);
        a.mov(X22, X3);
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
        hstr(X0, sProcEnviron);
        a.movz(X1, 18);
        a.addi(X2, SP, 0);
        imm(X3, 16384);
        a.bl("h_rt_tcp_read_file");
        a.cmpi(X0, 0);
        a.bcond(LT, fail);
        a.mov(X23, X0);
        a.movz(X24, 0);
        a.bind(entryLoop);
        a.cmp(X24, X23);
        a.bcond(GE, fail);
        a.mov(X25, X24);
        a.bind(findNul);
        a.cmp(X25, X23);
        a.bcond(GE, entryEnd);
        addSp(X9, X25);
        a.ldrb(X10, X9, 0);
        a.cbz(X10, entryEnd);
        a.addi(X25, X25, 1);
        a.b(findNul);
        a.bind(entryEnd);
        a.sub(X26, X25, X24);
        a.cmp(X26, X20);
        a.bcond(LE, nextEntry);
        addSp(X9, X24);
        a.add(X9, X9, X20);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 61);
        a.bcond(NE, nextEntry);
        a.movz(X27, 0);
        a.bind(cmpLoop);
        a.cmp(X27, X20);
        a.bcond(GE, nameOk);
        addSp(X9, X24);
        a.add(X9, X9, X27);
        a.ldrb(X10, X9, 0);
        a.add(X11, X19, X27);
        a.ldrb(X12, X11, 0);
        a.cmp(X10, X12);
        a.bcond(NE, nextEntry);
        a.addi(X27, X27, 1);
        a.b(cmpLoop);
        a.bind(nameOk);
        a.add(X28, X24, X20);
        a.addi(X28, X28, 1);
        a.sub(X26, X26, X20);
        a.subi(X26, X26, 1);
        a.cmp(X26, X22);
        a.bcond(GT, fail);
        a.movz(X27, 0);
        a.bind(copyLoop);
        a.cmp(X27, X26);
        a.bcond(GE, valueOk);
        addSp(X9, X28);
        a.add(X9, X9, X27);
        a.ldrb(X10, X9, 0);
        a.add(X11, X21, X27);
        a.strb(X10, X11, 0);
        a.addi(X27, X27, 1);
        a.b(copyLoop);
        a.bind(valueOk);
        a.mov(X0, X26);
        a.b(ret);
        a.bind(nextEntry);
        a.addi(X24, X25, 1);
        a.b(entryLoop);
        a.bind(fail);
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.bind(ret);
        spAdd(16400);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // h_rt_tcp_dns_config(x0=ws): parse resolv.conf and H_DNS_PORT into ws.
    // Nameserver entries (up to 4) are stored as {family, 16-byte addr}.
    // When H_RESOLV_CONF is set it is authoritative (no fallback servers);
    // otherwise a missing/unreadable /etc/resolv.conf or one without
    // nameserver lines falls back to 127.0.0.1 and 8.8.8.8.  H_DNS_PORT
    // overrides the DNS port (default 53) for every nameserver.
    {
        a.bind("h_rt_tcp_dns_config");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        spSub(2624);
        a.mov(X19, X0);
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
        std::string nlLoop = a.newLabel("dc_nlloop");
        std::string nlFound = a.newLabel("dc_nlfound");
        std::string haveServers = a.newLabel("dc_haveservers");
        std::string portLoop = a.newLabel("dc_portloop");
        std::string portOk = a.newLabel("dc_portok");
        std::string storePort = a.newLabel("dc_storeport");
        std::string pathIsEnv = a.newLabel("dc_pathenv");
        // H_RESOLV_CONF
        hstr(X0, sEnvResolvConf);
        a.movz(X1, 13);
        a.addi(X2, SP, 0);
        imm(X3, 512);
        a.bl("h_rt_tcp_getenv");
        a.movz(X21, 0);  // envSet
        a.cmpi(X0, 0);
        a.bcond(LE, useDefault);
        a.movz(X21, 1);
        a.mov(X22, X0);  // pathLen
        a.b(pathReady);
        a.bind(useDefault);
        a.movz(X22, 17);
        a.bind(pathReady);
        a.cbnz(X21, pathIsEnv);
        hstr(X23, sResolvConf);
        std::string pathGo = a.newLabel("dc_pathgo");
        a.b(pathGo);
        a.bind(pathIsEnv);
        a.addi(X23, SP, 0);
        a.bind(pathGo);
        a.mov(X0, X23);
        a.mov(X1, X22);
        a.addi(X2, SP, 512);
        imm(X3, 2048);
        a.bl("h_rt_tcp_read_file");
        a.mov(X24, X0);  // fileLen or -1
        a.movz(X25, 0);  // srvcnt
        a.addi(X26, SP, 512);
        a.cmpi(X24, 0);
        a.bcond(LT, parseDone);
        a.movz(X22, 0);
        a.bind(lineLoop);
        a.cmp(X22, X24);
        a.bcond(GE, parseDone);
        a.add(X9, X26, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 32);
        a.bcond(EQ, skipChar);
        a.cmpi(X10, 9);
        a.bcond(EQ, skipChar);
        a.cmpi(X10, 13);
        a.bcond(EQ, skipChar);
        a.cmpi(X10, 10);
        a.bcond(EQ, skipChar);
        a.cmpi(X10, 35);
        a.bcond(EQ, skipLine);
        a.cmpi(X10, 59);
        a.bcond(EQ, skipLine);
        a.b(keyword);
        a.bind(skipChar);
        a.addi(X22, X22, 1);
        a.b(lineLoop);
        a.bind(skipLine);
        a.addi(X22, X22, 1);
        a.cmp(X22, X24);
        a.bcond(GE, lineLoop);
        a.add(X9, X26, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 10);
        a.bcond(NE, skipLine);
        a.addi(X22, X22, 1);
        a.b(lineLoop);
        a.bind(keyword);
        a.mov(X27, X22);
        a.bind(kwLoop);
        a.cmp(X22, X24);
        a.bcond(GE, kwEnd);
        a.add(X9, X26, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 32);
        a.bcond(EQ, kwEnd);
        a.cmpi(X10, 9);
        a.bcond(EQ, kwEnd);
        a.cmpi(X10, 10);
        a.bcond(EQ, kwEnd);
        a.cmpi(X10, 13);
        a.bcond(EQ, kwEnd);
        a.addi(X22, X22, 1);
        a.b(kwLoop);
        a.bind(kwEnd);
        a.sub(X28, X22, X27);
        a.bind(wsSkip);
        a.cmp(X22, X24);
        a.bcond(GE, tokenStart);
        a.add(X9, X26, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 32);
        a.bcond(EQ, wsAdv);
        a.cmpi(X10, 9);
        a.bcond(EQ, wsAdv);
        a.b(tokenStart);
        a.bind(wsAdv);
        a.addi(X22, X22, 1);
        a.b(wsSkip);
        a.bind(tokenStart);
        a.mov(X23, X22);
        a.bind(tokLoop);
        a.cmp(X22, X24);
        a.bcond(GE, tokEnd);
        a.add(X9, X26, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 32);
        a.bcond(EQ, tokEnd);
        a.cmpi(X10, 9);
        a.bcond(EQ, tokEnd);
        a.cmpi(X10, 10);
        a.bcond(EQ, tokEnd);
        a.cmpi(X10, 13);
        a.bcond(EQ, tokEnd);
        a.cmpi(X10, 35);
        a.bcond(EQ, tokEnd);
        a.cmpi(X10, 59);
        a.bcond(EQ, tokEnd);
        a.addi(X22, X22, 1);
        a.b(tokLoop);
        a.bind(tokEnd);
        a.sub(X20, X22, X23);
        a.cmpi(X28, 10);
        a.bcond(NE, nextLine);
        a.cmpi(X20, 0);
        a.bcond(LE, nextLine);
        a.cmpi(X25, 4);
        a.bcond(GE, nextLine);
        a.add(X0, X26, X27);
        hstr(X1, sKeywordNameserver);
        a.movz(X2, 10);
        a.bl("h_rt_tcp_memeq");
        a.cbz(X0, nextLine);
        a.movz(X9, 24);
        a.mul(X10, X25, X9);
        lea(X27, X19, kOffServers);
        a.add(X27, X27, X10);
        a.str(XZR, X27, 8);
        a.str(XZR, X27, 16);
        a.add(X0, X26, X23);
        a.mov(X1, X20);
        a.addi(X2, X27, 8);
        a.bl("h_rt_tcp_parse_ipv4");
        a.cbnz(X0, srvV4);
        a.add(X0, X26, X23);
        a.mov(X1, X20);
        a.ldrb(X9, X0, 0);
        a.cmpi(X9, 91);
        a.bcond(NE, tryV6);
        a.add(X9, X0, X1);
        a.subi(X9, X9, 1);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 93);
        a.bcond(NE, nextLine);
        a.addi(X0, X0, 1);
        a.subi(X1, X1, 2);
        a.bind(tryV6);
        a.addi(X2, X27, 8);
        a.bl("h_rt_tcp_parse_ipv6");
        a.cbz(X0, nextLine);
        a.movz(X9, 6);
        a.str(X9, X27, 0);
        a.b(srvAdded);
        a.bind(srvV4);
        a.movz(X9, 4);
        a.str(X9, X27, 0);
        a.bind(srvAdded);
        a.addi(X25, X25, 1);
        a.bind(nextLine);
        a.bind(nlLoop);
        a.cmp(X22, X24);
        a.bcond(GE, lineLoop);
        a.add(X9, X26, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 10);
        a.bcond(EQ, nlFound);
        a.addi(X22, X22, 1);
        a.b(nlLoop);
        a.bind(nlFound);
        a.addi(X22, X22, 1);
        a.b(lineLoop);
        a.bind(parseDone);
        a.cbnz(X25, haveServers);
        a.cbnz(X21, haveServers);
        // Fallback 1: 127.0.0.1
        a.movz(X9, 4);
        a.str(X9, X19, kOffServers);
        a.str(XZR, X19, kOffServers + 8);
        a.str(XZR, X19, kOffServers + 16);
        a.movz(X9, 127);
        a.strb(X9, X19, kOffServers + 8);
        a.movz(X9, 1);
        a.strb(X9, X19, kOffServers + 11);
        // Fallback 2: 8.8.8.8
        a.movz(X9, 4);
        a.str(X9, X19, kOffServers + 24);
        a.str(XZR, X19, kOffServers + 32);
        a.str(XZR, X19, kOffServers + 40);
        a.movz(X9, 8);
        a.strb(X9, X19, kOffServers + 32);
        a.strb(X9, X19, kOffServers + 33);
        a.strb(X9, X19, kOffServers + 34);
        a.strb(X9, X19, kOffServers + 35);
        a.movz(X25, 2);
        a.bind(haveServers);
        a.str(X25, X19, kOffSrvCnt);
        // H_DNS_PORT
        a.movz(X20, 53);
        hstr(X0, sEnvDnsPort);
        a.movz(X1, 10);
        a.addi(X2, SP, 2560);
        a.movz(X3, 32);
        a.bl("h_rt_tcp_getenv");
        a.cmpi(X0, 0);
        a.bcond(LE, storePort);
        a.mov(X21, X0);
        a.movz(X22, 0);
        a.movz(X23, 0);
        a.bind(portLoop);
        a.cmp(X22, X21);
        a.bcond(GE, portOk);
        addSp(X9, X22);
        a.ldrb(X10, X9, 2560);
        a.cmpi(X10, 48);
        a.bcond(LT, storePort);
        a.cmpi(X10, 57);
        a.bcond(GT, storePort);
        a.subi(X10, X10, 48);
        a.movz(X9, 10);
        a.mul(X23, X23, X9);
        a.add(X23, X23, X10);
        cmpImm(X23, 65535);
        a.bcond(GT, storePort);
        a.addi(X22, X22, 1);
        a.b(portLoop);
        a.bind(portOk);
        a.mov(X20, X23);
        a.bind(storePort);
        a.str(X20, X19, kOffDnsPort);
        spAdd(2624);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // h_rt_tcp_hosts_lookup(x0=ws): scan /etc/hosts for ws host (kind 4) and
    // append matching A/AAAA entries to the candidate list, in file order and
    // ASCII case-insensitively.  Lines: "<addr> <name> [alias...] [# comment]".
    {
        a.bind("h_rt_tcp_hosts_lookup");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        spSub(16400);
        a.mov(X19, X0);
        lea(X20, X19, kOffHost);
        a.ldr(X21, X19, kOffHostLen);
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
        hstr(X0, sEtcHosts);
        a.movz(X1, 10);
        a.addi(X2, SP, 0);
        imm(X3, 16384);
        a.bl("h_rt_tcp_read_file");
        a.cmpi(X0, 0);
        a.bcond(LT, hlDone);
        a.mov(X23, X0);
        a.movz(X22, 0);
        a.bind(lineLoop);
        a.cmp(X22, X23);
        a.bcond(GE, hlDone);
        addSp(X9, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 32);
        a.bcond(EQ, skipWs);
        a.cmpi(X10, 9);
        a.bcond(EQ, skipWs);
        a.cmpi(X10, 13);
        a.bcond(EQ, skipWs);
        a.cmpi(X10, 10);
        a.bcond(EQ, skipEol);
        a.cmpi(X10, 35);
        a.bcond(EQ, skipComment);
        a.b(addrToken);
        a.bind(skipWs);
        a.addi(X22, X22, 1);
        a.b(lineLoop);
        a.bind(skipEol);
        a.addi(X22, X22, 1);
        a.b(lineLoop);
        a.bind(skipComment);
        a.cmp(X22, X23);
        a.bcond(GE, hlDone);
        addSp(X9, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 10);
        a.bcond(EQ, skipCommentNl);
        a.addi(X22, X22, 1);
        a.b(skipComment);
        a.bind(skipCommentNl);
        a.addi(X22, X22, 1);
        a.b(lineLoop);
        a.bind(addrToken);
        a.mov(X24, X22);
        a.bind(addrScan);
        a.cmp(X22, X23);
        a.bcond(GE, addrEnd);
        addSp(X9, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 32);
        a.bcond(EQ, addrEnd);
        a.cmpi(X10, 9);
        a.bcond(EQ, addrEnd);
        a.cmpi(X10, 13);
        a.bcond(EQ, addrEnd);
        a.cmpi(X10, 10);
        a.bcond(EQ, addrEnd);
        a.cmpi(X10, 35);
        a.bcond(EQ, addrEnd);
        a.addi(X22, X22, 1);
        a.b(addrScan);
        a.bind(addrEnd);
        a.sub(X25, X22, X24);
        a.str(XZR, SP, 16384);
        a.str(XZR, SP, 16392);
        a.movz(X26, 0);
        addSp(X0, X24);
        a.mov(X1, X25);
        lea(X2, SP, 16384);
        a.bl("h_rt_tcp_parse_ipv4");
        a.cbnz(X0, addrV4);
        addSp(X0, X24);
        a.mov(X1, X25);
        lea(X2, SP, 16384);
        a.bl("h_rt_tcp_parse_ipv6");
        a.cbz(X0, namesCheck);
        a.movz(X26, 6);
        a.b(namesCheck);
        a.bind(addrV4);
        a.movz(X26, 4);
        a.bind(namesCheck);
        a.bind(namesLoop);
        a.cmp(X22, X23);
        a.bcond(GE, hlDone);
        addSp(X9, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 32);
        a.bcond(EQ, nameWs);
        a.cmpi(X10, 9);
        a.bcond(EQ, nameWs);
        a.cmpi(X10, 13);
        a.bcond(EQ, nameWs);
        a.b(nameCheck);
        a.bind(nameWs);
        a.addi(X22, X22, 1);
        a.b(namesLoop);
        a.bind(nameCheck);
        a.cmpi(X10, 10);
        a.bcond(EQ, skipEol);
        a.cmpi(X10, 35);
        a.bcond(EQ, skipComment);
        a.mov(X27, X22);
        a.bind(nameScan);
        a.cmp(X22, X23);
        a.bcond(GE, nameEnd);
        addSp(X9, X22);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 32);
        a.bcond(EQ, nameEnd);
        a.cmpi(X10, 9);
        a.bcond(EQ, nameEnd);
        a.cmpi(X10, 13);
        a.bcond(EQ, nameEnd);
        a.cmpi(X10, 10);
        a.bcond(EQ, nameEnd);
        a.cmpi(X10, 35);
        a.bcond(EQ, nameEnd);
        a.addi(X22, X22, 1);
        a.b(nameScan);
        a.bind(nameEnd);
        a.sub(X28, X22, X27);
        a.cbz(X26, namesLoop);
        a.cmp(X28, X21);
        a.bcond(NE, namesLoop);
        addSp(X0, X27);
        a.mov(X1, X20);
        a.mov(X2, X28);
        a.bl("h_rt_tcp_memeq_ci");
        a.cbz(X0, namesLoop);
        a.mov(X0, X19);
        a.mov(X1, X26);
        lea(X2, SP, 16384);
        a.bl("h_rt_tcp_add_cand");
        a.b(namesLoop);
        a.bind(hlDone);
        spAdd(16400);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // h_rt_tcp_dns_build_query(x0=qbuf, x1=hostPtr, x2=hostLen, x3=qtype, x4=qid)
    //     -> x0 = query length, or -1 on error
    // Builds a recursive (RD=1) single-question query for an already
    // normalized lowercase hostname without a trailing dot.
    {
        a.bind("h_rt_tcp_dns_build_query");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X21, X2);
        a.mov(X22, X3);
        a.mov(X23, X4);
        std::string qLoop = a.newLabel("bq_loop");
        std::string lblScan = a.newLabel("bq_lblscan");
        std::string lblEnd = a.newLabel("bq_lblend");
        std::string cpLoop = a.newLabel("bq_cploop");
        std::string cpDone = a.newLabel("bq_cpdone");
        std::string moreLabels = a.newLabel("bq_more");
        std::string labelsDone = a.newLabel("bq_done");
        std::string qFail = a.newLabel("bq_fail");
        std::string qRet = a.newLabel("bq_ret");
        a.movz(X9, 8);
        a.lsrv(X10, X23, X9);
        a.strb(X10, X19, 0);
        a.strb(X23, X19, 1);
        a.movz(X10, 1);
        a.strb(X10, X19, 2);
        a.strb(XZR, X19, 3);
        a.stur(XZR, X19, 4);
        a.strb(X10, X19, 5);
        a.movz(X24, 12);
        a.movz(X25, 0);
        a.bind(qLoop);
        a.mov(X26, X25);
        a.bind(lblScan);
        a.cmp(X26, X21);
        a.bcond(GE, lblEnd);
        a.add(X9, X20, X26);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 46);
        a.bcond(EQ, lblEnd);
        a.addi(X26, X26, 1);
        a.b(lblScan);
        a.bind(lblEnd);
        a.sub(X27, X26, X25);
        a.cmpi(X27, 0);
        a.bcond(EQ, qFail);
        a.cmpi(X27, 63);
        a.bcond(GT, qFail);
        a.movz(X9, 12);
        a.sub(X9, X24, X9);
        a.add(X9, X9, X27);
        a.addi(X9, X9, 2);
        a.cmpi(X9, 255);
        a.bcond(GT, qFail);
        a.add(X9, X19, X24);
        a.strb(X27, X9, 0);
        a.addi(X24, X24, 1);
        a.movz(X28, 0);
        a.bind(cpLoop);
        a.cmp(X28, X27);
        a.bcond(GE, cpDone);
        a.add(X9, X20, X25);
        a.add(X9, X9, X28);
        a.ldrb(X10, X9, 0);
        a.add(X11, X19, X24);
        a.strb(X10, X11, 0);
        a.addi(X24, X24, 1);
        a.addi(X28, X28, 1);
        a.b(cpLoop);
        a.bind(cpDone);
        a.cmp(X26, X21);
        a.bcond(NE, moreLabels);
        a.b(labelsDone);
        a.bind(moreLabels);
        a.addi(X25, X26, 1);
        a.cmp(X25, X21);
        a.bcond(GE, qFail);
        a.b(qLoop);
        a.bind(labelsDone);
        a.add(X9, X19, X24);
        a.strb(XZR, X9, 0);
        a.addi(X24, X24, 1);
        a.movz(X9, 8);
        a.lsrv(X10, X22, X9);
        a.add(X11, X19, X24);
        a.strb(X10, X11, 0);
        a.strb(X22, X11, 1);
        a.strb(XZR, X11, 2);
        a.movz(X12, 1);
        a.strb(X12, X11, 3);
        a.addi(X24, X24, 4);
        a.cmpi(X24, 512);
        a.bcond(GT, qFail);
        a.mov(X0, X24);
        a.b(qRet);
        a.bind(qFail);
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.bind(qRet);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // h_rt_tcp_dns_name(x0=msg, x1=msgLen, x2=off, x3=out, x4=cap)
    //     -> x0 = offset just past the name (or -1), x1 = lowercase dotted
    //        name length (or -1).  Follows compression pointers with a 16-jump
    //        limit, 255-byte expansion limit and strict bounds checks.
    {
        a.bind("h_rt_tcp_dns_name");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X21, X2);
        a.mov(X22, X3);
        a.mov(X23, X4);
        a.movz(X24, 0);  // outLen
        a.movz(X25, 0);  // jumps
        a.movz(X26, 0);  // total wire bytes
        a.movz(X27, 0);  // nextOff
        a.movz(X28, 0);  // haveNext
        std::string nameLoop = a.newLabel("dn_loop");
        std::string nameZero = a.newLabel("dn_zero");
        std::string isPtr = a.newLabel("dn_ptr");
        std::string ptrNext = a.newLabel("dn_ptrnext");
        std::string setNext = a.newLabel("dn_setnext");
        std::string noSep = a.newLabel("dn_nosep");
        std::string labLoop = a.newLabel("dn_labloop");
        std::string labNoUp = a.newLabel("dn_labnoup");
        std::string labDone = a.newLabel("dn_labdone");
        std::string zeroHaveNext = a.newLabel("dn_zerohavenext");
        std::string nameFail = a.newLabel("dn_fail");
        std::string nameRet = a.newLabel("dn_ret");
        a.bind(nameLoop);
        a.cmp(X21, X20);
        a.bcond(GE, nameFail);
        a.add(X9, X19, X21);
        a.ldrb(X10, X9, 0);
        a.cbz(X10, nameZero);
        a.movz(X11, 0xC0);
        a.and_(X12, X10, X11);
        a.cmpi(X12, 0xC0);
        a.bcond(EQ, isPtr);
        a.cbnz(X12, nameFail);
        a.cmpi(X10, 63);
        a.bcond(GT, nameFail);
        a.add(X12, X21, X10);
        a.addi(X12, X12, 1);
        a.cmp(X12, X20);
        a.bcond(GT, nameFail);
        a.add(X13, X26, X10);
        a.addi(X13, X13, 1);
        a.mov(X26, X13);
        a.cmpi(X13, 255);
        a.bcond(GT, nameFail);
        a.cbz(X24, noSep);
        a.addi(X13, X24, 1);
        a.cmp(X13, X23);
        a.bcond(GT, nameFail);
        a.add(X14, X22, X24);
        a.movz(X15, 46);
        a.strb(X15, X14, 0);
        a.addi(X24, X24, 1);
        a.bind(noSep);
        a.add(X13, X24, X10);
        a.cmp(X13, X23);
        a.bcond(GT, nameFail);
        a.movz(X14, 0);
        a.bind(labLoop);
        a.cmp(X14, X10);
        a.bcond(GE, labDone);
        a.add(X11, X21, X14);
        a.addi(X11, X11, 1);
        a.add(X11, X19, X11);
        a.ldrb(X12, X11, 0);
        a.cmpi(X12, 65);
        a.bcond(LT, labNoUp);
        a.cmpi(X12, 90);
        a.bcond(GT, labNoUp);
        a.addi(X12, X12, 32);
        a.bind(labNoUp);
        a.add(X11, X22, X24);
        a.add(X11, X11, X14);
        a.strb(X12, X11, 0);
        a.addi(X14, X14, 1);
        a.b(labLoop);
        a.bind(labDone);
        a.add(X24, X24, X10);
        a.addi(X21, X21, 1);
        a.add(X21, X21, X10);
        a.cbz(X28, setNext);
        a.b(nameLoop);
        a.bind(setNext);
        a.mov(X27, X21);
        a.b(nameLoop);
        a.bind(isPtr);
        a.addi(X13, X21, 1);
        a.cmp(X13, X20);
        a.bcond(GE, nameFail);
        a.cbnz(X28, ptrNext);
        a.addi(X27, X21, 2);
        a.movz(X28, 1);
        a.bind(ptrNext);
        a.addi(X25, X25, 1);
        a.cmpi(X25, 16);
        a.bcond(GT, nameFail);
        a.movz(X11, 0x3F);
        a.and_(X12, X10, X11);
        a.movz(X13, 8);
        a.lslv(X12, X12, X13);
        a.add(X14, X19, X21);
        a.ldrb(X15, X14, 1);
        a.orr(X12, X12, X15);
        a.cmp(X12, X20);
        a.bcond(GE, nameFail);
        a.mov(X21, X12);
        a.b(nameLoop);
        a.bind(nameZero);
        a.cbnz(X28, zeroHaveNext);
        a.addi(X27, X21, 1);
        a.bind(zeroHaveNext);
        a.mov(X0, X27);
        a.mov(X1, X24);
        a.b(nameRet);
        a.bind(nameFail);
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.movImm(X1, static_cast<uint64_t>(-1));
        a.bind(nameRet);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // h_rt_tcp_dns_exchange_tcp(x0=ws, x1=serverIdx, x2=queryLen)
    //     -> x0 = response length, or -1
    // DNS-over-TCP fallback used when a UDP response has the TC bit set:
    // connect to the same nameserver, send [u16 len][query], read
    // [u16 len][response].  1 s SO_RCVTIMEO bounds reads.
    {
        a.bind("h_rt_tcp_dns_exchange_tcp");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        spSub(608);
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X21, X2);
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
        a.movz(X9, 24);
        a.mul(X10, X20, X9);
        lea(X22, X19, kOffServers);
        a.add(X22, X22, X10);
        a.ldr(X25, X22, 0);
        a.ldr(X26, X19, kOffDnsPort);
        a.str(XZR, SP, 528);
        a.str(XZR, SP, 536);
        a.str(XZR, SP, 544);
        a.str(XZR, SP, 552);
        a.cmpi(X25, 4);
        a.bcond(NE, tcpV6);
        a.movz(X9, 2);
        a.strb(X9, SP, 528);
        a.movz(X23, 16);
        a.movz(X9, 8);
        a.lsrv(X10, X26, X9);
        a.strb(X10, SP, 530);
        a.movz(X9, 255);
        a.and_(X10, X26, X9);
        a.strb(X10, SP, 531);
        for (int k = 0; k < 4; ++k) {
            a.ldrb(X11, X22, 8 + k);
            a.strb(X11, SP, 532 + k);
        }
        a.movz(X25, 2);
        a.b(tcpSocket);
        a.bind(tcpV6);
        a.movz(X9, 10);
        a.strb(X9, SP, 528);
        a.movz(X23, 28);
        a.movz(X9, 8);
        a.lsrv(X10, X26, X9);
        a.strb(X10, SP, 530);
        a.movz(X9, 255);
        a.and_(X10, X26, X9);
        a.strb(X10, SP, 531);
        a.ldr(X11, X22, 8);
        a.str(X11, SP, 536);
        a.ldr(X11, X22, 16);
        a.str(X11, SP, 544);
        a.movz(X25, 10);
        a.bind(tcpSocket);
        a.mov(X0, X25);
        a.movz(X1, 1);
        a.movz(X2, 0);
        a.movz(X8, kSysSocket);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, tcpFail);
        a.mov(X24, X0);
        // SO_RCVTIMEO = kDnsTimeoutSec
        a.movz(X9, static_cast<uint16_t>(kDnsTimeoutSec));
        a.str(X9, SP, 560);
        a.str(XZR, SP, 568);
        a.mov(X0, X24);
        a.movz(X1, 1);
        a.movz(X2, static_cast<uint16_t>(kSoRcvtimeo));
        a.addi(X3, SP, 560);
        a.movz(X4, 16);
        a.movz(X5, 0);
        a.movz(X8, kSysSetsockopt);
        a.svc(0);
        a.mov(X0, X24);
        a.addi(X1, SP, 528);
        a.mov(X2, X23);
        a.movz(X8, kSysConnect);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GE, tcpConnected);
        a.mov(X0, X24);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.b(tcpFail);
        a.bind(tcpConnected);
        a.movz(X9, 8);
        a.lsrv(X10, X21, X9);
        a.strb(X10, SP, 0);
        a.strb(X21, SP, 1);
        a.addi(X0, SP, 2);
        lea(X1, X19, kOffQuery);
        a.mov(X2, X21);
        a.bl("h_rt_tcp_memcpy");
        a.addi(X27, X21, 2);
        a.movz(X28, 0);
        a.bind(sendLoop);
        a.cmp(X28, X27);
        a.bcond(GE, sendDone);
        a.mov(X0, X24);
        addSp(X1, X28);
        a.sub(X2, X27, X28);
        imm(X3, kMsgNoSignal);
        a.movz(X4, 0);
        a.movz(X5, 0);
        a.movz(X8, kSysSendto);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GT, sendAdvance);
        a.bcond(EQ, tcpCloseFail);
        a.neg(X9, X0);
        a.cmpi(X9, 4);
        a.bcond(EQ, sendLoop);
        a.b(tcpCloseFail);
        a.bind(sendAdvance);
        a.add(X28, X28, X0);
        a.b(sendLoop);
        a.bind(sendDone);
        a.movz(X27, 0);
        a.bind(readHdr);
        a.cmpi(X27, 2);
        a.bcond(GE, hdrDone);
        a.mov(X0, X24);
        a.addi(X1, SP, 576);
        a.add(X1, X1, X27);
        a.movz(X2, 2);
        a.sub(X2, X2, X27);
        a.movz(X3, 0);
        a.movz(X4, 0);
        a.movz(X5, 0);
        a.movz(X8, kSysRecvfrom);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GT, hdrAdv);
        a.bcond(EQ, tcpCloseFail);
        a.neg(X9, X0);
        a.cmpi(X9, 4);
        a.bcond(EQ, readHdr);
        a.b(tcpCloseFail);
        a.bind(hdrAdv);
        a.add(X27, X27, X0);
        a.b(readHdr);
        a.bind(hdrDone);
        a.ldrb(X9, SP, 576);
        a.movz(X10, 8);
        a.lslv(X21, X9, X10);
        a.ldrb(X9, SP, 577);
        a.orr(X21, X21, X9);
        a.cbz(X21, tcpCloseFail);
        cmpImm(X21, 4096);
        a.bcond(GT, tcpCloseFail);
        a.movz(X27, 0);
        a.bind(bodyLoop);
        a.cmp(X27, X21);
        a.bcond(GE, bodyDone);
        a.mov(X0, X24);
        lea(X1, X19, kOffResp);
        a.add(X1, X1, X27);
        a.sub(X2, X21, X27);
        a.movz(X3, 0);
        a.movz(X4, 0);
        a.movz(X5, 0);
        a.movz(X8, kSysRecvfrom);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GT, bodyAdv);
        a.bcond(EQ, tcpCloseFail);
        a.neg(X9, X0);
        a.cmpi(X9, 4);
        a.bcond(EQ, bodyLoop);
        a.b(tcpCloseFail);
        a.bind(bodyAdv);
        a.add(X27, X27, X0);
        a.b(bodyLoop);
        a.bind(bodyDone);
        a.mov(X0, X24);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.mov(X0, X21);
        a.b(tcpRet);
        a.bind(tcpCloseFail);
        a.mov(X0, X24);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.bind(tcpFail);
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.bind(tcpRet);
        spAdd(608);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // h_rt_tcp_random_id() -> x0 = 16-bit DNS transaction ID
    // getrandom(2 bytes) with a clock_gettime/pid fallback.
    {
        a.bind("h_rt_tcp_random_id");
        std::string fallback = a.newLabel("ri_fallback");
        std::string done = a.newLabel("ri_done");
        a.subi(SP, SP, 16);
        a.addi(X0, SP, 0);
        a.movz(X1, 2);
        a.movz(X2, 0);
        a.movz(X8, kSysGetrandom);
        a.svc(0);
        a.cmpi(X0, 2);
        a.bcond(NE, fallback);
        a.ldrb(X9, SP, 0);
        a.movz(X10, 8);
        a.lslv(X9, X9, X10);
        a.ldrb(X11, SP, 1);
        a.orr(X9, X9, X11);
        a.b(done);
        a.bind(fallback);
        a.movz(X0, 1);
        a.addi(X1, SP, 0);
        a.movz(X8, kSysClockGettime);
        a.svc(0);
        a.movz(X8, kSysGetpid);
        a.svc(0);
        a.ldr(X9, SP, 8);
        a.mov(X10, X0);
        a.movz(X11, 16);
        a.lslv(X10, X10, X11);
        a.eor(X9, X9, X10);
        a.addi(X16, SP, 0);
        a.eor(X9, X9, X16);
        a.movz(X10, 0xFFFF);
        a.and_(X9, X9, X10);
        a.cbnz(X9, done);
        a.movz(X9, 1);
        a.bind(done);
        a.mov(X0, X9);
        a.addi(SP, SP, 16);
        a.ret();
    }

    // h_rt_tcp_dns_exchange(x0=ws, x1=serverIdx, x2=queryLen)
    //     -> x0 = response length (>=0), or -1 on failure
    // Sends the query over a connected UDP socket (kernel filters replies to
    // the nameserver and surfaces ICMP errors), waits up to kDnsTimeoutSec
    // per attempt with ppoll, retries kDnsAttempts times, drops replies with a
    // mismatched ID or length < 12, and falls back to DNS-over-TCP when the
    // TC bit is set.  The response is written to ws+kOffResp.
    {
        a.bind("h_rt_tcp_dns_exchange");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.subi(SP, SP, 64);
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X21, X2);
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
        a.movz(X9, 24);
        a.mul(X10, X20, X9);
        lea(X22, X19, kOffServers);
        a.add(X22, X22, X10);
        a.ldr(X26, X22, 0);
        a.ldr(X27, X19, kOffDnsPort);
        a.str(XZR, SP, 0);
        a.str(XZR, SP, 8);
        a.str(XZR, SP, 16);
        a.str(XZR, SP, 24);
        a.cmpi(X26, 4);
        a.bcond(NE, exV6);
        a.movz(X9, 2);
        a.strb(X9, SP, 0);
        a.movz(X23, 16);
        a.movz(X9, 8);
        a.lsrv(X10, X27, X9);
        a.strb(X10, SP, 2);
        a.movz(X9, 255);
        a.and_(X10, X27, X9);
        a.strb(X10, SP, 3);
        for (int k = 0; k < 4; ++k) {
            a.ldrb(X11, X22, 8 + k);
            a.strb(X11, SP, 4 + k);
        }
        a.movz(X26, 2);
        a.b(exSocket);
        a.bind(exV6);
        a.movz(X9, 10);
        a.strb(X9, SP, 0);
        a.movz(X23, 28);
        a.movz(X9, 8);
        a.lsrv(X10, X27, X9);
        a.strb(X10, SP, 2);
        a.movz(X9, 255);
        a.and_(X10, X27, X9);
        a.strb(X10, SP, 3);
        a.ldr(X11, X22, 8);
        a.str(X11, SP, 8);
        a.ldr(X11, X22, 16);
        a.str(X11, SP, 16);
        a.movz(X26, 10);
        a.bind(exSocket);
        a.mov(X0, X26);
        a.movz(X1, 2);
        a.movz(X2, 0);
        a.movz(X8, kSysSocket);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, exFail);
        a.mov(X24, X0);
        a.mov(X0, X24);
        a.addi(X1, SP, 0);
        a.mov(X2, X23);
        a.movz(X8, kSysConnect);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GE, exStart);
        a.mov(X0, X24);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.b(exFail);
        a.bind(exStart);
        a.movz(X25, 0);
        a.bind(exAttempt);
        a.mov(X0, X24);
        lea(X1, X19, kOffQuery);
        a.mov(X2, X21);
        a.movz(X3, 0);
        a.movz(X4, 0);
        a.movz(X5, 0);
        a.movz(X8, kSysSendto);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GE, exSent);
        a.neg(X9, X0);
        a.cmpi(X9, 4);
        a.bcond(EQ, exAttempt);
        a.b(exNextAttempt);
        a.bind(exSent);
        a.movz(X28, 0);
        a.bind(exRecvLoop);
        imm(X9, 0x100000000ULL);
        a.orr(X9, X24, X9);
        a.str(X9, SP, 32);
        a.movz(X9, static_cast<uint16_t>(kDnsTimeoutSec));
        a.str(X9, SP, 40);
        a.str(XZR, SP, 48);
        a.addi(X0, SP, 32);
        a.movz(X1, 1);
        a.addi(X2, SP, 40);
        a.movz(X3, 0);
        a.movz(X4, 0);
        a.movz(X8, kSysPpoll);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(GT, exPollReady);
        a.bcond(EQ, exNextAttempt);
        a.neg(X9, X0);
        a.cmpi(X9, 4);
        a.bcond(EQ, exRecvLoop);
        a.b(exNextAttempt);
        a.bind(exPollReady);
        a.mov(X0, X24);
        lea(X1, X19, kOffResp);
        imm(X2, 4096);
        a.movz(X3, 0);
        a.movz(X4, 0);
        a.movz(X5, 0);
        a.movz(X8, kSysRecvfrom);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LT, exRecvErr);
        a.mov(X9, X0);
        a.cmpi(X9, 12);
        a.bcond(LT, exMoreRecv);
        ldrbAt(X10, X19, static_cast<int32_t>(kOffQuery));
        ldrbAt(X11, X19, static_cast<int32_t>(kOffResp));
        a.cmp(X10, X11);
        a.bcond(NE, exMoreRecv);
        ldrbAt(X10, X19, static_cast<int32_t>(kOffQuery + 1));
        ldrbAt(X11, X19, static_cast<int32_t>(kOffResp + 1));
        a.cmp(X10, X11);
        a.bcond(NE, exMoreRecv);
        ldrbAt(X10, X19, static_cast<int32_t>(kOffResp + 2));
        a.movz(X11, 2);
        a.and_(X12, X10, X11);
        a.cbnz(X12, exTruncated);
        a.mov(X28, X9);
        a.mov(X0, X24);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.mov(X0, X28);
        a.b(exRet);
        a.bind(exRecvErr);
        a.neg(X9, X0);
        a.cmpi(X9, 4);
        a.bcond(EQ, exRecvLoop);
        a.b(exNextAttempt);
        a.bind(exMoreRecv);
        a.addi(X28, X28, 1);
        a.cmpi(X28, 4);
        a.bcond(LT, exRecvLoop);
        a.b(exNextAttempt);
        a.bind(exTruncated);
        a.mov(X0, X24);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.mov(X2, X21);
        a.bl("h_rt_tcp_dns_exchange_tcp");
        a.b(exRet);
        a.bind(exNextAttempt);
        a.addi(X25, X25, 1);
        a.cmpi(X25, static_cast<uint32_t>(kDnsAttempts));
        a.bcond(LT, exAttempt);
        a.bind(exCloseFail);
        a.mov(X0, X24);
        a.movz(X8, kSysClose);
        a.svc(0);
        a.bind(exFail);
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.bind(exRet);
        a.addi(SP, SP, 64);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // h_rt_tcp_dns_parse(x0=ws, x1=msgLen, x2=qtype, x3=qid)
    //     -> x0 >= 0: number of addresses appended to the candidate list
    //        -1 malformed/bad ID, -2 NXDOMAIN, -4 other RCODE
    // Validates the header, skips the question section, then follows CNAME
    // chains (up to kMaxCnameChain, rescanning the answer section each hop)
    // matching owner names case-insensitively and decoding compressed names
    // via h_rt_tcp_dns_name.  Only IN-class A/AAAA records whose owner is the
    // current target name are accepted; TTL is ignored.
    {
        a.bind("h_rt_tcp_dns_parse");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.subi(SP, SP, 96);
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.mov(X21, X2);
        a.mov(X22, X3);
        lea(X23, X19, kOffResp);
        a.movz(X24, 0);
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
        a.cmpi(X20, 12);
        a.bcond(LT, dpBad);
        a.ldrb(X9, X23, 0);
        a.movz(X10, 8);
        a.lslv(X9, X9, X10);
        a.ldrb(X11, X23, 1);
        a.orr(X9, X9, X11);
        a.cmp(X9, X22);
        a.bcond(NE, dpBad);
        a.ldrb(X9, X23, 2);
        a.movz(X10, 0x80);
        a.and_(X11, X9, X10);
        a.cbz(X11, dpBad);
        // opcode must be QUERY (0): bits 3..6 of the flags high byte
        a.movz(X10, 0x78);
        a.and_(X11, X9, X10);
        a.cbnz(X11, dpBad);
        a.movz(X10, 0x02);
        a.and_(X11, X9, X10);
        a.cbnz(X11, dpBad);
        a.ldrb(X9, X23, 3);
        a.movz(X10, 0x0F);
        a.and_(X11, X9, X10);
        a.cmpi(X11, 3);
        a.bcond(EQ, dpNx);
        a.cbnz(X11, dpOther);
        a.ldrb(X9, X23, 4);
        a.movz(X10, 8);
        a.lslv(X9, X9, X10);
        a.ldrb(X11, X23, 5);
        a.orr(X9, X9, X11);
        a.cmpi(X9, 8);
        a.bcond(GT, dpBad);
        a.mov(X28, X9);
        a.movz(X25, 12);
        a.movz(X26, 0);
        a.bind(qdLoop);
        a.cmp(X26, X28);
        a.bcond(GE, qdDone);
        a.mov(X0, X23);
        a.mov(X1, X20);
        a.mov(X2, X25);
        lea(X3, X19, kOffScratch);
        a.movz(X4, 256);
        a.bl("h_rt_tcp_dns_name");
        a.cmpi(X0, 0);
        a.bcond(LT, dpBad);
        a.mov(X25, X0);
        a.addi(X25, X25, 4);
        a.cmp(X25, X20);
        a.bcond(GT, dpBad);
        a.addi(X26, X26, 1);
        a.b(qdLoop);
        a.bind(qdDone);
        a.ldrb(X9, X23, 6);
        a.movz(X10, 8);
        a.lslv(X9, X9, X10);
        a.ldrb(X11, X23, 7);
        a.orr(X9, X9, X11);
        a.cmpi(X9, 64);
        a.bcond(GT, dpBad);
        a.str(X9, SP, 8);
        a.str(X25, SP, 0);
        a.cbz(X9, dpZero);
        a.ldr(X10, X19, kOffHostLen);
        a.str(X10, SP, 64);
        lea(X0, X19, kOffCurName);
        lea(X1, X19, kOffHost);
        a.mov(X2, X10);
        a.bl("h_rt_tcp_memcpy");
        a.str(XZR, SP, 32);
        a.bind(chainLoop);
        a.str(XZR, SP, 40);
        a.ldr(X25, SP, 0);
        a.movz(X26, 0);
        a.bind(recLoop);
        a.ldr(X9, SP, 8);
        a.cmp(X26, X9);
        a.bcond(GE, chainScanDone);
        a.mov(X0, X23);
        a.mov(X1, X20);
        a.mov(X2, X25);
        lea(X3, X19, kOffScratch);
        a.movz(X4, 256);
        a.bl("h_rt_tcp_dns_name");
        a.cmpi(X0, 0);
        a.bcond(LT, dpBad);
        a.mov(X27, X0);
        a.mov(X28, X1);
        a.addi(X9, X27, 10);
        a.cmp(X9, X20);
        a.bcond(GT, dpBad);
        a.add(X9, X23, X27);
        a.ldrb(X10, X9, 0);
        a.movz(X11, 8);
        a.lslv(X10, X10, X11);
        a.ldrb(X12, X9, 1);
        a.orr(X10, X10, X12);
        a.ldrb(X12, X9, 2);
        a.lslv(X12, X12, X11);
        a.ldrb(X13, X9, 3);
        a.orr(X12, X12, X13);
        a.ldrb(X13, X9, 8);
        a.lslv(X13, X13, X11);
        a.ldrb(X14, X9, 9);
        a.orr(X13, X13, X14);
        a.addi(X14, X27, 10);
        a.add(X15, X14, X13);
        a.cmp(X15, X20);
        a.bcond(GT, dpBad);
        a.str(X14, SP, 48);
        a.str(X13, SP, 56);
        a.cmpi(X12, 1);
        a.bcond(NE, recNext);
        a.ldr(X9, SP, 64);
        a.cmp(X28, X9);
        a.bcond(NE, recNext);
        lea(X0, X19, kOffScratch);
        lea(X1, X19, kOffCurName);
        a.mov(X2, X28);
        a.bl("h_rt_tcp_memeq");
        a.cbz(X0, recNext);
        a.add(X9, X23, X27);
        a.ldrb(X10, X9, 0);
        a.movz(X11, 8);
        a.lslv(X10, X10, X11);
        a.ldrb(X12, X9, 1);
        a.orr(X10, X10, X12);
        a.cmpi(X10, 5);
        a.bcond(NE, notCname);
        a.mov(X0, X23);
        a.mov(X1, X20);
        a.ldr(X2, SP, 48);
        lea(X3, X19, kOffCname);
        a.movz(X4, 256);
        a.bl("h_rt_tcp_dns_name");
        a.cmpi(X0, 0);
        a.bcond(LT, dpBad);
        a.mov(X9, X1);
        a.cbz(X9, dpBad);
        a.cmpi(X9, 253);
        a.bcond(GT, dpBad);
        a.str(X9, SP, 72);
        lea(X0, X19, kOffCurName);
        lea(X1, X19, kOffCname);
        a.mov(X2, X9);
        a.bl("h_rt_tcp_memcpy");
        a.ldr(X9, SP, 72);
        a.str(X9, SP, 64);
        a.movz(X9, 1);
        a.str(X9, SP, 40);
        a.b(chainScanDone);
        a.bind(notCname);
        a.cmp(X10, X21);
        a.bcond(NE, recNext);
        a.cmpi(X10, 1);
        a.bcond(NE, checkAAAA);
        a.ldr(X13, SP, 56);
        a.cmpi(X13, 4);
        a.bcond(NE, recNext);
        a.mov(X0, X19);
        a.movz(X1, 4);
        a.ldr(X9, SP, 48);
        a.add(X2, X23, X9);
        a.bl("h_rt_tcp_add_cand");
        a.addi(X24, X24, 1);
        a.b(recNext);
        a.bind(checkAAAA);
        a.cmpi(X10, 28);
        a.bcond(NE, recNext);
        a.ldr(X13, SP, 56);
        a.cmpi(X13, 16);
        a.bcond(NE, recNext);
        a.mov(X0, X19);
        a.movz(X1, 6);
        a.ldr(X9, SP, 48);
        a.add(X2, X23, X9);
        a.bl("h_rt_tcp_add_cand");
        a.addi(X24, X24, 1);
        a.bind(recNext);
        a.ldr(X9, SP, 48);
        a.ldr(X10, SP, 56);
        a.add(X25, X9, X10);
        a.addi(X26, X26, 1);
        a.b(recLoop);
        a.bind(chainScanDone);
        a.ldr(X9, SP, 40);
        a.cbz(X9, dpDone);
        a.ldr(X9, SP, 32);
        a.addi(X9, X9, 1);
        a.str(X9, SP, 32);
        a.cmpi(X9, static_cast<uint32_t>(kMaxCnameChain));
        a.bcond(LT, chainLoop);
        a.b(dpBad);
        a.bind(dpDone);
        a.mov(X0, X24);
        a.b(dpRet);
        a.bind(dpZero);
        a.movz(X0, 0);
        a.b(dpRet);
        a.bind(dpNx);
        a.movImm(X0, static_cast<uint64_t>(-2));
        a.b(dpRet);
        a.bind(dpOther);
        a.movImm(X0, static_cast<uint64_t>(-4));
        a.b(dpRet);
        a.bind(dpBad);
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.bind(dpRet);
        a.addi(SP, SP, 96);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

    // h_rt_tcp_dns_resolve(x0=ws): resolve ws host (kind 4) via DNS and append
    // A (IPv4) then AAAA (IPv6) candidates.  A NXDOMAIN answer on the A query
    // stops immediately (name does not exist); if no server answered the A
    // query at all (all timeouts/errors) the AAAA query is skipped to avoid
    // doubling the wait.  The first server that answers with NOERROR/empty
    // terminates that query type.
    {
        a.bind("h_rt_tcp_dns_resolve");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.subi(SP, SP, 32);
        a.mov(X19, X0);
        std::string typeLoop = a.newLabel("dr_typeloop");
        std::string serverLoop = a.newLabel("dr_serverloop");
        std::string nextServer = a.newLabel("dr_nextserver");
        std::string gotNx = a.newLabel("dr_gotnx");
        std::string parseGood = a.newLabel("dr_parsegood");
        std::string serversDone = a.newLabel("dr_serversdone");
        std::string resolveDone = a.newLabel("dr_done");
        a.bl("h_rt_tcp_random_id");
        a.mov(X20, X0);
        a.movz(X21, 1);
        a.bind(typeLoop);
        a.movz(X25, 0);
        lea(X0, X19, kOffQuery);
        lea(X1, X19, kOffHost);
        a.ldr(X2, X19, kOffHostLen);
        a.mov(X3, X21);
        a.mov(X4, X20);
        a.bl("h_rt_tcp_dns_build_query");
        a.cmpi(X0, 0);
        a.bcond(LT, resolveDone);
        a.mov(X24, X0);
        a.movz(X23, 0);
        a.movz(X22, 0);
        a.bind(serverLoop);
        a.ldr(X9, X19, kOffSrvCnt);
        a.cmp(X22, X9);
        a.bcond(GE, serversDone);
        a.mov(X0, X19);
        a.mov(X1, X22);
        a.mov(X2, X24);
        a.bl("h_rt_tcp_dns_exchange");
        a.cmpi(X0, 0);
        a.bcond(LT, nextServer);
        a.mov(X1, X0);
        a.mov(X0, X19);
        a.mov(X2, X21);
        a.mov(X3, X20);
        a.bl("h_rt_tcp_dns_parse");
        a.cmpi(X0, 0);
        a.bcond(GE, parseGood);
        a.movImm(X9, static_cast<uint64_t>(-2));
        a.cmp(X0, X9);
        a.bcond(EQ, gotNx);
        a.b(nextServer);
        a.bind(gotNx);
        a.movz(X23, 1);
        a.movz(X25, 1);
        a.b(serversDone);
        a.bind(parseGood);
        a.movz(X23, 1);
        a.b(serversDone);
        a.bind(nextServer);
        a.addi(X22, X22, 1);
        a.b(serverLoop);
        a.bind(serversDone);
        a.cbnz(X25, resolveDone);
        a.cmpi(X21, 1);
        a.bcond(NE, resolveDone);
        a.cbz(X23, resolveDone);
        a.movz(X21, 28);
        a.b(typeLoop);
        a.bind(resolveDone);
        a.addi(SP, SP, 32);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }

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
    // Local frame: kWsSize-byte resolver workspace at SP (see the kOff*
    // constants); helpers receive its base pointer in X21.
    {
        a.bind("h_rt_tcp_connect");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        spSub(kWsSize);
        a.mov(X19, X0);  // host String (for the error message)
        a.mov(X20, X1);  // port
        a.addi(X21, SP, 0);  // ws
        // The resolver workspace is a reusable stack frame: clear the
        // candidate count so a later tcp_connect resolves fresh.  Without
        // this, candidates from an earlier call survive (and can wrongly
        // satisfy a later lookup once 16 stale entries accumulate).
        a.str(XZR, X21, kOffCands);
        std::string badPort = a.newLabel("tcn_badport");
        std::string badHost = a.newLabel("tcn_badhost");
        std::string k2 = a.newLabel("tcn_k2");
        std::string k3 = a.newLabel("tcn_k3");
        std::string k4 = a.newLabel("tcn_k4");
        std::string resolved = a.newLabel("tcn_resolved");
        std::string connFail = a.newLabel("tcn_connfail");
        std::string ret = a.newLabel("tcn_ret");

        // Port range check (signed): 0 <= port <= 65535.
        a.cmpi(X20, 0);
        a.bcond(LT, badPort);
        imm(X9, 65535);
        a.cmp(X20, X9);
        a.bcond(GT, badPort);

        // Normalize and classify the host.
        a.mov(X0, X21);
        a.mov(X1, X19);
        a.ldur(X2, X19, -8);
        a.bl("h_rt_tcp_prepare_host");
        a.cbz(X0, badHost);
        a.ldr(X22, X21, kOffKind);
        a.cmpi(X22, 1);
        a.bcond(NE, k2);
        // IPv4 literal
        a.mov(X0, X21);
        a.movz(X1, 4);
        lea(X2, X21, kOffLitAddr);
        a.bl("h_rt_tcp_add_cand");
        a.b(resolved);
        a.bind(k2);
        a.cmpi(X22, 2);
        a.bcond(NE, k3);
        // IPv6 literal
        a.mov(X0, X21);
        a.movz(X1, 6);
        lea(X2, X21, kOffLitAddr);
        a.bl("h_rt_tcp_add_cand");
        a.b(resolved);
        a.bind(k3);
        a.cmpi(X22, 3);
        a.bcond(NE, k4);
        // localhost: 127.0.0.1 first, then ::1 as a fallback
        a.mov(X0, X21);
        a.movz(X1, 4);
        a.movAbs(X2, "h_net_addr_v4_loopback");
        a.bl("h_rt_tcp_add_cand");
        a.mov(X0, X21);
        a.movz(X1, 6);
        a.movAbs(X2, "h_net_addr_v6_loopback");
        a.bl("h_rt_tcp_add_cand");
        a.b(resolved);
        a.bind(k4);
        // hostname (hosts file, then DNS)
        a.mov(X0, X21);
        a.bl("h_rt_tcp_hosts_lookup");
        a.ldr(X9, X21, kOffCands);
        a.cbnz(X9, resolved);
        a.mov(X0, X21);
        a.bl("h_rt_tcp_dns_config");
        a.ldr(X9, X21, kOffSrvCnt);
        a.cbz(X9, badHost);
        a.mov(X0, X21);
        a.bl("h_rt_tcp_dns_resolve");
        a.ldr(X9, X21, kOffCands);
        a.cbz(X9, badHost);
        a.b(resolved);
        a.bind(resolved);
        a.mov(X0, X21);
        a.mov(X1, X20);
        a.bl("h_rt_tcp_connect_candidates");
        a.cmpi(X0, 0);
        a.bcond(LT, connFail);
        // Ok(fd)
        a.mov(X1, X0);
        a.movz(X0, 0);
        a.bl("h_rt_tcp_make_block");
        a.b(ret);

        a.bind(connFail);
        // X1 = positive errno from connect_candidates
        a.neg(X1, X1);
        hstr(X0, sConnectPrefix);
        a.bl("h_rt_tcp_make_errno");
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

        a.bind(ret);
        spAdd(kWsSize);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();
    }
}
