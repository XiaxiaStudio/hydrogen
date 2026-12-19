// W0 + JSON runtime on the Windows target: the JSON runtime is emitted by
// the shared x64 runtime (bump-allocated nodes, no OS calls), so it works
// before the Windows file/time/thread runtimes (W1+).  Golden output matches
// the ARM64 and x86-64 Linux backends.
fn main() {
    let text = "{\"name\": \"hydrogen\", \"n\": 3, \"pi\": 1.5, \"tags\": [\"fast\", \"light\"], \"ok\": true, \"nil\": null}"
    match json_parse(text) {
        Result::Ok(j) => {
            println("{}", j)
            println("name={}", j.get("name").unwrap().as_string().unwrap())
            println("sum={}", j.get("n").unwrap().as_int().unwrap() + 1)
            println("pi={}", j.get("pi").unwrap().as_float().unwrap())
            println("tags={}", j.get("tags").unwrap().len())
            println("ok={} nil={}", j.get("ok").unwrap().as_bool().unwrap(), j.get("nil").unwrap().is_null())
            let built = json_object(Map { "b": json_int(2), "a": json_array( [json_bool(true), json_string("x"), json_null(), json_float(1.5)]) })
            println("built={}", built)
            println("eq={}", built == json_object(Map { "a": json_array( [json_bool(true), json_string("x"), json_null(), json_float(1.5)]), "b": json_int(2) }))
            println("pretty={}", j.to_pretty())
        }
        Result::Err(e) => println("parse_err={}", e),
    }
    match json_parse("{bad}") {
        Result::Ok(_) => println("unexpected ok"),
        Result::Err(e) => println("bad_err={}", e),
    }
    let u = json_parse("\"h\\u00e9 \\ud83d\\ude00\"")
    match u {
        Result::Ok(j) => println("u={}", j.as_string().unwrap()),
        Result::Err(e) => println("uerr={}", e),
    }
}
