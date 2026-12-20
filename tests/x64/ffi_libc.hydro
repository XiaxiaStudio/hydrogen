extern "C" fn strlen(s: String) -> Int;
extern "C" fn atoi(s: String) -> Int;
extern "C" fn abs(x: Int) -> Int;
extern "C" fn labs(x: Int) -> Int;
extern "C" fn strcmp(a: String, b: String) -> Int;
extern "C" fn strncmp(a: String, b: String, n: Int) -> Int;

fn main() {
    println("strlen={}", strlen("hydrogen"))
    println("atoi={}", atoi("123") + atoi("-40"))
    println("abs={} labs={}", abs(-7), labs(-9000000000))
    println("cmp={} {}", strcmp("abc", "abd"), strcmp("abc", "abc"))
    println("ncmp={} {}", strncmp("abc", "abd", 2), strncmp("abc", "abd", 3))
    let cat = "hydro" + "gen"
    println("cat={} utf8={}", strlen(cat), strlen("héllo"))
}
