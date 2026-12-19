fn main() {
    let text = "{\"name\": \"hydrogen\", \"version\": 1, \"tags\": [\"fast\", \"light\"], \"ok\": true, \"nothing\": null, \"pi\": 3.5}"
    match json_parse(text) {
        Result::Ok(j) => {
            println("{}", j)
            println("name={} ver={} pi={}", j.get("name").unwrap().as_string().unwrap(), j.get("version").unwrap().as_int().unwrap(), j.get("pi").unwrap().as_float().unwrap())
            println("tags={} first={} no={}", j.get("tags").unwrap().len(), j.get("tags").unwrap().at(0).unwrap().as_string().unwrap(), j.get("missing").is_none())
            println("ok={} null={}", j.get("ok").unwrap().as_bool().unwrap(), j.get("nothing").unwrap().is_null())
            println("pretty:\n{}", j.to_pretty())
            let built = json_object(Map { "b": json_int(2), "a": json_array( [json_bool(true), json_string("x"), json_null(), json_float(1.5)]) })
            println("built={}", built)
            println("eq={}", built == json_object(Map { "a": json_array( [json_bool(true), json_string("x"), json_null(), json_float(1.5)]), "b": json_int(2) }))
        }
        Result::Err(e) => println("parse_err={}", e),
    }
    match json_parse("{bad}") {
        Result::Ok(_) => println("unexpected ok"),
        Result::Err(e) => println("bad_err={}", e),
    }
    match json_parse("[1, 2, 3]") {
        Result::Ok(j) => {
            let a = j.as_array().unwrap()
            var sum = 0
            for item in a {
                sum += item.as_int().unwrap()
            }
            println("sum={} len={}", sum, j.len())
        }
        Result::Err(e) => println("err={}", e),
    }
    let unicode = json_parse("\"h\\u00e9 \\ud83d\\ude00\"")
    match unicode {
        Result::Ok(j) => println("u={}", j.as_string().unwrap()),
        Result::Err(e) => println("uerr={}", e),
    }
}
