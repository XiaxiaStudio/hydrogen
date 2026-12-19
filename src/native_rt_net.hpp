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
// `h_rt_i64_to_str`); no libc, libm, getaddrinfo/resolver library, or external
// library is used.  Hostname resolution (IPv4/IPv6 literals, /etc/hosts,
// /etc/resolv.conf + UDP/TCP DNS queries) is implemented inside this module.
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
//   * Heap memory is obtained only through `bl h_rt_alloc` (bump allocator,
//     never freed; results are handed back to the H heap).  tcp_connect's
//     resolver workspace and file/environment buffers live on the stack, so
//     resolution leaks nothing.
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
//       Ports outside 0..65535 return Err("connect: invalid port") before any
//       host work.  The host is normalized (optional enclosing [] stripped,
//       ASCII lowercase, one trailing '.' stripped, length 1..255, printable
//       ASCII only) and classified:
//         * dotted-quad IPv4 literal "a.b.c.d" (four decimal octets 0..255,
//           1-3 digits each, leading zeros read as decimal) -> AF_INET;
//         * IPv6 literal (any host containing ':'; must parse as 8 x 16-bit
//           groups with at most one "::" and an optional embedded dotted-quad
//           tail; e.g. "::1", "2001:db8::1", "::ffff:127.0.0.1", "[::1]")
//           -> AF_INET6 with a 28-byte sockaddr_in6 (family=10,
//           port be16, flowinfo=0, addr[16], scope_id=0);
//         * "localhost" (case-insensitive, optional trailing dot) -> the
//           fixed candidate list [127.0.0.1, ::1]; /etc/hosts is not consulted;
//         * otherwise a hostname: labels are 1..63 chars of [a-z0-9_-], total
//           <= 253 bytes.  A name made only of digits and dots that is not a
//           valid IPv4 literal fails immediately (no DNS query).  Hostnames
//           are resolved from /etc/hosts first (address/name tokens,
//           A/AAAA, ASCII case-insensitive, all matching entries in file
//           order), then from DNS (see "Resolver: DNS policy" below) when the
//           hosts file yielded nothing.
//       Candidates are then tried in order: for each address create
//       socket(family, SOCK_STREAM=1, 0), connect(fd, sockaddr, 16|28); on
//       success Ok(fd); on failure close and try the next address.  If all
//       candidates fail: Err("connect: <strerror(last connect errno)>")
//       (ECONNREFUSED if no errno was recorded).  A socket() failure records
//       an errno only when no earlier error exists, so "localhost" still
//       reports the IPv4 connect error on IPv6-disabled systems.
//       Resolution failure (bad syntax, NXDOMAIN, timeout, no nameserver,
//       malformed DNS replies) returns
//       Err("connect: cannot resolve host <original host>").
//       Candidate order: hosts file order; DNS A answers in answer order,
//       then AAAA answers, so IPv4 is preferred.
//
//       Environment overrides (read from /proc/self/environ, Linux only):
//         H_RESOLV_CONF=<path>  resolv.conf path used instead of
//                               /etc/resolv.conf.  When set, the file is
//                               authoritative: a missing file or one without
//                               nameserver lines means "no DNS servers"
//                               (immediate resolution failure, no fallback).
//         H_DNS_PORT=<0..65535> overrides the DNS port (default 53) for all
//                               nameservers (also used by DNS-over-TCP).
//       Without H_RESOLV_CONF, a missing/unreadable /etc/resolv.conf or one
//       with no usable nameserver lines falls back to 127.0.0.1 and 8.8.8.8.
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
//       AArch64.  (Legacy helper kept for ABI compatibility; tcp_connect now
//       uses parse_ipv4/parse_ipv6/prepare_host.)
//   h_rt_tcp_parse_ipv4(x0=ptr, x1=len, x2=out4) -> x0=1 ok / 0 fail
//   h_rt_tcp_parse_ipv6(x0=ptr, x1=len, x2=out16) -> x0=1 ok / 0 fail
//   h_rt_tcp_prepare_host(x0=ws, x1=hostPtr, x2=hostLen) -> x0=1 ok / 0 fail
//       (fills ws normalized host + kind: 1 v4 literal, 2 v6 literal,
//        3 localhost, 4 hostname)
//   h_rt_tcp_add_cand(x0=ws, x1=family, x2=addrPtr) appends a candidate
//       {u64 family; 16-byte address} (max 16)
//   h_rt_tcp_connect_candidates(x0=ws, x1=port) -> x0=fd or -1, x1=errno
//   h_rt_tcp_hosts_lookup(x0=ws): /etc/hosts scan, appends candidates
//   h_rt_tcp_dns_config(x0=ws): parses resolv.conf/env into ws
//   h_rt_tcp_dns_resolve(x0=ws): A then AAAA queries, appends candidates
//   h_rt_tcp_dns_build_query(x0=qbuf, x1=host, x2=hostLen, x3=qtype, x4=qid)
//       -> x0=query length or -1
//   h_rt_tcp_dns_name(x0=msg, x1=msgLen, x2=off, x3=out, x4=cap)
//       -> x0=next offset or -1, x1=lowercase dotted name length or -1
//   h_rt_tcp_dns_exchange(x0=ws, x1=serverIdx, x2=qlen) -> x0=resp len or -1
//   h_rt_tcp_dns_exchange_tcp(x0=ws, x1=serverIdx, x2=qlen) -> len or -1
//   h_rt_tcp_dns_parse(x0=ws, x1=msgLen, x2=qtype, x3=qid)
//       -> x0>=0 addresses appended, -1 malformed/bad ID, -2 NXDOMAIN,
//          -4 other RCODE
//   h_rt_tcp_random_id() -> x0=16-bit transaction ID
//   h_rt_tcp_read_file(x0=pathPtr, x1=pathLen, x2=dest, x3=cap) -> len or -1
//   h_rt_tcp_getenv(x0=namePtr, x1=nameLen, x2=dest, x3=cap) -> len or -1
//   h_rt_tcp_memeq / h_rt_tcp_memeq_ci / h_rt_tcp_memcpy / h_rt_tcp_memzero
//   h_rt_tcp_hexval
//
// ---------------------------------------------------------------------------
// Data labels (all static, read-only, prefixed h_net_)
// ---------------------------------------------------------------------------
//   h_net_empty_str               header of the empty H String ("")
//   h_net_localhost               "localhost" bytes used by parse_host
//   h_net_path_etc_hosts          "/etc/hosts"
//   h_net_path_resolv_conf        "/etc/resolv.conf"
//   h_net_path_proc_environ       "/proc/self/environ"
//   h_net_env_resolv_conf         "H_RESOLV_CONF"
//   h_net_env_dns_port            "H_DNS_PORT"
//   h_net_keyword_nameserver      "nameserver"
//   h_net_addr_v4_loopback        127.0.0.1 (zero-padded to 16 bytes)
//   h_net_addr_v6_loopback        ::1 (16 bytes)
//   h_net_prefix_*                error prefixes ("socket: ", "bind: ", ...)
//   h_net_msg_*                   stand-alone messages ("invalid port", ...)
//   h_net_errmsg_*                errno -> glibc strerror text table
// No mutable globals are emitted, so the module is reentrant modulo the
// bump allocator.
//
// ---------------------------------------------------------------------------
// Resolver: DNS policy (implemented in this module; syscalls only)
// ---------------------------------------------------------------------------
//   1. Config.  H_RESOLV_CONF (if set and non-empty) names the resolv.conf
//      file; otherwise /etc/resolv.conf is read (up to 2048 bytes).  Lines
//      are tokenized: '#'/';' comments, "nameserver <addr>" (up to 4, IPv4
//      dotted-quad or IPv6 literal, optional [] around IPv6).  "search",
//      "domain", "options" and unknown keywords are ignored (no search-domain
//      expansion).  Missing/unreadable file or zero nameservers: with
//      H_RESOLV_CONF set -> no DNS servers (fail immediately); otherwise
//      fallback servers 127.0.0.1 and 8.8.8.8.  H_DNS_PORT (decimal,
//      0..65535; invalid values ignored) overrides the port (default 53) for
//      every nameserver, including the TCP fallback.
//   2. Query.  Transaction ID from getrandom(2) (fallback: monotonic
//      clock ^ pid ^ stack), flags RD=1, QDCOUNT=1, one question with the
//      normalized lowercase name (wire-format labels, no trailing dot).
//      QTYPE A (1) is queried first, then AAAA (28), sequentially.
//   3. Transport.  For each nameserver (in config order) and query:
//      socket(family, SOCK_DGRAM) + connect() to the nameserver (the kernel
//      then filters replies and reports ICMP errors), sendto(query), ppoll
//      with a 1 s timeout, recvfrom into a 4096-byte buffer, up to 2 send
//      attempts.  Replies shorter than 12 bytes or with a mismatched ID are
//      dropped and the wait continues (up to 4 receives per attempt).  A
//      response with the TC bit set is re-requested over TCP to the same
//      nameserver/port: 2-byte big-endian length framing, SO_RCVTIMEO 1 s,
//      response length clamped to 4096 bytes.  sendto/receive errors,
//      timeouts, truncated/TCP failures, malformed replies and RCODEs other
//      than NOERROR/NXDOMAIN move on to the next nameserver.
//   4. Parse.  Header validated (msgLen >= 12, matching ID, QR=1, TC=0,
//      RCODE: 0 NOERROR, 3 NXDOMAIN -> stop; others -> server failure).
//      QDCOUNT must be <= 8 (questions skipped with the name decoder),
//      ANCOUNT <= 64.  Name decoding bounds-checks every label/pointer,
//      lowercases ASCII, rejects label types 0x40/0x80 and label length > 63,
//      limits compression to 16 pointer jumps and 255 expanded bytes, and
//      detects pointer loops.  Answer records are rescanned for each CNAME
//      hop; a CNAME whose owner equals the current target name (case-
//      insensitive) replaces the target with its RDATA name (which may be
//      compressed), up to 8 hops, after which the reply is malformed.  Only
//      IN-class A (RDLENGTH 4) and AAAA (RDLENGTH 16) records owned by the
//      current target name are accepted; TTL is ignored.  All bounds
//      (rdata + rdlength <= msgLen) are checked.
//   5. Semantics.  A NXDOMAIN answer to the A query stops resolution for the
//      name (AAAA is not queried).  If no nameserver answered the A query at
//      all (every exchange failed/timed out), the AAAA query is skipped to
//      avoid doubling the wait; if a server answered NOERROR (even with zero
//      answers) the AAAA query is still sent.  All A answers are appended as
//      IPv4 candidates in answer order, then all AAAA answers as IPv6
//      candidates; duplicates are kept.  Resolution has no cache and is
//      fully blocking.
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
// "connect: cannot resolve host <host>" is returned for every resolution
// failure: malformed host/address literal, hostname syntactically invalid,
// NXDOMAIN, all nameservers timing out, no configured nameserver, and
// malformed DNS replies.  <host> is the original host String.  The C++
// reference runtime instead returns "resolve: <gai_strerror>" from
// getaddrinfo; the native text is kept for compatibility with the existing
// native backend/tests.  "connect: <strerror>" is returned when resolution
// produced candidates but every connect() failed; the reported errno is the
// last connect() error (socket() errors are only used when no connect error
// was seen).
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
//   * IPv6 is supported for client connect() only.  tcp_listen stays an IPv4
//     0.0.0.0 listener (like the C++ reference); there is no IPv6 listen and
//     accepted sockets are not inspected.
//   * No TLS, no abstract Unix sockets, no SCTP/UDP, no non-blocking mode.
//   * "localhost" is handled specially (case-insensitive, optional trailing
//     dot) as [127.0.0.1, ::1] without consulting /etc/hosts, so a customized
//     hosts entry for localhost is ignored (the C++ getaddrinfo would use
//     /etc/hosts).
//   * IPv6 literals do not support scope/zone suffixes ("%eth0"); no IDN /
//     punycode conversion; hostnames are restricted to [a-z0-9_-] labels
//     after lowercasing (characters like '_' are passed to DNS unchanged).
//   * /etc/hosts is re-read on every hostname lookup; no NSS modules,
//     nsswitch.conf, HOSTALIASES, mDNS, LLMNR or NetBIOS.
//   * DNS: no search/domain expansion, no EDNS0/OPT, no DNS caching, no
//     DNSSEC, no DoT/DoH; only 4 nameservers are used.  IPv4 nameserver
//     entries without brackets and IPv6 literals (with or without []) are
//     accepted; other resolv.conf syntax is ignored.  /etc/resolv.conf is
//     read up to 2048 bytes, /etc/hosts up to 16384 bytes and
//     /proc/self/environ up to 16384 bytes (longer files are truncated).
//   * DNS transport is sequential per query: one UDP query at a time, 1 s
//     ppoll wait with 2 attempts per server (up to 2 s per server per query
//     type), and 1 s TCP read timeout for TC fallback.  The TCP fallback's
//     connect() has no timeout (it only runs after a UDP reply from that
//     server, so the server is normally reachable).  A hostname whose A
//     query times out on all servers costs ~2 s and skips AAAA.
//   * UDP responses larger than 4096 bytes are truncated by recvfrom; servers
//     are expected to set TC for large answers (then TCP is used).
//   * H_RESOLV_CONF / H_DNS_PORT are read from /proc/self/environ (Linux);
//     only the first 16 KiB of the environment are scanned.  Environment
//     changes after exec (e.g. setenv inside the process) are not visible.
//   * Resolver stack usage: tcp_connect's workspace is 7168 bytes, plus up
//     to ~16 KiB for /etc/hosts or /proc/self/environ reads (worst case
//     ~24 KiB while a helper runs).  Fine for an 8 MiB main stack and the
//     1 MiB native thread stacks, but not suitable for tiny custom stacks.
//   * Candidate ordering differs from getaddrinfo: "localhost" is IPv4
//     first; /etc/hosts entries keep file order (A and AAAA interleaved);
//     DNS results are all A then all AAAA; DNS answers are not sorted.
//   * Malformed DNS replies are skipped by moving to the next server rather
//     than re-querying the same server.
//   * tcp_read maps maxBytes <= 0 to 4096 and clamps to 1 MiB, matching the
//     C++ runtime.
//   * tcp_read allocates a maxBytes-sized scratch buffer with h_rt_alloc and
//     does not shrink/free it; the returned string is a second allocation.
//   * tcp_listen uses a backlog of 128 (the C++ runtime uses 16); SO_REUSEADDR
//     is set, SO_REUSEPORT is not.
//   * Blocking sockets only; no connect/accept timeouts for ordinary TCP,
//     non-blocking mode, or socket options beyond SO_REUSEADDR (listen) and
//     SO_RCVTIMEO (DNS-over-TCP fallback).
//   * EINTR is retried for recvfrom/sendto; accept/connect/socket/bind/listen/
//     close report EINTR as an error, matching the C++ runtime's behaviour.
//   * A sendto returning 0 mid-write ends the write loop as Ok(Unit), matching
//     the C++ tcp_write loop; it does not report a short write.
//   * tcp_close closes whatever descriptor/integer it is given.
//   * The C++ runtime ignores SIGPIPE globally; this module instead passes
//     MSG_NOSIGNAL on every sendto, so it does not depend on process signal
//     setup.
//   * Error text for resolution failure is "connect: cannot resolve host
//     <host>" (per the native backend contract) rather than the C++ runtime's
//     "resolve: <gai_strerror>" text.
//
// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------
//   tests/tools/rt_net_test.cpp covers: the original 150 checks (listen/
//   accept/read/write/close, IPv4/localhost echo, errors, clamps), IPv6
//   loopback "::1"/"[::1]"/full-form/mapped literals and localhost's ::1
//   fallback, /etc/hosts aliases (IPv4/IPv6/case-insensitive, zero DNS
//   queries), and an in-process mock DNS server (random high UDP/TCP port)
//   selected via H_RESOLV_CONF/H_DNS_PORT: A, AAAA, IPv4/IPv6 nameservers,
//   multi-nameserver fallback, CNAME with compression and multi-hop chains,
//   case-insensitive host with trailing dot, wrong-ID reply, TC -> TCP
//   fallback, CNAME loop, compression-pointer loop/out-of-bounds, truncated
//   record, NXDOMAIN, 1 s timeout retry, no-nameserver and missing-config
//   failures, and malformed IPv6 literals.
void emitNativeTcpRuntime(a64::Asm& a);

// Alias accepted by some integration code; identical behaviour.
inline void emitNativeNetRuntime(a64::Asm& a) { emitNativeTcpRuntime(a); }
