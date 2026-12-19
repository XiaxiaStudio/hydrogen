#pragma once

#include "arm64.hpp"

// Native AArch64 runtime module for Hydrogen's TCP builtins:
//
//     tcp_listen(port)        -> Result<Int, String>       (listener fd)
//     tcp_accept(listener)    -> Result<Int, String>       (connection fd)
//     tcp_read(fd, maxBytes)  -> Result<String, String>
//     tcp_write(fd, data)     -> Result<Unit, String>
//     tcp_close(fd)           -> Result<Unit, String>
//     tcp_connect(host, port) -> Result<Int, String>       (connection fd)
//
// Everything is emitted as pure AArch64 machine code using only Linux syscalls
// and the core runtime helpers (`h_rt_alloc`, `h_rt_str_concat`,
// `h_rt_i64_to_str`); no libc, libm, DNS resolver, or external library is used.
//
// Usage:
//     a64::Asm a;
//     emitNativeRuntime(a);       // core runtime: h_rt_alloc, h_rt_write, ...
//     emitNativeTcpRuntime(a);    // this module (order relative to core is free)
//     ... user code, _start, ...
//     a.buildElf("_start");
//
// `emitNativeNetRuntime(a)` is an inline alias for `emitNativeTcpRuntime(a)`.
//
// ---------------------------------------------------------------------------
// Calling convention (identical to the rest of the native runtime)
// ---------------------------------------------------------------------------
//   * Arguments in x0..x7, result in x0 (`bl label` / `ret`).
//   * x19..x30 and SP are preserved; x0..x18 may be clobbered.
//   * SP is 16-byte aligned at every call boundary and throughout this module.
//   * Memory is obtained only through `bl h_rt_alloc` (bump allocator, never
//     freed; results are handed back to the H heap).
//   * Result layout (16-byte heap block):
//         [0] = tag     (0 = Ok, 1 = Err)
//         [8] = payload (8-byte slot)
//     Int payload is the raw signed integer (file descriptor); String payload
//     is an H String pointer; Unit payload is 0.
//   * H String layout: pointer to UTF-8 bytes, u64 byte length at [ptr - 8].
//     Bytes are not NUL-terminated.
//
// ---------------------------------------------------------------------------
// Public labels emitted by emitNativeTcpRuntime (all prefixed h_rt_tcp_)
// ---------------------------------------------------------------------------
//
//   h_rt_tcp_listen(x0 = port Int) -> x0 = Result<Int, String>
//       Validates 0 <= port <= 65535 (otherwise Err("invalid port")).
//       socket(AF_INET=2, SOCK_STREAM=1, 0); setsockopt(fd, SOL_SOCKET=1,
//       SO_REUSEADDR=2, &one=1, 4) (failure ignored, like the C++ runtime);
//       bind(fd, 0.0.0.0:port, 16); listen(fd, 128).
//       On success: Ok(fd).  On failure: Err("socket: <strerror>"),
//       Err("bind: <strerror>") or Err("listen: <strerror>"); the socket is
//       closed on bind/listen failure.
//
//   h_rt_tcp_accept(x0 = listener Int) -> x0 = Result<Int, String>
//       accept(fd, NULL, NULL).  Success: Ok(connfd).  Failure:
//       Err("accept: <strerror>").
//
//   h_rt_tcp_read(x0 = fd Int, x1 = maxBytes Int) -> x0 = Result<String, String>
//       Matches runtime/h_runtime.hpp: maxBytes <= 0 is replaced by 4096,
//       and values > 1048576 are clamped to 1048576.  recvfrom(fd, buf,
//       max, 0, NULL, NULL) is called once; EINTR is retried.
//       n == 0 (EOF) -> Ok(""); n > 0 -> Ok(copy of the n bytes);
//       n < 0 -> Err("read: <strerror>").
//
//   h_rt_tcp_write(x0 = fd Int, x1 = data String) -> x0 = Result<Unit, String>
//       Loops sendto(fd, data + off, len - off, MSG_NOSIGNAL=0x4000, NULL, 0)
//       until all bytes are sent; partial writes continue, EINTR is retried.
//       MSG_NOSIGNAL makes a write to a peer-closed connection return
//       Err("write: Broken pipe") / Err("write: Connection reset by peer")
//       instead of killing the process with SIGPIPE.
//       Empty data returns Ok(Unit) without a syscall.  As in the C++ runtime,
//       a sendto returning 0 is treated as end of the loop -> Ok(Unit).
//
//   h_rt_tcp_close(x0 = fd Int) -> x0 = Result<Unit, String>
//       close(fd).  Success: Ok(Unit) (tag 0, payload 0).
//       Failure: Err("close: <strerror>").
//
//   h_rt_tcp_connect(x0 = host String, x1 = port Int) -> x0 = Result<Int, String>
//       host resolution is intentionally minimal (no DNS): the exact string
//       "localhost" maps to 127.0.0.1, and dotted-quad IPv4 literals
//       "a.b.c.d" (decimal octets 0..255, 4 octets, no extra characters;
//       leading zeros are read as decimal) are accepted.  Anything else returns
//       Err("connect: cannot resolve host <host>") without touching sockets.
//       Ports outside 0..65535 return Err("connect: invalid port").
//       socket(AF_INET=2, SOCK_STREAM=1, 0); connect(fd, host:port, 16).
//       Success: Ok(fd).  Failure: Err("socket: <strerror>") or
//       Err("connect: <strerror>") (the socket is closed on connect failure).
//
// Internal helper labels (also prefixed h_rt_tcp_, same ABI; not intended as
// codegen builtins):
//   h_rt_tcp_make_block(x0=tag, x1=payload) -> x0=16-byte Result block
//   h_rt_tcp_make_err1(x0=message String) -> x0=Result Err(message)
//   h_rt_tcp_make_errno(x0=prefix String, x1=negative errno) -> x0=Result Err
//       (prefix + strerror(errno))
//   h_rt_tcp_errno_msg(x0=positive errno) -> x0=H String message
//   h_rt_tcp_str_from_buf(x0=src, x1=len) -> x0=H String copy
//   h_rt_tcp_parse_host(x0=host String) -> x0=packed IPv4 (octet0 in bits
//       0..7, octet1 in bits 8..15, ...), x1=1 on success; x0=0, x1=0 on
//       failure.  Feeding x0 through `lsl #32` places the four octets in
//       network order into the sockaddr_in address field on little-endian
//       AArch64.
//
// ---------------------------------------------------------------------------
// Data labels (all static, read-only, prefixed h_net_)
// ---------------------------------------------------------------------------
//   h_net_empty_str               header of the empty H String ("")
//   h_net_localhost               "localhost" bytes used by parse_host
//   h_net_prefix_*                error prefixes ("socket: ", "bind: ", ...)
//   h_net_msg_*                   stand-alone messages ("invalid port", ...)
//   h_net_errmsg_*                errno -> glibc strerror text table
// No mutable globals are emitted, so the module is reentrant modulo the
// bump allocator.
//
// ---------------------------------------------------------------------------
// Error message texts actually emitted (for tests / reporting)
// ---------------------------------------------------------------------------
//   invalid port
//   connect: invalid port
//   connect: cannot resolve host <host>
//   socket: <strerror>
//   bind: <strerror>
//   listen: <strerror>
//   accept: <strerror>
//   read: <strerror>
//   write: <strerror>
//   close: <strerror>
//   connect: <strerror>
//
// <strerror> is resolved without libc: a table maps the errnos that sockets
// and file descriptors commonly return to the exact glibc strerror() strings
// on Linux (e.g. 9 -> "Bad file descriptor", 32 -> "Broken pipe",
// 98 -> "Address already in use", 104 -> "Connection reset by peer",
// 111 -> "Connection refused"); unknown errnos become "Unknown error <N>".
// Prefixes follow runtime/h_runtime.hpp (which says "socket: ...", not
// "cannot create socket: ...").
//
// ---------------------------------------------------------------------------
// Known limitations / differences from the C++ reference runtime
// ---------------------------------------------------------------------------
//   * No DNS, no /etc/hosts lookup beyond "localhost", no IPv6, no TLS, no
//     abstract Unix sockets.  Only dotted-quad IPv4 and "localhost" work.
//   * "localhost" is matched case-sensitively and must be exact.
//   * tcp_read maps maxBytes <= 0 to 4096 and clamps to 1 MiB, matching the
//     C++ runtime.
//   * tcp_read allocates a maxBytes-sized scratch buffer with h_rt_alloc and
//     does not shrink/free it; the returned string is a second allocation.
//   * tcp_listen uses a backlog of 128 (the C++ runtime uses 16); SO_REUSEADDR
//     is set, SO_REUSEPORT is not.
//   * Blocking sockets only; no timeouts, non-blocking mode, or socket options
//     beyond SO_REUSEADDR.
//   * EINTR is retried for recvfrom/sendto; accept/connect/socket/bind/listen/
//     close report EINTR as an error, matching the C++ runtime's behaviour.
//   * A sendto returning 0 mid-write ends the write loop as Ok(Unit), matching
//     the C++ tcp_write loop; it does not report a short write.
//   * tcp_close closes whatever descriptor/integer it is given.
//   * The C++ runtime ignores SIGPIPE globally; this module instead passes
//     MSG_NOSIGNAL on every sendto, so it does not depend on process signal
//     setup.
//   * Error text for invalid host uses "connect: cannot resolve host <host>"
//     (per the native backend contract) rather than the C++ runtime's
//     "resolve: <gai_strerror>" text.
//
// ---------------------------------------------------------------------------
// Future work: DNS and IPv6 (design only; not implemented in this module)
// ---------------------------------------------------------------------------
//   Both are deliberately out of scope for the current pure-syscall module,
//   but the following incremental plan keeps the existing ABI:
//   1) IPv6 literals (small, low risk): extend parse_host to detect a host
//      containing ':' and parse a full/compressed IPv6 literal (up to 8
//      groups of 1-4 hex digits, at most one "::", optional embedded IPv4
//      tail) into a 128-bit address; tcp_connect then uses AF_INET6 (10) and
//      a 28-byte sockaddr_in6 (family u16, port be16, flowinfo u32, addr
//      [16] be bytes, scope_id u32).  tcp_listen would need an optional
//      family/bind-address variant to serve v6.  "localhost" should try
//      ::1 then 127.0.0.1 (happy-eyeballs can be approximated by trying
//      candidates sequentially, mirroring the C++ getaddrinfo loop).
//   2) DNS resolver (larger): read /etc/resolv.conf for `nameserver` lines
//      (fallback 127.0.0.1, honour `search`/`domain` for bare names), build
//      an A/AAAA query (UDP to port 53, random 16-bit ID from
//      clock_gettime/brk entropy, RD=1), send via socket(AF_INET,SOCK_DGRAM)
//      with a 2-3 s timeout via poll, parse the response with CNAME
//      following/loop protection, compression pointers, truncated (TC)
//      fallback to TCP, and map answers into the candidate list used by
//      tcp_connect.  Also consult /etc/hosts for the common local case.
//      Error text should become "resolve: <gai error text>" to match the
//      C++ reference once real resolution exists.
//   3) Tests: extend rt_net_test with ::1 echo, IPv4-mapped IPv6, /etc/hosts
//      entries, and a mock DNS server on 127.0.0.1:53 (requires no root if
//      nameserver config is overridable via an internal env var/global for
//      tests), plus negative/bad-packet/timeout cases.
void emitNativeTcpRuntime(a64::Asm& a);

// Alias accepted by some integration code; identical behaviour.
inline void emitNativeNetRuntime(a64::Asm& a) { emitNativeTcpRuntime(a); }
