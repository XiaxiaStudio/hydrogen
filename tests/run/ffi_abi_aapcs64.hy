extern "aapcs64" fn strlen(s: String) -> Int;

#[link_name = "atoi"]
extern "aapcs64" fn parse_int(s: String) -> Int;

fn main() {
    println("len={}", strlen("hydrogen"))
    println("atoi={}", parse_int("123") + parse_int("-40"))
}
