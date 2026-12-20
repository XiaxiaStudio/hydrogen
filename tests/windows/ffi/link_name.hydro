#[link_name = "strlen"]
extern "C" fn my_strlen(s: String) -> Int;

#[link_name = "atoi"]
extern "C" fn parse_int(s: String) -> Int;

extern "C" fn abs(x: Int) -> Int;

fn main() {
    println("len={}", my_strlen("hydrogen"))
    println("len_utf8={}", my_strlen("héllo"))
    println("atoi={} abs={}", parse_int("-40"), abs(-7))
}
