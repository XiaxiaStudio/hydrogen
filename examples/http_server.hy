// Tiny HTTP/1.1 server built on Hydrogen's TCP builtins and JSON support.
// Usage: hydrogen run examples/http_server.hy [port] [--once]

fn respond(c: Int, status: String, body: String) {
    let headers = "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " +
        str(len(body)) + "\r\nConnection: close\r\n\r\n"
    match tcp_write(c, headers + body) {
        Result::Ok(_) => {}
        Result::Err(e) => println("write error: {}", e),
    }
}

fn handle(c: Int) {
    match tcp_read(c, 8192) {
        Result::Ok(req) => {
            let first = req.split("\r\n")[0]
            let parts = first.split(" ")
            let path = if parts.len() > 1 { parts[1] } else { "/" }
            if path == "/health" {
                respond(c, "200 OK", "{\"status\":\"ok\"}")
            } else if path == "/" {
                respond(c, "200 OK", "{\"service\":\"hydrogen\",\"message\":\"hello from H\"}")
            } else {
                respond(c, "404 Not Found", "{\"error\":\"not found\",\"path\":\"" + path + "\"}")
            }
        }
        Result::Err(e) => println("read error: {}", e),
    }
    tcp_close(c);
}

fn main() {
    let a = args()
    var port = 8080
    var once = false
    for i in 1..a.len() {
        if a[i] == "--once" {
            once = true
        } else {
            port = int(a[i])
        }
    }
    match tcp_listen(port) {
        Result::Ok(fd) => {
            println("listening on http://127.0.0.1:{}", port)
            loop {
                match tcp_accept(fd) {
                    Result::Ok(c) => {
                        handle(c);
                        if once { break }
                    }
                    Result::Err(e) => {
                        println("accept error: {}", e)
                        break
                    }
                }
            }
            tcp_close(fd);
        }
        Result::Err(e) => {
            println("listen error: {}", e)
            exit(1)
        }
    }
}
