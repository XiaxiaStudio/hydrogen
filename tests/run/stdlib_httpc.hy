import "../../stdlib/httpc.hy"

fn esc(s: String) -> String {
    s.replace("\r", "\\r").replace("\n", "\\n").replace("\t", "\\t")
}

fn show_url(r: Result<HttpUrl, String>) -> String {
    match r {
        Result::Ok(u) => "OK host=[" + u.host + "] port=" + str(u.port) + " path=[" + u.path + "]",
        Result::Err(e) => "ERR " + e,
    }
}

fn show_req(r: Result<String, String>) -> String {
    match r {
        Result::Ok(s) => "OK [" + esc(s) + "]",
        Result::Err(e) => "ERR " + e,
    }
}

fn show_resp(r: Result<HttpResponse, String>) -> String {
    match r {
        Result::Ok(x) => "OK " + str(x.status) + " [" + x.reason + "] success=" + str(x.is_success()) +
            " ct=[" + show_opt(x.header("Content-Type")) + "] body=[" + esc(x.body) + "]",
        Result::Err(e) => "ERR " + e,
    }
}

fn show_opt(o: Option<String>) -> String {
    match o {
        Option::Some(s) => s,
        Option::None => "<none>",
    }
}

fn main() -> Int {
    // --- URL parsing ---
    let urls = [
        "http://example.com/",
        "http://example.com",
        "http://example.com:8080/a/b?x=1#frag",
        "http://example.com?q=1",
        "http://127.0.0.1:8080/x",
        "http://[::1]:8080/p",
        "http://[::1]/p",
        "http://example.com:80/",
        "https://example.com/",
        "ftp://example.com/",
        "http://",
        "http:///path",
        "http://user:pw@example.com/",
        "http://example.com:0/",
        "http://example.com:65536/",
        "http://example.com:abc/",
        "http://example.com:/",
        "http://example.com:80:90/",
        "http://::1/p",
        "http://exa mple.com/",
        "http://[::1/p",
        "http://example.com:999999999999999999999999/",
        "",
    ]
    for u in urls {
        println("url[{}]={}", u, show_url(parse_url(u)))
    }

    // --- Request building ---
    let empty_h: Map<String, String> = Map {}
    println("req-get={}", show_req(build_request("GET", "http://example.com/a?q=1", empty_h, "")))
    println("req-head={}", show_req(build_request("HEAD", "http://example.com:8080/a", empty_h, "")))
    var post_h: Map<String, String> = Map {}
    post_h.insert("Content-Type", "text/plain")
    post_h.insert("Content-Length", "999")
    post_h.insert("Connection", "keep-alive")
    println("req-post={}", show_req(build_request("POST", "http://example.com/x", post_h, "hello")))
    var sort_h: Map<String, String> = Map {}
    sort_h.insert("Z-A", "1")
    sort_h.insert("a-b", "2")
    sort_h.insert("B", "3")
    sort_h.insert("Host", "ignored.example")
    println("req-sort={}", show_req(build_request("GET", "http://example.com/", sort_h, "")))
    var ipv6_h: Map<String, String> = Map {}
    ipv6_h.insert("X-Test", "yes")
    println("req-ipv6={}", show_req(build_request("GET", "http://[::1]:9090/p", ipv6_h, "")))
    var empty_post_h: Map<String, String> = Map {}
    println("req-post-empty={}", show_req(build_request("POST", "http://example.com/x", empty_post_h, "")))
    var bad_name_h: Map<String, String> = Map {}
    bad_name_h.insert("Bad Name", "v")
    println("req-badname={}", show_req(build_request("GET", "http://example.com/", bad_name_h, "")))
    var bad_name2_h: Map<String, String> = Map {}
    bad_name2_h.insert("X:Y", "v")
    println("req-badname2={}", show_req(build_request("GET", "http://example.com/", bad_name2_h, "")))
    var bad_val_h: Map<String, String> = Map {}
    bad_val_h.insert("X-Test", "a\r\nInjected: 1")
    println("req-badval={}", show_req(build_request("GET", "http://example.com/", bad_val_h, "")))
    var bad_val2_h: Map<String, String> = Map {}
    bad_val2_h.insert("X-Test", "a\nb")
    println("req-badval2={}", show_req(build_request("GET", "http://example.com/", bad_val2_h, "")))
    println("req-badmethod={}", show_req(build_request("PUT", "http://example.com/", empty_h, "")))
    println("req-getbody={}", show_req(build_request("GET", "http://example.com/", empty_h, "body")))
    println("req-headbody={}", show_req(build_request("HEAD", "http://example.com/", empty_h, "body")))
    println("req-badurl={}", show_req(build_request("GET", "https://example.com/", empty_h, "")))
    println("req-badport={}", show_req(build_request("GET", "http://example.com:70000/", empty_h, "")))

    // --- Response parsing: simple Content-Length ---
    let r1 = "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: 5\r\nX-Dup: a\r\nx-dup: b\r\n\r\nhelloEXTRA"
    match parse_response(r1) {
        Result::Ok(x) => {
            println(
                "r1={} dup=[{}] missing=[{}]",
                show_resp(Result::Ok(x)),
                show_opt(x.header("X-DUP")),
                show_opt(x.header("No-Such")),
            )
        }
        Result::Err(e) => println("r1=ERR {}", e),
    }
    println("r-lf={}", show_resp(parse_response("HTTP/1.1 404 Not Found\nContent-Type: text/html\n\nnot here")))
    println("r-http10={}", show_resp(parse_response("HTTP/1.0 200 OK\r\nContent-Length: 2\r\n\r\nhi")))
    println("r-204={}", show_resp(parse_response("HTTP/1.1 204 No Content\r\n\r\n")))
    println("r-shortcl={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nhello")))
    println("r-emptybody={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n")))
    println("r-head={}", show_resp(parse_response_for("HEAD", "HTTP/1.1 200 OK\r\nContent-Length: 100\r\nX-A: 1\r\n\r\n")))
    println("r-head-as-get={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nContent-Length: 100\r\nX-A: 1\r\n\r\n")))
    println("r-noheaders={}", show_resp(parse_response("HTTP/1.1 200 OK\r\n\r\n")))
    println("r-crlf-body={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\na\r\nb\n")))

    // --- Response parsing: chunked ---
    let chunked = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5;ext=1\r\nhello\r\n6\r\n world\r\n0\r\nX-Trailer: ignored\r\n\r\n"
    println("chunked={}", show_resp(parse_response(chunked)))
    println("chunked-lf={}", show_resp(parse_response("HTTP/1.1 200 OK\nTransfer-Encoding: Chunked\n\n3\nabc\n0\n\n")))
    println("chunked-clignored={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nContent-Length: 999\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nhi\r\n0\r\n\r\n")))
    println("chunked-badhex={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\nhi\r\n0\r\n\r\n")))
    println("chunked-trunc={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhi\r\n")))
    println("chunked-nocrlf={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nhiXX0\r\n\r\n")))
    println("chunked-missing={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n")))
    println("chunked-emptyline={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n\r\n0\r\n\r\n")))
    println("chunked-gzip={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\nxx")))

    // --- Response parse errors ---
    println("e-noterm={}", show_resp(parse_response("HTTP/1.1 200 OK\r\n")))
    println("e-empty={}", show_resp(parse_response("")))
    println("e-status1={}", show_resp(parse_response("HTTP/1.1 20 OK\r\n\r\n")))
    println("e-status2={}", show_resp(parse_response("HTTP/1.1 099 Low\r\n\r\n")))
    println("e-status3={}", show_resp(parse_response("HTTP/1.1 600 High\r\n\r\n")))
    println("e-status4={}", show_resp(parse_response("HTTP/1.1 abc OK\r\n\r\n")))
    println("e-version={}", show_resp(parse_response("HTTP/2 200 OK\r\n\r\n")))
    println("e-nocolon={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nBadHeader\r\n\r\n")))
    println("e-badheader={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nBad Name: v\r\n\r\n")))
    println("e-trunc={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabc")))
    println("e-badcl={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nContent-Length: abc\r\n\r\nabc")))
    println("e-negcl={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\nabc")))
    println("e-dupcl={}", show_resp(parse_response("HTTP/1.1 200 OK\r\nContent-Length: 3\r\nContent-Length: 4\r\n\r\nabc")))
    println("e-statusline-empty={}", show_resp(parse_response("\r\n\r\n")))

    // --- Network entry points fail early on bad URLs/methods without I/O ---
    println("net-https={}", show_resp(http_get("https://example.com/")))
    println("net-empty={}", show_resp(http_get("")))
    println("net-head-ftp={}", show_resp(http_head("ftp://example.com/")))
    println("net-post-https={}", show_resp(http_post("https://example.com/", "body", "text/plain")))
    println("net-badmethod={}", show_resp(http_request("PUT", "http://example.com/", empty_h, "")))
    println("net-userinfo={}", show_resp(http_request("GET", "http://user@example.com/", empty_h, "")))
    0
}
