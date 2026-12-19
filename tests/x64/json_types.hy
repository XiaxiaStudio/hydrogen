// Json accessors/predicates/equality/pretty printing plus Json values nested
// in arrays and maps.  Golden output generated with the ARM64 native backend.
fn main() {
    match json_parse("{\"a\":1,\"b\":\"s\",\"c\":[1,2],\"d\":{\"x\":true},\"e\":1.5,\"f\":null,\"g\":2}") {
        Result::Ok(j) => {
            println("is {} {} {} {} {} {} {}", j.is_null(), j.is_bool(), j.is_int(), j.is_float(), j.is_string(), j.is_array(), j.is_object())
            println("as {} {} {}", j.as_bool().is_none(), j.as_int().is_none(), j.as_string().is_none())
            println("get_a {} get_z {}", j.get("a").unwrap().as_int().unwrap(), j.get("z").is_none())
            println("at0 {} at9 {}", j.at(0).is_none(), j.at(9).is_none())
            println("float_int {} {}", j.get("a").unwrap().as_float().unwrap(), j.get("e").unwrap().as_float().unwrap())
            println("arr {} {}", j.get("c").unwrap().as_array().unwrap().len(), j.get("c").unwrap().len())
            println("obj {} {}", j.get("d").unwrap().len(), j.get("d").unwrap().as_object().unwrap().len())
            println("strlen {} {}", j.get("b").unwrap().len(), j.get("b").unwrap().as_string().unwrap().len())
            println("len_scalar {}", j.get("a").unwrap().len())
            println("pretty:\n{}", j.to_pretty())
        }
        Result::Err(e) => println("err {}", e),
    }
    let j = json_object(Map { "b": json_int(2), "a": json_array( [json_bool(true), json_string("x"), json_null(), json_float(1.5), json_int(7)]) })
    println("built={}", j)
    println("builtp:\n{}", json_stringify_pretty(j))
    println("eq={} ne={}", j == json_object(Map { "a": json_array( [json_bool(true), json_string("x"), json_null(), json_float(1.5), json_int(7)]), "b": json_int(2) }), j != json_object(Map { "b": json_int(3) }))
    println("eq2={}", json_int(1) == json_float(1.0))
    println("nan={}", json_float(0.0 / 0.0) == json_float(0.0 / 0.0))
    let arr = [json_int(1), json_string("q"), json_null()]
    println("arr2={}", arr)
    let m = Map { "k": json_bool(false) }
    println("map={}", m)
    println("str={}", str(json_object(Map { "n": json_int(3) })))
}
