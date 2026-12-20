import "../../stdlib/regex.hy"

fn mk(p: String) -> Regex {
    match Regex::new(p) {
        Result::Ok(r) => r,
        Result::Err(e) => panic("compile failed: " + e),
    }
}

fn show_opt(o: Option<Match>) -> String {
    match o {
        Option::Some(m) => str(m.start) + ".." + str(m.end),
        Option::None => "none",
    }
}

fn show_all(ms: Array<Match>) -> String {
    var parts: Array<String> = []
    for m in ms {
        parts.push(str(m.start) + ".." + str(m.end))
    }
    "[" + parts.join(", ") + "]"
}

fn show_err(p: String) -> String {
    match Regex::new(p) {
        Result::Ok(_) => "ok",
        Result::Err(e) => "ERR: " + e,
    }
}

fn main() -> Int {
    // --- literals, empty pattern, is_match/find ---
    let lit = mk("hello")
    println("lit={} {} {}", lit.is_match("say hello!"), show_opt(lit.find("say hello!")), lit.is_match("help"))
    let empty = mk("")
    println("empty={} {} {} {}", show_opt(empty.find("abc")), show_all(empty.find_all("ab")), empty.is_match(""), empty.replace_all("ab", "-"))

    // --- dot, newline and UTF-8 byte semantics ---
    let dot = mk("a.b")
    println("dot={} {} {}", dot.is_match("axb"), dot.is_match("a\nb"), dot.is_match("ab"))
    let anyline = mk("a[^x]b")
    println("anyline={} {}", anyline.is_match("a\nb"), anyline.is_match("axb"))
    let single = mk("^.$")
    let double = mk("^..$")
    println("utf8={} {} {} {}", single.is_match("x"), single.is_match("é"), double.is_match("é"), double.is_match("éx"))

    // --- quantifiers, greediness and find_all ---
    let star = mk("a*")
    println("star={} {} [{}]", show_opt(star.find("aaa")), show_opt(star.find("bbb")), star.replace_all("ba", "-"))
    let plus = mk("a+")
    println("plus={} {} [{}]", show_opt(plus.find("baaa")), show_opt(plus.find("bbb")), plus.replace_all("baaa", "X"))
    let opt = mk("ab?c")
    println("opt={} {} {}", show_opt(opt.find("ac")), show_opt(opt.find("abc")), show_all(opt.find_all("ac abc")))
    let greedy = mk("a.*b")
    println("greedy={} [{}]", show_opt(greedy.find("axbxb")), greedy.replace_all("axbxb", "!"))
    let grouprep = mk("(ab)+")
    println("grouprep={} {} {}", show_opt(grouprep.find("ababab")), show_all(grouprep.find_all("xababyabab")), grouprep.replace_all("ababab", "[$1]"))

    // --- alternation and backtracking ---
    let alt1 = mk("ab|cd")
    println("alt1={} {} {}", show_opt(alt1.find("zcd")), show_opt(alt1.find("zab")), show_all(alt1.find_all("abcd")))
    let alt2 = mk("a|ab")
    println("alt2={} {}", show_opt(alt2.find("ab")), alt2.replace_all("ab", "($0)"))
    let alt3 = mk("(a|ab)c")
    println("alt3={} {} [{}]", show_opt(alt3.find("abc")), alt3.is_match("abc"), alt3.replace_all("abc", "$1"))
    let alt4 = mk("(ab|a)(c|bc)")
    println("alt4={} [{}]", show_opt(alt4.find("abc")), alt4.replace_all("abc", "$2$1"))

    // --- groups and replacement references ---
    let mail = mk("(\\w+)@(\\w+)\\.com")
    println("mail={} gc={} [{}]", mail.replace_all("a@b.com c@d.com", "$2:$1"), mail.group_count(), mail.replace_all("a@b.com", "<$0>"))
    println("dollar={}", mk("(a)").replace_all("a", "$$$0-$1-$9-$"))
    println("nomatch={}", mk("z+").replace_all("abc", "!"))
    println("group10={}", mk("(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)").replace_all("abcdefghij", "$10-$1-$2"))
    let unmatched = mk("(a)|(b)")
    println("unmatched={} {}", unmatched.replace_all("ab", "[$1|$2]"), unmatched.replace_all("ba", "[$1|$2]"))

    // --- character classes and shorthand escapes ---
    let lower = mk("[a-z]+")
    println("lower={} {} {}", show_opt(lower.find("12abcXYZ")), show_all(lower.find_all("12abcXYZ")), lower.replace_all("12abcXYZ", "_"))
    let neg = mk("[^0-9]+")
    println("neg={} [{}]", show_opt(neg.find("123abc456")), neg.replace_all("123abc456", "X"))
    let mixed = mk("[a-zA-Z0-9_]+")
    println("mixed={} {}", show_opt(mixed.find("--a_1Z--")), mixed.replace_all("--a_1Z--", "!"))
    let spacecls = mk("[\\d\\s]+")
    println("spacecls={} [{}]", show_opt(spacecls.find("ab 12\tcd")), spacecls.replace_all("ab 12\tcd", "#"))
    let dash = mk("[-a]+")
    println("dash={} {} [{}]", show_opt(dash.find("b-a-")), show_all(dash.find_all("b-a-")), dash.replace_all("b-a-", "X"))
    let dash2 = mk("[a-]+")
    println("dash2={}", show_opt(dash2.find("x-a--")))
    let rbrace = mk("[\\]\\-]+")
    println("rbrace={} {}", show_opt(rbrace.find("a]-b")), rbrace.replace_all("a]-b", "!"))
    let dotcls = mk("[.]")
    println("dotcls={} {}", dotcls.is_match("x"), dotcls.is_match("."))
    let digits = mk("\\d+")
    println("digits={} {} [{}]", show_opt(digits.find("a12b345c")), show_all(digits.find_all("a12b345c")), digits.replace_all("a12b345c", ","))
    let words = mk("\\w+")
    println("words={} [{}]", show_all(words.find_all("one two_3 four")), words.replace_all("one two_3 four", "<$0>"))
    let nondigits = mk("\\D+")
    println("nondigits={} [{}]", show_opt(nondigits.find("12ab34")), nondigits.replace_all("12ab34", "X"))
    let nonwords = mk("\\W+")
    println("nonwords={} [{}]", show_opt(nonwords.find("ab cd")), nonwords.replace_all("ab cd", "_"))
    let spaces = mk("\\s+")
    println("spaces={} [{}]", show_opt(spaces.find("a \t\nb")), spaces.replace_all("a \t\nb", "|"))
    let nonspaces = mk("\\S+")
    println("nonspaces={} [{}]", show_opt(nonspaces.find("  hi  ")), nonspaces.replace_all("  hi  ", "X"))
    let esc = mk("a\\.b")
    println("esc={} {}", esc.is_match("a.b"), esc.is_match("axb"))
    let esc2 = mk("\\\\d")
    println("esc2={} {}", esc2.is_match("\\d"), esc2.is_match("5"))

    // --- anchors ---
    let anchored = mk("^[a-z]+$")
    println("anchored={} {} {}", anchored.is_match("abc"), anchored.is_match("aBc"), anchored.is_match("abc\n"))
    let caret = mk("^")
    let dollar = mk("$")
    println("caret={} {} [{}]", show_opt(caret.find("abc")), show_all(caret.find_all("abc")), caret.replace_all("abc", ">"))
    println("dollar={} {} [{}]", show_opt(dollar.find("abc")), show_all(dollar.find_all("abc")), dollar.replace_all("abc", "<"))
    let emptylines = mk("^$")
    println("emptylines={} {} {}", emptylines.is_match(""), emptylines.is_match("x"), emptylines.is_match("\n"))
    let anchoralt = mk("^a|b$")
    println("anchoralt={} {}", show_all(anchoralt.find_all("ab")), anchoralt.replace_all("ab", "!"))

    // --- empty-match scanning ---
    let zerostar = mk("a*")
    println("zero={} [{}]", show_all(zerostar.find_all("ba")), zerostar.replace_all("ba", "-"))
    let emptyall = mk("")
    println("zeroall={} [{}]", show_all(emptyall.find_all("ab")), emptyall.replace_all("ab", "_"))
    let opt2 = mk("x?")
    println("zeroopt={} {} [{}]", show_opt(opt2.find("abcx")), show_all(opt2.find_all("abcx")), opt2.replace_all("abcx", "_"))

    // --- failure memoization: pathological nested quantifiers terminate ---
    let nested = mk("(a*)*b")
    let nestedplus = mk("(a+)+b")
    let nestedalt = mk("(a|aa)*b")
    var a40 = ""
    var a80 = ""
    for i in 0..40 {
        a40 += "a"
    }
    for i in 0..80 {
        a80 += "a"
    }
    let t0 = now_ms()
    let n1 = show_opt(nested.find(a40))
    let n2 = show_opt(nested.find(a40 + "b"))
    let n3 = show_opt(nestedplus.find(a40 + "c"))
    let n4 = show_opt(nestedalt.find(a80 + "c"))
    let t1 = now_ms()
    println("nested={} {} {} {}", n1, n2, n3, n4)

    // --- compile errors ---
    let bad = [
        "(",
        ")",
        "a)",
        "[abc",
        "[]",
        "[z-a]",
        "*",
        "+",
        "?",
        "a**",
        "a+*",
        "\\q",
        "a\\",
        "(?i)a",
        "(?:a)",
        "a{2}",
        "a*?",
        "a+?",
        "[\\D]",
        "[a-\\d]",
        "[\\q]",
        "[a-\\q]",
    ]
    for p in bad {
        println("bad[{}]={}", p, show_err(p))
    }
    let too_many_groups = "()".repeat(33)
    println("err-groups={}", show_err(too_many_groups))
    let too_deep = "(".repeat(33) + "a" + ")".repeat(33)
    println("err-depth={}", show_err(too_deep))
    let too_long = "a".repeat(4100)
    println("err-long={}", show_err(too_long))
    let too_complex = "a*|".repeat(900) + "a*"
    println("err-complex={}", show_err(too_complex))
    0
}
