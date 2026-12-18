// Tiny HTTP/1.1 client over plain TCP (no TLS).
// Usage: hydrogen run examples/http_client.hy [host] [port] [path]

fn main() {
    let a = args()
    let host = if a.len() > 1 { a[1] } else { "127.0.0.1" }
    let port = if a.len() > 2 { int(a[2]) } else { 8080 }
    let path = if a.len() > 3 { a[3] } else { "/" }
    match tcp_connect(host, port) {
        Result::Ok(fd) => {
            let req = "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\nConnection: close\r\n\r\n"
            match tcp_write(fd, req) {
                Result::Ok(_) => {
                    var response = ""
                    loop {
                        match tcp_read(fd, 4096) {
                            Result::Ok(chunk) => {
                                if chunk.len() == 0 { break }
                                response += chunk
                            }
                            Result::Err(e) => {
                                println("read error: {}", e)
                                break
                            }
                        }
                    }
                    print("{}", response)
                }
                Result::Err(e) => println("write error: {}", e),
            }
            tcp_close(fd);
        }
        Result::Err(e) => println("connect error: {}", e),
    }
}
