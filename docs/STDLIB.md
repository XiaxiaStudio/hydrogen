# Hydrogen Standard Library (L1, pure H)

This document covers the pure-H standard-library modules under `stdlib/`:

| Module | Contents | Deterministic test fixture |
|---|---|---|
| `stdlib/regex.hydro` | Small byte-oriented regular-expression engine (`Regex`, `Match`) | `tests/run/stdlib_regex.hydro` |
| `stdlib/datetime.hydro` | UTC calendar math and ISO-8601 parsing/formatting (`DateTime`, `CivilDate`) | `tests/run/stdlib_datetime.hydro` |
| `stdlib/log.hydro` | Leveled logger with explicit value handles and pluggable sinks (`LogLevel`, `Logger`) | `tests/run/stdlib_log.hydro` |
| `stdlib/httpc.hydro` | Minimal HTTP/1.1 client over the TCP builtins (`HttpUrl`, `HttpResponse`) | `tests/run/stdlib_httpc.hydro` |

These modules are ordinary H source files: no compiler changes, no runtime hooks, no new
builtins. They compile on the default native backend (ARM64 Linux) and on the x86-64 Linux
backend (`--target=x86_64-linux`); all four fixtures are part of the x86-64 cross-target
corpus audit and match their goldens there. They avoid features that are ARM64-only or
rejected by the x86-64 backend (no `Set<T>`, array patterns, `unsafe`, atomics, FFI, or
threading). `stdlib/httpc.hydro` does depend on the TCP builtins, which are not available on
the x86-64 Windows target yet (Winsock is planned); the other modules are plain H.

## Importing

H imports are whole-file and relative to the importing file; all top-level declarations
join one flat namespace (there are no namespaces or aliases). Import the module you need
with a path that resolves to the file:

```hydrogen
// from a file in the repository root or a project using the stdlib tree
import "stdlib/regex.hydro"
import "stdlib/datetime.hydro"

// from tests/run/*.hydro (the checked-in fixtures use this form)
import "../../stdlib/regex.hydro"
```

Each module prefixes its private helpers (`regex_*`, `datetime_*`, `log_*`, `http_*`) so
public names stay small, but the flat namespace still means a user declaration with the
same name as a public type/function/constant (for example `struct Match` or `fn parse_url`)
conflicts with the imported module. `stdlib/log.hydro` imports `stdlib/datetime.hydro`, so
importing the logger also makes the datetime declarations visible.

## `stdlib/regex.hydro` — regular expressions

```hydrogen
import "../../stdlib/regex.hydro"

fn main() -> Int {
    let re = match Regex::new("(\\w+)@(\\w+)\\.com") {
        Result::Ok(r) => r,
        Result::Err(e) => panic("bad pattern: " + e),
    }
    println("{}", re.is_match("mail me at a@b.com"))
    println("{}", re.replace_all("a@b.com c@d.com", "$2:$1")) // b:a d:c
    0
}
```

### Public API

- `Regex::new(pattern: String) -> Result<Regex, String>` — compile a pattern. Malformed or
  unsupported syntax and patterns over the limits return `Err(message)`; the message names
  the offending construct.
- `Regex::is_match(self, text: String) -> Bool` — true when the pattern matches anywhere.
- `Regex::find(self, text: String) -> Option<Match>` — leftmost match, or `None`.
- `Regex::find_all(self, text: String) -> Array<Match>` — all non-overlapping matches from
  left to right.
- `Regex::replace_all(self, text: String, replacement: String) -> String` — replace every
  non-overlapping match; see replacement syntax below.
- `Regex::group_count(self) -> Int` — number of capture groups (not counting group 0, the
  whole match).
- `struct Match { start: Int, end: Int }` — byte offsets into the searched text; `end` is
  exclusive, so the matched text is `text.slice(start, end)`.

`Regex` is an ordinary value type: copying/assigning it clones the compiled program. Compile
a pattern once and reuse the value rather than recompiling in a loop.

### Supported syntax

| Construct | Meaning |
|---|---|
| `abc` | Literal bytes |
| `.` | Any byte except newline (`\n`) |
| `*`, `+`, `?` | Greedy repetition: zero or more, one or more, zero or one |
| `|` | Alternation (`a|bc`); empty alternatives are allowed (`a|`, `|a`, `()`) |
| `(...)` | Capturing group; groups are numbered by opening parenthesis, left to right |
| `[...]`, `[^...]` | Character class / negated class; ranges `a-z`; `-` is literal at the start or end; `]` is literal as the first class character |
| `^`, `$` | Anchors: start of text, end of text (no multi-line mode; `^` only matches at byte 0, `$` only at the final position) |
| `\d`, `\w`, `\s` | ASCII digit (`0-9`), ASCII word character (`0-9 A-Z a-z _`), whitespace (`HT LF VT FF CR space`) |
| `\D`, `\W`, `\S` | Negated shorthands (outside classes only) |
| `\n \t \r \f \v \0` | Control characters |
| `\. \* \\ \/ \- \] ...` | Escaped literal (any non-alphanumeric byte can be escaped) |

Shorthands work inside classes too (`[\d\s]`). Negated shorthands (`\D`, `\W`, `\S`) are
rejected inside `[...]`; write a negated class (`[^...]`) or use the shorthand outside a
class.

Matching is **byte-oriented**: the engine compares one byte at a time. A multi-byte UTF-8
character is several bytes, so `.` matches one byte and `^.$` does not match `é`
(2 bytes). There is no Unicode character-class support and no case-insensitive mode.

### Match semantics and limits

- **Leftmost-first (Perl-style):** `find` returns the match with the earliest start; at
  that start, the first alternative and greedy quantifiers are preferred. `a|ab` on `ab`
  matches `a`; `a.*b` on `axbxb` matches `axbxb`. `find` is not POSIX leftmost-longest.
  Nullable repeated bodies have a documented caveat (see below).
- Captures follow the successful backtracking path; a repeated group such as `(a|b)+`
  holds the last iteration's capture, and an unmatched branch of `(a)|(b)` leaves its group
  unset (replacement inserts nothing for it).
- `find_all` and `replace_all` scan with one engine pass. After an empty match the scan
  advances by one byte: `a*` on `ba` finds `0..0`, `1..2`, `2..2`.
- `.` never matches `\n`; use `[^x]` or an explicit class to match newlines.
- **No exponential backtracking:** a failed `(instruction, text position)` state is memoized
  and never revisited, so one search explores at most `program_size * (text_length + 1)`
  states. Nested-quantifier patterns such as `(a*)*b`, `(a+)+b` and `(a|aa)*b` terminate
  quickly (the fixture exercises them on 40–80 byte inputs).
- **Nullable repeated bodies:** memoized cycle pruning terminates repetitions whose body
  can match the empty string, but it does not emulate the "stop the loop after a
  zero-width iteration" rule of engines such as PCRE/Python. For patterns with a nullable
  repeated group (for example `(x||y)*`, `(a*)*`, `(|a)*`), the chosen match end and
  captures can therefore differ from those engines; `(x||y)*` on `xy` matches `xy` here
  because the engine backtracks past the empty alternative, while Python matches only
  `x`. Non-nullable loops (`(ab)+`, `(a|b)*`, `a*`, `.*b`, ...) behave like standard
  leftmost-first greedy backtracking. Avoid nullable repeated groups when matching length
  or captures must be engine-portable.
- **Limits** (clear `Err` beyond them): pattern length ≤ 4096 bytes, ≤ 32 capture groups
  (and hence ≤ 32 nesting levels of groups; the depth limit is 32), ≤ 4096 program
  instructions. Compilation is linear in pattern length. Matching uses a visited bitset of
  `program_size * (text_length + 1)` bits per call; `find_all`/`replace_all` reuse the
  bitset and clear only touched states. On the current bump-allocator runtime this storage
  is not reclaimed until process exit, so prefer reusing compiled `Regex` values and
  keeping searched texts modest (a few KiB per call is typical; there is no streaming API).
- **Unsupported syntax** (all rejected by `Regex::new` with a descriptive `Err`): lazy
  quantifiers (`*?`, `+?`, `??`), bounded repetition (`{m,n}`), non-capturing/flag groups
  (`(?:...)`, `(?i)...`), backreferences (`\1`), look-around, named groups, word-boundary
  and other letter escapes (`\b`, `\q`), Unicode property classes, and flags/multi-line
  mode. `\b` is not a word boundary here.

### Replacement syntax

`replace_all` expands `replacement` per match:

- `$0` inserts the whole match; `$1`..`$N` insert group `N` (N may have several digits).
- An unmatched group inserts nothing; `$N` for `N > Regex::group_count()` is copied
  literally as `$N`.
- `$$` inserts a literal `$`; a `$` not followed by a digit or `$` is copied literally.

### Error messages (examples)

`Regex::new` returns errors such as:

- `unclosed group: missing ')'`, `unmatched ')'`, `unclosed character class: missing ']'`
- `invalid character range 'z-a'`, `quantifier '*' has nothing to repeat`,
  `multiple quantifiers on one atom are not supported; wrap the atom in a group`
- `unsupported escape '\q'`, `trailing backslash at end of pattern`,
  `negated shorthand '\D' is not supported inside a character class; use [^...]`
- `group extensions such as '(?:' or '(?i)' are not supported`,
  `lazy quantifiers ('*?') are not supported`,
  `repetition quantifiers '{...}' are not supported; escape '{' to match a literal brace`
- `pattern is too long (limit 4096 bytes)`,
  `too many capture groups (limit 32)`, `pattern is nested too deeply (limit 32)`,
  `pattern is too complex (limit 4096 instructions)`

## `stdlib/datetime.hydro` — UTC calendar math

```hydrogen
import "../../stdlib/datetime.hydro"

fn main() -> Int {
    let dt = from_unix_ms(1700000000123)
    println("{}", format_iso8601(dt))             // 2023-11-14T22:13:20.123Z
    let p = parse_iso8601("2024-02-29T12:34:56.789Z").unwrap()
    println("{} {}", p.weekday, to_unix_ms(p))
    0
}
```

All calculations are proleptic Gregorian in UTC. The civil-day conversions are Howard
Hinnant's `days_from_civil` / `civil_from_days` algorithms; day 0 is 1970-01-01.

### Types

- `struct DateTime { year, month, day, hour, minute, second, ms, weekday }` — all `Int`.
  `ms` is 0..999. `weekday` is `0 = Sunday .. 6 = Saturday` (constants
  `DATETIME_SUNDAY`..`DATETIME_SATURDAY` are provided). Fields are not checked by the
  struct itself; use `parse_iso8601` for validated input or build values with
  `from_unix_ms`/`from_unix_s`.
- `struct CivilDate { year, month, day }` — returned by `civil_from_days`.

### Functions

- `is_leap_year(year: Int) -> Bool` — proleptic Gregorian leap year (year 0 is a leap year;
  1900 is not, 2000 is).
- `days_in_month(year: Int, month: Int) -> Int` — 1..31 for month 1..12; `0` for an invalid
  month.
- `days_from_civil(year: Int, month: Int, day: Int) -> Int` — days since 1970-01-01.
  `month` must be 1..12; `day` is used as-is (day 0 or overflow shifts linearly; the
  formula does not validate the day-of-month).
- `civil_from_days(days: Int) -> CivilDate` — inverse of `days_from_civil`.
- `weekday_from_days(days: Int) -> Int` — 0 = Sunday .. 6 = Saturday (1970-01-01 = 4,
  Thursday).
- `from_unix_ms(ms: Int) -> DateTime` — UTC date/time for Unix milliseconds; negative values
  (before 1970) use floor division.
- `from_unix_s(sec: Int) -> DateTime` — equivalent to `from_unix_ms(sec * 1000)`.
- `to_unix_ms(dt: DateTime) -> Int` — Unix milliseconds for a `DateTime`; `weekday` is
  ignored. Fields are assumed valid.
- `to_unix_s(dt: DateTime) -> Int` — Unix seconds, rounded toward negative infinity
  (conventional `time_t` mapping: `1969-12-31T23:59:59.500Z` is `-1`).
- `parse_iso8601(s: String) -> Result<DateTime, String>` — parse UTC ISO-8601.
- `format_iso8601(dt: DateTime) -> String` — format UTC ISO-8601.
- `now_utc() -> DateTime` — current UTC time from the runtime clock (`now_ms`).

### ISO-8601 subset

Accepted input: `YYYY-MM-DD[THH:MM:SS[.fff]][Z]`

- The date is mandatory (`YYYY-MM-DD`); time and trailing `Z` are optional. `Z` is also
  accepted after a date-only value.
- Fractional seconds accept 1–3 digits and are right-padded to milliseconds: `.5` = 500 ms,
  `.05` = 50 ms, `.005` = 5 ms. Four or more fractional digits are rejected.
- Only uppercase `T` and `Z` are accepted. Timezone offsets (`+01:00`), lowercase `t`/`z`,
  week/ordinal dates, negative or extended years, leap seconds (`:60`) and lowercase
  fraction notation are rejected with a descriptive `Err`.
- Validation covers month 1..12, day 1..days_in_month, hour 0..23, minute 0..59, second
  0..59, and 4-digit years 0000..9999. `0000-01-01T00:00:00Z` is accepted (proleptic
  Gregorian).
- `format_iso8601` always emits `YYYY-MM-DDTHH:MM:SS`, appends `.mmm` only when `ms != 0`,
  and ends with `Z`. Years outside 0..9999 get a leading `-` and at least four digits;
  `parse_iso8601` does not accept such extended years. Formatting a value built by hand
  with `ms` outside 0..999 is not validated.
- Parse/format round-trip for all canonical values.

### Limits

- UTC only: no local timezone, no timezone offsets, no DST rules, no leap seconds, no
  calendar systems other than proleptic Gregorian.
- Arithmetic is on 64-bit signed `Int`; `from_unix_ms`/`to_unix_ms` cover roughly ±292
  million years in principle, but formatting is intended for 4-digit years and extreme
  values can overflow intermediate millisecond arithmetic (no checked overflow).
- `now_utc()` is the only function that reads the clock; everything else is pure and
  deterministic.

## `stdlib/log.hydro` — leveled logging

```hydrogen
import "../../stdlib/log.hydro"

fn main() -> Int {
    let log = Logger::new(LogLevel::Info)       // stdout, no timestamps
    log.log_debug("hidden")
    log.log_info("server started")             // [INFO] server started

    let stderr_log = Logger::stderr(LogLevel::Warn)
    stderr_log.log_error("disk full")          // writes to stderr

    let captured = Logger::with_sink(LogLevel::Debug, |line: String| {
        println("custom: {}", line)
    })
    captured.log_debug("to my sink")
    0
}
```

### Types and API

- `enum LogLevel { Debug, Info, Warn, Error }` — ordering `Debug < Info < Warn < Error`;
  `LogLevel::name(self) -> String` gives `"debug"`/`"info"`/`"warn"`/`"error"`;
  `LogLevel::tag(self) -> String` gives the uppercase tag used in lines.
- `struct Logger { min_level: LogLevel, sink: fn(String) -> Unit, timestamps: Bool,
  clock_ms: fn() -> Int }` — an explicit, copyable logger value. There is **no global
  logger and no global mutable state**; pass `Logger` values to the code that logs.
- `Logger::new(min_level: LogLevel) -> Logger` — stdout sink, no timestamps.
- `Logger::stderr(min_level: LogLevel) -> Logger` — stderr sink, no timestamps.
- `Logger::with_sink(min_level: LogLevel, sink: fn(String) -> Unit) -> Logger` — custom
  sink function value or closure, no timestamps. `sink` receives the fully formatted line
  without a trailing newline.
- `Logger::with_timestamps(self) -> Logger` — copy with UTC timestamps enabled using the
  runtime clock (`now_ms`).
- `Logger::with_clock(self, clock: fn() -> Int) -> Logger` — copy with UTC timestamps
  enabled using `clock`, a function returning Unix milliseconds. Use this for deterministic
  output in tests.
- `Logger::enabled(self, level: LogLevel) -> Bool` — whether a record at `level` passes
  the minimum-level threshold.
- `Logger::log(self, level: LogLevel, message: String)` — generic leveled log method.
- `Logger::log_debug(self, message: String)`, `log_info`, `log_warn`, `log_error` — level
  convenience methods.

### Behaviour

- A record is emitted when `level >= min_level` (minimum level is inclusive).
- Line format: `[TAG] message`; with timestamps enabled, `format_iso8601(from_unix_ms(clock()))`
  and a space are prepended, e.g. `2023-11-14T22:13:20.123Z [INFO] message`.
- The stdout/stderr sinks print the line with `println`/`eprintln` (one trailing newline).
  Custom sinks are called synchronously with the line and decide their own newline/format.
- Sinks are ordinary function values (`fn(String) -> Unit`), so top-level functions and
  capturing closures both work. Captures are by value and read-only, as everywhere in H.
- The default clock function is `log_clock_now()`, which calls `now_ms()`. `with_clock`
  makes timestamps deterministic without changing the sink or minimum level.

### Limits

- No file-rotation sink, async/background logging, rate limiting, structured fields, log
  filters beyond minimum level, or global registration; supply a closure sink if you need
  file/collector output.
- No placeholder formatting: `message` is a plain String; use `str`/`format`-style
  concatenation before calling.
- A `Logger` value is copied by value (including its function-value fields); changing a
  copy does not affect the original. There is no mutable shared level; create a new logger
  value for a new configuration.
- `Logger::stderr` writes to process stderr via `eprintln`; the deterministic fixture keeps
  stderr empty and only checks the threshold of a stderr logger (it does not invoke the
  stderr sink, because `tests/run` fixtures must not emit unexpected stderr). The stderr
  sink itself is a one-line wrapper around `eprintln`.

## `stdlib/httpc.hydro` — minimal HTTP/1.1 client

```hydrogen
import "../../stdlib/httpc.hydro"

fn main() -> Int {
    // Deterministic helpers (no network):
    let url = parse_url("http://example.com:8080/a?q=1").unwrap()
    println("{} {} {}", url.host, url.port, url.path)

    var headers: Map<String, String> = Map {}
    headers.insert("Accept", "text/plain")
    let req = build_request("GET", "http://example.com/a", headers, "").unwrap()
    // "GET /a HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\nAccept: text/plain\r\n\r\n"

    let resp = parse_response("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello").unwrap()
    println("{} {}", resp.status, resp.body) // 200 hello

    // Network path (blocking, plain TCP only):
    // let r = http_get("http://example.com/").unwrap()
    // println("{}", r.body)
    0
}
```

### Public API

- `parse_url(url: String) -> Result<HttpUrl, String>` — parse `http://host[:port]/path`
  (IPv6 literals must be bracketed, e.g. `http://[::1]:8080/`). A missing path becomes
  `/`; a `?query` without a slash becomes `/?query`; any `#fragment` is dropped. Default
  port is 80. `https://` is rejected with a clear "no TLS" error; userinfo (`user@host`),
  whitespace/control bytes, empty hosts, and ports outside 1..65535 are rejected.
- `build_request(method: String, url: String, headers: Map<String, String>, body: String)
  -> Result<String, String>` — build a complete HTTP/1.1 request byte string. Methods are
  `GET`, `HEAD`, `POST` only; `GET`/`HEAD` must not have a body (`POST` may have any body
  including empty). Headers are validated as RFC 7230 token names with values that may not
  contain CR, LF or NUL. Caller-supplied `Host`, `Content-Length` and `Connection` headers
  are validated but ignored (the client computes them). Header order is fixed: request
  line, `Host`, `Content-Length` (POST only, computed from `body.len()`), `Connection:
  close`, then caller headers sorted by raw name (byte order), blank line, body (POST).
- `parse_response(raw: String) -> Result<HttpResponse, String>` — parse a complete raw
  response as if for a non-HEAD request.
- `parse_response_for(method: String, raw: String) -> Result<HttpResponse, String>` — same,
  but a `HEAD` method makes the body empty regardless of `Content-Length`/chunked framing.
- `http_request(method: String, url: String, headers: Map<String, String>, body: String)
  -> Result<HttpResponse, String>` — connect with `tcp_connect`, write the built request,
  read until EOF, close, and parse the response with `parse_response_for`.
- `http_get(url: String) -> Result<HttpResponse, String>`
- `http_get_with_headers(url: String, headers: Map<String, String>) -> Result<HttpResponse, String>`
- `http_head(url: String) -> Result<HttpResponse, String>`
- `http_post(url: String, body: String, content_type: String) -> Result<HttpResponse, String>`
  — sends `Content-Type` when `content_type` is non-empty.
- `struct HttpUrl { host: String, port: Int, path: String }` — `host` has no IPv6 brackets.
- `struct HttpResponse { status: Int, reason: String, headers: Map<String, String>,
  body: String }` — `headers` keys are lower-cased; duplicate response headers are joined
  with `", "`. Methods: `header(self, name: String) -> Option<String>` (case-insensitive
  lookup, trims/matches the stored lower-case key) and `is_success(self) -> Bool`
  (200..299).

### Response parsing

- Accepts HTTP/1.0 and HTTP/1.1 status lines (`HTTP/1.x NNN reason`; reason may be empty);
  status must be three digits in 100..599. Only the first two space-separated fields are
  significant; the rest of the line (minus the separating space) is the reason phrase.
- Header lines end with CRLF or LF; a trailing CR is stripped. Header names must be RFC
  7230 tokens. Values are OWS-trimmed (space/tab). Duplicate names are combined with
  `", "` in arrival order. A line without `:` or with an invalid name is an error.
- The header block ends at the first `\r\n\r\n` (or `\n\n` for LF-only responses). A
  response without a header terminator is an error.
- Body framing, in priority order:
  1. `Transfer-Encoding`: tokens are comma-separated and trimmed; `chunked` enables chunked
     decoding, `identity` is accepted, any other token is an error. When `chunked` is
     present it takes precedence over `Content-Length`.
  2. `Content-Length`: must be a non-negative decimal integer; a body shorter than the
     declared length is an error ("truncated HTTP response body..."), extra bytes beyond
     the declared length are ignored.
  3. Otherwise the rest of the input is the body (body-until-EOF).
- Chunked decoding supports hexadecimal sizes, optional chunk extensions after `;`, CRLF or
  LF line endings, and ignores trailers after the terminating 0-size chunk. Malformed or
  truncated chunked bodies return descriptive errors.
- For HEAD responses (`parse_response_for("HEAD", raw)` / `http_head`), the body is not
  read or validated and `response.body` is `""`. Calling plain `parse_response` on a HEAD
  response that declares `Content-Length: N` will report truncation if N bytes are absent.

### Network behaviour and limits

- Plain `http://` over TCP only. **No TLS** (`https://` is rejected before any I/O), no
  proxies, no HTTP authentication helpers, no cookies, no redirect following (3xx are
  returned as parsed responses), no compression decoding (gzip/deflate bodies arrive as
  raw bytes), and no `Expect: 100-continue` handling (an interim 100 response would be
  parsed as the result).
- **No timeouts** (the runtime TCP API has none): `http_request`/`http_get`/`http_head`/
  `http_post` can block indefinitely on connect/read. Requests send `Connection: close`
  and the client reads until EOF, so a server that ignores `Connection: close` can make
  the call hang. One request per connection; no keep-alive, pipelining, or streaming.
- Methods are limited to GET/HEAD/POST (`http_request` rejects others before touching the
  network). Request bodies cannot be chunked; Content-Length is computed.
- Responses are buffered entirely in memory. There is no maximum response size other than
  available memory and no incremental/streaming API.
- Errors from the network layer are returned as `Err` strings prefixed with `connect
  failed: `, `write failed: ` or `read failed: `, wrapping the runtime's errno/DNS message;
  URL/request-build/response-parse errors are returned directly. `tcp_close` is called on
  all paths after a successful connect.
- DNS resolution and IPv4/IPv6 connectivity are whatever `tcp_connect` provides on the
  target (the x86-64 Linux backend has TCP/DNS/IPv6 client support).
- On the x86-64 Windows target the TCP builtins (Winsock) are not implemented yet, so
  `stdlib/httpc.hydro` is not usable there even though `parse_url`/`build_request`/
  `parse_response` are pure H.

## Tests

The four fixtures are deterministic and offline:

- `tests/run/stdlib_regex.hydro` — literals, `.`, quantifiers and greediness, alternation and
  backtracking, groups and nested groups, replacement (`$0`, `$N`, `$$`, unmatched and
  out-of-range groups, multi-digit groups), classes and negated classes, shorthand and
  escaped literals, anchors, empty-match scanning, UTF-8 byte semantics, pathological
  nested quantifiers, and all compile-error diagnostics/limits.
- `tests/run/stdlib_datetime.hydro` — epoch and pre-epoch conversions, millisecond
  round-trips, known dates (2000-02-29, 2038-01-19, 2099, 9999, 1900), civil-day
  conversions, weekdays, leap years and month lengths, date-only and fractional parsing,
  canonical round-trips, and every rejected-input error message.
- `tests/run/stdlib_log.hydro` — level thresholds, all four `log_*` methods, generic `log`,
  stdout and custom function/closure sinks, injected fixed clocks (epoch and millisecond
  timestamps), timestamp + sink + threshold composition, level name/tag helpers, and
  stderr-logger threshold construction without emitting stderr.
- `tests/run/stdlib_httpc.hydro` — URL parsing and errors, request building (GET/HEAD/POST,
  header ordering, reserved-header override, IPv6 host header, CRLF-injection rejection,
  method/body validation), response parsing (CRLF/LF, Content-Length truncation/extra,
  chunked decoding incl. extensions/trailers/LF/errors, duplicate headers, HEAD handling,
  status/version/header errors), and early network-entry-point errors (`https://`, bad
  methods, userinfo) that do not touch the network.

No fixture opens a socket: `httpc` is tested through the deterministic request/response
helpers, and `Logger::stderr`'s sink is not invoked in the run fixture (stderr is expected
to be empty there). The HTTP client's TCP path is ordinary H around the runtime TCP
builtins and is exercised by the same code paths as the helpers plus `http_request`'s
connect/write/read loop.

## Known limitations summary

- All modules are flat-namespace: no module aliases, no privacy, internal helpers stay in
  the global namespace with prefixes.
- H has no exceptions; all recoverable failures use `Result<..., String>` (log sink errors
  and formatting errors are not represented; panics are ordinary H panics).
- The regex engine is intentionally small: no backreferences, lazy quantifiers, bounded
  repetitions, look-around, flags, Unicode classes, or streaming. It is byte-oriented and
  leftmost-first. Nullable repeated groups terminate but can choose different match lengths
  and captures than PCRE/Python (see the regex section). Matching allocates a per-call
  visited bitset (not reclaimed by the current bump-allocator runtime).
- Datetime is UTC/proleptic Gregorian only, with a strict ISO-8601 subset and no timezone
  conversion; no leap seconds.
- Logging has no global registration, async delivery, structured fields, or built-in file
  sink.
- HTTP client is plain HTTP/1.1 only, blocking, without TLS, timeouts, redirects, proxies,
  cookies, authentication helpers, compression decoding, or streaming; GET/HEAD/POST only.
