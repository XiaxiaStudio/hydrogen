fn add(a: Int, b: Int) -> Int { a + b }

test "addition" {
    assert(add(2, 3) == 5)
    assert(add(-1, 1) == 0)
}

test "strings" {
    assert("abc".len() == 3)
    assert("abc".to_upper() == "ABC")
    assert("a,b".split(",").len() == 2)
}

test "option and result" {
    let x: Option<Int> = Option::Some(4)
    assert(x.is_some())
    assert(x.unwrap() == 4)
    let r: Result<Int, String> = Result::Ok(9)
    assert(r.is_ok())
    assert(r.unwrap() == 9)
}

test "arrays and maps" {
    var a = [3, 1, 2]
    a.sort()
    assert(a == [1, 2, 3])
    var m = Map { "a": 1 }
    m.insert("b", 2)
    assert(m.len() == 2)
    assert(m.get("b") == Option::Some(2))
}
