// Parser error messages/byte offsets and number/string edge cases, ported
// from the JSON coverage in tests/run/json_builtins and the ARM64 runtime
// probes.  Every output line was generated with the ARM64 native backend.
fn showp(tag: String, s: String) {
    match json_parse(s) {
        Result::Ok(j) => println("{}: ok {}", tag, json_stringify(j)),
        Result::Err(e) => println("{}: err {}", tag, e),
    }
}

fn main() {
    showp("empty", "")
    showp("space", "   ")
    showp("badstr", "\"abc")
    showp("badesc", "\"a\\x\"")
    showp("untermesc", "\"a\\")
    showp("ctrl", "\"a\u{0001}b\"")
    showp("u1", "\"\\u00e9\"")
    showp("u2", "\"\\ud83d\\ude00\"")
    showp("u3", "\"\\ud83d\"")
    showp("u4", "\"\\ude00\"")
    showp("u5", "\"\\ud83d\\u0041\"")
    showp("u6", "\"\\u12\"")
    showp("u7", "\"\\u12g4\"")
    showp("neg", "-1")
    showp("negf", "-1.5e-3")
    showp("lead0", "01")
    showp("badnum", "-")
    showp("badfrac", "1.")
    showp("badexp", "1e")
    showp("badexp2", "1e+")
    showp("trail", "1 2")
    showp("lit", "tru")
    showp("lit2", "nul")
    showp("lit3", "falsex")
    showp("arrbad", "[1 2]")
    showp("arrunterm", "[1,")
    showp("objbad", "{a:1}")
    showp("objcol", "{\"a\" 1}")
    showp("objsep", "{\"a\":1 \"b\":2}")
    showp("objunterm", "{\"a\":1")
    showp("over", "1e400")
    showp("over2", "123456789012345678901234567890")
    showp("under", "1e-400")
    showp("sub", "5e-324")
    showp("sub2", "2.2250738585072014e-308")
    showp("min", "2.2250738585072011e-308")
    showp("max", "1.7976931348623157e308")
    showp("maxover", "1.7976931348623159e308")
    showp("dup", "{\"a\":1,\"a\":2}")
    showp("esc", "\"a\\\"b\\\\c\\/d\\b\\f\\n\\r\\t\"")
    showp("nul", "\"a\\u0000b\"")
    showp("bigint", "9223372036854775807")
    showp("mint", "-9223372036854775808")
    showp("bigintover", "9223372036854775808")
    showp("obj", "{\"z\":1,\"a\":2,\"m\":3}")
    showp("arr", "[1,2.5,\"x\",true,false,null,[],{}]")
    showp("float0", "-0.0")
    showp("float0b", "0.0")
}
