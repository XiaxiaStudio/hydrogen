// Hydrogen pure-H minimal HTTP/1.1 client (stdlib).
//
// Built on the runtime TCP builtins (`tcp_connect` / `tcp_write` / `tcp_read`
// / `tcp_close`).  Only plain `http://host[:port]/path` URLs are accepted.
//
//   let resp = http_get("http://example.com/")?
//   println("{} {}", resp.status, resp.body)
//
// Deterministic, offline pieces (safe to unit test without a network):
//   parse_url(url) -> Result<HttpUrl, String>
//   build_request(method, url, headers, body) -> Result<String, String>
//   parse_response(raw) -> Result<HttpResponse, String>
//   parse_response_for(method, raw) -> Result<HttpResponse, String>
//
// Network entry points:
//   http_request(method, url, headers, body) -> Result<HttpResponse, String>
//   http_get(url), http_head(url), http_post(url, body, content_type),
//   http_get_with_headers(url, headers)
//
// Limits (deliberate, documented in docs/STDLIB.md):
//   * no TLS (https:// is rejected with a clear error), no proxies, no auth
//   * no timeouts (the runtime TCP API has none) and no redirect following
//   * methods limited to GET / HEAD / POST
//   * requests send "Connection: close" and the client reads until EOF, so a
//     server that ignores that header can make the call block
//   * HTTP/1.0 and HTTP/1.1 only; chunked transfer decoding is supported,
//     other Transfer-Encodings and content encodings are rejected/not decoded
//   * request/response headers are byte strings; header names are validated
//     as RFC 7230 tokens and header values may not contain CR/LF/NUL
//   * response header names are stored lower-cased; duplicates are joined
//     with ", "; `HttpResponse.header(name)` does case-insensitive lookup

const HTTP_DEFAULT_PORT: Int = 80
const HTTP_MAX_INT: Int = 9223372036854775807

// Parsed http:// URL.  `host` has no brackets (IPv6 literals are stored as
// "::1"); `path` is the request target (always starts with "/" and keeps the
// query string; any "#fragment" is dropped).
struct HttpUrl {
    host: String,
    port: Int,
    path: String,
}

// Parsed HTTP response.  `reason` is the status-line reason phrase (possibly
// empty); `headers` keys are lower-cased; `body` is the decoded message body.
struct HttpResponse {
    status: Int,
    reason: String,
    headers: Map<String, String>,
    body: String,
}

impl HttpResponse {
    // Case-insensitive header lookup; returns the first/combined value.
    fn header(self, name: String) -> Option<String> {
        self.headers.get(name.to_lower())
    }

    // True for 2xx status codes.
    fn is_success(self) -> Bool {
        self.status >= 200 && self.status < 300
    }
}

fn http_is_digit(c: String) -> Bool {
    c >= "0" && c <= "9"
}

fn http_digit_value(c: String) -> Int {
    match c.parse_int() {
        Option::Some(v) => v,
        Option::None => 0,
    }
}

fn http_hex_value(c: String) -> Int {
    if c >= "0" && c <= "9" {
        return http_digit_value(c)
    }
    if c >= "a" && c <= "f" {
        return 10 + http_digit_value(c) - http_digit_value("a")
    }
    if c >= "A" && c <= "F" {
        return 10 + http_digit_value(c) - http_digit_value("A")
    }
        -1
}

// Index of `needle` in `s` at or after `from`; -1 when absent.
fn http_index_of_from(s: String, needle: String, from: Int) -> Int {
    let n = needle.len()
    if n == 0 {
        return from
    }
    if from < 0 {
        return -1
    }
    var i = from
    while i + n <= s.len() {
        var j = 0
        var ok = true
        while j < n {
            if s[i + j] != needle[j] {
                ok = false
                break
            }
            j += 1
        }
        if ok {
            return i
        }
        i += 1
    }
        -1
}

fn http_index_of(s: String, needle: String) -> Int {
    http_index_of_from(s, needle, 0)
}

// Trim HTTP optional whitespace (space and horizontal tab) at both ends.
fn http_trim_ows(s: String) -> String {
    var a = 0
    var b = s.len()
    while a < b && (s[a] == " " || s[a] == "\t") {
        a += 1
    }
    while b > a && (s[b - 1] == " " || s[b - 1] == "\t") {
        b -= 1
    }
    s.slice(a, b)
}

// RFC 7230 token characters (valid header names).
fn http_is_token_char(c: String) -> Bool {
    if (c >= "a" && c <= "z") || (c >= "A" && c <= "Z") || (c >= "0" && c <= "9") {
        return true
    }
    c == "!" || c == "#" || c == "$" || c == "%" || c == "&" || c == "'" || c == "*" ||
        c == "+" || c == "-" || c == "." || c == "^" || c == "_" || c == "`" || c == "|" ||
        c == "~"
}

fn http_valid_header_name(name: String) -> Bool {
    if name.len() == 0 {
        return false
    }
    for i in 0..name.len() {
        if !http_is_token_char(name[i]) {
            return false
        }
    }
    true
}

// Header values may not contain CR, LF or NUL (request-splitting protection).
fn http_valid_header_value(value: String) -> Bool {
    for i in 0..value.len() {
        let c = value[i]
        if c == "\r" || c == "\n" || c == "\0" {
            return false
        }
    }
    true
}

fn http_parse_port(s: String) -> Result<Int, String> {
    if s.len() == 0 {
        return Result::Err("invalid port: empty port after ':'")
    }
    var v = 0
    for i in 0..s.len() {
        let c = s[i]
        if !http_is_digit(c) {
            return Result::Err("invalid port '" + s + "': expected digits")
        }
        v = v * 10 + http_digit_value(c)
        if v > 65535 {
            return Result::Err("invalid port '" + s + "': must be 1..65535")
        }
    }
    if v < 1 {
        return Result::Err("invalid port '" + s + "': must be 1..65535")
    }
    Result::Ok(v)
}

// Parse `http://host[:port]/path[?query][#fragment]` (no TLS).  IPv6 literal
// hosts must be bracketed: `http://[::1]:8080/`.  Blank/control characters
// anywhere in the URL and `user@host` userinfo are rejected.
fn parse_url(url: String) -> Result<HttpUrl, String> {
    if url.len() == 0 {
        return Result::Err("empty URL: expected http://host[:port]/path")
    }
    for i in 0..url.len() {
        if url[i] <= " " {
            return Result::Err("invalid URL: contains whitespace or control characters")
        }
    }
    if !url.starts_with("http://") {
        if url.starts_with("https://") {
            return Result::Err(
                "https URLs are not supported: this client has no TLS (use http://)"
            )
        }
        return Result::Err("unsupported URL '" + url + "': expected http://host[:port]/path")
    }
    var rest = url.slice(7, url.len())
    let hash = http_index_of(rest, "#")
    if hash >= 0 {
        rest = rest.slice(0, hash)
    }
    // Authority ends at the first '/' or '?'.
    let slash = http_index_of(rest, "/")
    let question = http_index_of(rest, "?")
    var cut = -1
    if slash >= 0 {
        cut = slash
    }
    if question >= 0 && (cut < 0 || question < cut) {
        cut = question
    }
    let authority = if cut >= 0 { rest.slice(0, cut) } else { rest }
    let path = if cut < 0 {
        "/"
    } else if rest[cut] == "?" {
        "/" + rest.slice(cut, rest.len())
    } else {
        rest.slice(cut, rest.len())
    }
    if authority.len() == 0 {
        return Result::Err("invalid URL: missing host")
    }
    if authority.contains("@") {
        return Result::Err("invalid URL: userinfo ('user@host') is not supported")
    }
    var host = ""
    var port = HTTP_DEFAULT_PORT
    if authority.starts_with("[") {
        let close = http_index_of(authority, "]")
        if close < 0 {
            return Result::Err("invalid URL: missing ']' in IPv6 host")
        }
        host = authority.slice(1, close)
        if host.len() == 0 {
            return Result::Err("invalid URL: missing host")
        }
        let after = authority.slice(close + 1, authority.len())
        if after.len() > 0 {
            if !after.starts_with(":") {
                return Result::Err("invalid URL: unexpected characters after IPv6 host")
            }
            port = http_parse_port(after.slice(1, after.len()))?
        }
    } else {
        let colon = http_index_of(authority, ":")
        if colon >= 0 {
            if http_index_of(authority.slice(colon + 1, authority.len()), ":") >= 0 {
                return Result::Err(
                    "invalid URL: IPv6 hosts must be bracketed (e.g. http://[::1]:8080/)"
                )
            }
            host = authority.slice(0, colon)
            port = http_parse_port(authority.slice(colon + 1, authority.len()))?
        } else {
            host = authority
        }
        if host.len() == 0 {
            return Result::Err("invalid URL: missing host")
        }
        if host.contains("[") || host.contains("]") {
            return Result::Err("invalid URL: malformed host")
        }
    }
    Result::Ok(HttpUrl { host: host, port: port, path: path })
}

fn http_host_header(u: HttpUrl) -> String {
    var h = u.host
    if h.contains(":") {
        h = "[" + h + "]"
    }
    if u.port != HTTP_DEFAULT_PORT {
        h = h + ":" + str(u.port)
    }
    h
}

// Build a complete HTTP/1.1 request as a byte string.  Supported methods are
// GET, HEAD and POST; GET/HEAD must not carry a body.  Header order is fixed:
// request line, Host, Content-Length (POST only), Connection: close, then the
// caller's headers sorted by raw name (Host/Content-Length/Connection supplied
// by the caller are validated but ignored).  POST bodies are sent verbatim.
fn build_request(
    method: String,
    url: String,
    headers: Map<String, String>,
    body: String,
) -> Result<String, String> {
    let u = parse_url(url)?
    if method != "GET" && method != "HEAD" && method != "POST" {
        return Result::Err(
            "unsupported HTTP method '" + method + "': supported methods are GET, HEAD, POST"
        )
    }
    if method != "POST" && body.len() > 0 {
        return Result::Err(method + " request must not have a body")
    }
    var keys = headers.keys()
    keys.sort()
    var header_lines: Array<String> = []
    for k in keys {
        if !http_valid_header_name(k) {
            return Result::Err("invalid header name '" + k + "': expected an RFC 7230 token")
        }
        let v = headers[k]
        if !http_valid_header_value(v) {
            return Result::Err(
                "invalid header value for '" + k + "': CR, LF and NUL are not allowed"
            )
        }
        let lk = k.to_lower()
        if lk == "host" || lk == "content-length" || lk == "connection" {
            continue
        }
        header_lines.push(k + ": " + v)
    }
    var out = method + " " + u.path + " HTTP/1.1\r\n"
    out += "Host: " + http_host_header(u) + "\r\n"
    if method == "POST" {
        out += "Content-Length: " + str(body.len()) + "\r\n"
    }
    out += "Connection: close\r\n"
    for line in header_lines {
        out += line + "\r\n"
    }
    out += "\r\n"
    if method == "POST" {
        out += body
    }
    Result::Ok(out)
}

// Split a header block into lines, accepting CRLF or LF endings and stripping
// a trailing CR from each line.
fn http_split_head_lines(block: String) -> Array<String> {
    var lines: Array<String> = []
    var start = 0
    var i = 0
    while i < block.len() {
        if block[i] == "\n" {
            var line = block.slice(start, i)
            if line.len() > 0 && line[line.len() - 1] == "\r" {
                line = line.slice(0, line.len() - 1)
            }
            lines.push(line)
            start = i + 1
        }
        i += 1
    }
    var tail = block.slice(start, block.len())
    if tail.len() > 0 && tail[tail.len() - 1] == "\r" {
        tail = tail.slice(0, tail.len() - 1)
    }
    lines.push(tail)
    lines
}

fn http_join_parts(parts: Array<String>, lo: Int, hi: Int) -> String {
    let n = hi - lo
    if n <= 0 {
        return ""
    }
    if n == 1 {
        return parts[lo]
    }
    let mid = lo + n / 2
    http_join_parts(parts, lo, mid) + http_join_parts(parts, mid, hi)
}

// Decode an HTTP chunked body (CRLF or LF line endings).  Chunk extensions
// after ';' are ignored, and anything after the terminating 0-size chunk
// (trailers) is ignored.  Errors describe the malformed/truncated input.
fn http_decode_chunked(body: String) -> Result<String, String> {
    var parts: Array<String> = []
    let n = body.len()
    var pos = 0
    loop {
        if pos >= n {
            return Result::Err("malformed chunked body: missing chunk size line")
        }
        var line_end = http_index_of_from(body, "\r\n", pos)
        var eol_len = 2
        if line_end < 0 {
            line_end = http_index_of_from(body, "\n", pos)
            eol_len = 1
        }
        if line_end < 0 {
            return Result::Err("malformed chunked body: missing line ending after chunk size")
        }
        var line = body.slice(pos, line_end)
        if line.len() > 0 && line[line.len() - 1] == "\r" {
            line = line.slice(0, line.len() - 1)
        }
        let semi = http_index_of(line, ";")
        if semi >= 0 {
            line = line.slice(0, semi)
        }
        line = line.trim()
        if line.len() == 0 {
            return Result::Err("malformed chunked body: empty chunk size")
        }
        var size = 0
        for i in 0..line.len() {
            let d = http_hex_value(line[i])
            if d < 0 {
                return Result::Err("malformed chunked body: invalid chunk size '" + line + "'")
            }
            if size >(HTTP_MAX_INT - d) / 16 {
                return Result::Err(
                    "malformed chunked body: chunk size '" + line + "' is too large"
                )
            }
            size = size * 16 + d
        }
        pos = line_end + eol_len
        if size == 0 {
            return Result::Ok(http_join_parts(parts, 0, parts.len()))
        }
        if size > n - pos {
            return Result::Err(
                "truncated chunked body: chunk of " + str(size) + " bytes at offset " + str(pos) +
                " exceeds remaining data"
            )
        }
        parts.push(body.slice(pos, pos + size))
        pos += size
        if pos < n && body[pos] == "\r" {
            if pos + 1 >= n || body[pos + 1] != "\n" {
                return Result::Err("malformed chunked body: missing CRLF after chunk data")
            }
            pos += 2
        } else if pos < n && body[pos] == "\n" {
            pos += 1
        } else {
            return Result::Err("malformed chunked body: missing line ending after chunk data")
        }
    }
    Result::Err("unreachable")
}

fn http_parse_size(s: String, what: String) -> Result<Int, String> {
    if s.len() == 0 {
        return Result::Err("invalid " + what + ": empty value")
    }
    var v = 0
    for i in 0..s.len() {
        let c = s[i]
        if !http_is_digit(c) {
            return Result::Err(
                "invalid " + what + " '" + s + "': expected a non-negative decimal integer"
            )
        }
        let d = http_digit_value(c)
        if v >(HTTP_MAX_INT - d) / 10 {
            return Result::Err("invalid " + what + " '" + s + "': value is too large")
        }
        v = v * 10 + d
    }
    Result::Ok(v)
}

fn http_parse_response_impl(raw: String, is_head: Bool) -> Result<HttpResponse, String> {
    var head_end = http_index_of(raw, "\r\n\r\n")
    var sep_len = 4
    if head_end < 0 {
        head_end = http_index_of(raw, "\n\n")
        sep_len = 2
    }
    if head_end < 0 {
        return Result::Err("malformed HTTP response: missing header terminator")
    }
    let head_block = raw.slice(0, head_end)
    let body_raw = raw.slice(head_end + sep_len, raw.len())
    let lines = http_split_head_lines(head_block)
    if lines.len() == 0 || lines[0].len() == 0 {
        return Result::Err("malformed HTTP response: missing status line")
    }
    let status_line = lines[0]
    let sp1 = http_index_of(status_line, " ")
    if sp1 <= 0 {
        return Result::Err("malformed HTTP response: invalid status line '" + status_line + "'")
    }
    let version = status_line.slice(0, sp1)
    if version != "HTTP/1.1" && version != "HTTP/1.0" {
        return Result::Err(
            "unsupported HTTP version '" + version + "': only HTTP/1.0 and HTTP/1.1 are supported"
        )
    }
    let rest = status_line.slice(sp1 + 1, status_line.len())
    let sp2 = http_index_of(rest, " ")
    let status_str = if sp2 >= 0 { rest.slice(0, sp2) } else { rest }
    let reason = if sp2 >= 0 { rest.slice(sp2 + 1, rest.len()) } else { "" }
    if status_str.len() != 3 {
        return Result::Err("malformed HTTP response: invalid status code '" + status_str + "'")
    }
    var status = 0
    for i in 0..3 {
        let c = status_str[i]
        if !http_is_digit(c) {
            return Result::Err("malformed HTTP response: invalid status code '" + status_str + "'")
        }
        status = status * 10 + http_digit_value(c)
    }
    if status < 100 || status > 599 {
        return Result::Err(
            "malformed HTTP response: status code " + str(status) + " out of range 100..599"
        )
    }
    var headers: Map<String, String> = Map {}
    var i = 1
    while i < lines.len() {
        let line = lines[i]
        i += 1
        if line.len() == 0 {
            continue
        }
        let colon = http_index_of(line, ":")
        if colon <= 0 {
            return Result::Err("malformed HTTP response: invalid header line '" + line + "'")
        }
        let name = line.slice(0, colon)
        if !http_valid_header_name(name) {
            return Result::Err("malformed HTTP response: invalid header name '" + name + "'")
        }
        let value = http_trim_ows(line.slice(colon + 1, line.len()))
        let lname = name.to_lower()
        if headers.contains_key(lname) {
            headers[lname] = headers[lname] + ", " + value
        } else {
            headers.insert(lname, value)
        }
    }
    if is_head {
        return Result::Ok(HttpResponse {
                status: status,
                reason: reason,
                headers: headers,
                body: "",
            })
    }
    var body = ""
    var chunked = false
    var other_encoding = ""
    if headers.contains_key("transfer-encoding") {
        let te = headers["transfer-encoding"].to_lower()
        for token in te.split(",") {
            let t = token.trim()
            if t == "chunked" {
                chunked = true
            } else if t != "identity" && t != "" {
                other_encoding = t
            }
        }
    }
    if other_encoding != "" {
        return Result::Err(
            "unsupported Transfer-Encoding '" + other_encoding + "': only chunked/identity are supported"
        )
    }
    if chunked {
        let decoded = http_decode_chunked(body_raw)?
        body = decoded
    } else if headers.contains_key("content-length") {
        let cl_str = headers["content-length"].trim()
        let cl = http_parse_size(cl_str, "Content-Length")?
        if body_raw.len() < cl {
            return Result::Err(
                "truncated HTTP response body: Content-Length is " + str(cl) + " but only " +
                str(body_raw.len()) + " bytes were received"
            )
        }
        body = body_raw.slice(0, cl)
    } else {
        body = body_raw
    }
    Result::Ok(HttpResponse {
            status: status,
            reason: reason,
            headers: headers,
            body: body,
        })
}

// Parse a raw HTTP response (CRLF or LF header endings, Content-Length,
// chunked transfer decoding, or body-until-EOF when no framing header is
// present).  Does not know the request method; for HEAD responses use
// parse_response_for("HEAD", raw) so the body is treated as absent.
fn parse_response(raw: String) -> Result<HttpResponse, String> {
    http_parse_response_impl(raw, false)
}

// Like parse_response, but for a request made with `method` (only "HEAD" is
// special: the response has no body regardless of Content-Length).
fn parse_response_for(method: String, raw: String) -> Result<HttpResponse, String> {
    http_parse_response_impl(raw, method == "HEAD")
}

// Perform an HTTP/1.1 request over TCP.  Reads the full response until EOF
// (requests always send "Connection: close").  Supports GET, HEAD and POST.
fn http_request(
    method: String,
    url: String,
    headers: Map<String, String>,
    body: String,
) -> Result<HttpResponse, String> {
    let u = parse_url(url)?
    let req = build_request(method, url, headers, body)?
    let fd = match tcp_connect(u.host, u.port) {
        Result::Ok(v) => v,
        Result::Err(e) => {
            return Result::Err("connect failed: " + e)
        }
    }
    match tcp_write(fd, req) {
        Result::Ok(_) => {}
        Result::Err(e) => {
            tcp_close(fd)
            return Result::Err("write failed: " + e)
        }
    }
    var raw = ""
    var read_error = ""
    loop {
        match tcp_read(fd, 8192) {
            Result::Ok(chunk) => {
                if chunk.len() == 0 {
                    break
                }
                raw += chunk
            }
            Result::Err(e) => {
                read_error = e
                break
            }
        }
    }
    tcp_close(fd)
    if read_error != "" {
        return Result::Err("read failed: " + read_error)
    }
    parse_response_for(method, raw)
}

// GET `url`; returns the parsed response (status, headers, decoded body).
fn http_get(url: String) -> Result<HttpResponse, String> {
    let headers: Map<String, String> = Map {}
    http_request("GET", url, headers, "")
}

// GET `url` with caller-supplied request headers.
fn http_get_with_headers(
    url: String,
    headers: Map<String, String>,
) -> Result<HttpResponse, String> {
    http_request("GET", url, headers, "")
}

// HEAD `url` (response body is empty; headers are still parsed).
fn http_head(url: String) -> Result<HttpResponse, String> {
    let headers: Map<String, String> = Map {}
    http_request("HEAD", url, headers, "")
}

// POST `body` to `url`.  A non-empty `content_type` is sent as Content-Type.
fn http_post(
    url: String,
    body: String,
    content_type: String,
) -> Result<HttpResponse, String> {
    var headers: Map<String, String> = Map {}
    if content_type != "" {
        headers.insert("Content-Type", content_type)
    }
    http_request("POST", url, headers, body)
}
