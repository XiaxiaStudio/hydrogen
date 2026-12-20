// 探针：match 穷尽/嵌套/枚举/字符串/布尔/Option 模式与表达式值
enum Color { Red, Green, Blue }

fn describe(n: Int) -> String {
    match n {
        0 => "zero",
        1 => "one",
        _ => "many",
    }
}

fn color_name(c: Color) -> String {
    match c {
        Color::Red => "red",
        Color::Green => "green",
        Color::Blue => "blue",
    }
}

fn main() {
    for n in [0, 1, 2,-5] { println("{}", describe(n)) }
    println("{} {} {}", color_name(Color::Red), color_name(Color::Green), color_name(Color::Blue))
    let b = true
    println("{}", match b { true => "yes", false => "no" })
    println("{}", match "hi" { "hi" => 1, _ => 0 })
    let opt: Option<Int> = Option::Some(7)
    println("{}", match opt { Option::Some(v) => v, Option::None => -1 })
}
