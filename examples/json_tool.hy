// JSON tool: pretty-prints a JSON file, or built-in sample data with no args.
// Usage: hydrogen run examples/json_tool.hy [file.json]

fn main() {
    let a = args()
    var text = "{\"language\": \"Hydrogen\", \"version\": 1, \"compiled\": true, \"features\": [\"fast\", \"lightweight\", \"self-contained\"]}"
    if a.len() > 1 {
        match read_file(a[1]) {
            Result::Ok(s) => text = s,
            Result::Err(e) => {
                println("error: {}", e)
                exit(1)
            }
        }
    }
    match json_parse(text) {
        Result::Ok(j) => {
            println("{}", j.to_pretty())
            let lang = j.get("language")
            match lang {
                Option::Some(v) => match v.as_string() {
                    Option::Some(s) => println("language = {}", s),
                    Option::None => println("language field is not a string"),
                },
                Option::None => println("no language field"),
            }
            println("features = {} top-level keys = {}", j.get("features").unwrap().len(), j.len())
        }
        Result::Err(e) => {
            println("parse error: {}", e)
            exit(1)
        }
    }
}
