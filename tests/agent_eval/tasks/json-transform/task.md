# 任务：JSON 解析、遍历与序列化（json-transform）

## 目标
使用 H 内建 `Json` 值：`json_parse`、`get`/`at`/`as_*`/`is_*`/`len`、`json_object`/`json_array`/`json_int`/`json_float`/`json_string`/`json_null`/`json_bool`、`json_stringify`、`to_pretty`、`to_string`，完成订单统计与规范化输出。

## 约束
- 不读取 stdin/args/环境变量/文件；输入 JSON 直接写在源码字符串里（注意 H 字符串中的 `\"` 转义）。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- `json_stringify`（与 `to_string`）对象键按**字典序**输出、无多余空白；`to_pretty()` 使用 2 空格缩进、对象键按字典序、数组每元素一行（见文档示例）。括号/逗号/缩进必须与编译器一致，直接使用这些函数而不是手工拼字符串。
- 解析失败时不要打印底层错误文本，按下面规格输出固定文本。

## 输入数据
源码中的 `text` 为下面这一行 JSON（不含换行）：
```
{"orders":[{"name":"pen","qty":2,"price":10,"active":true},{"name":"ink","qty":1,"price":25,"active":false},{"name":"pad","qty":3,"price":5,"active":true}],"store":"H"}
```

## 需要实现的函数与输出（按顺序）
1. `fn describe_orders(text: String) -> String`：
   - `json_parse(text)` 为 `Err` → 返回 `"invalid json"`；
   - 成功但根对象没有 `orders` 数组（`get("orders")` 为 `None` 或 `as_array()` 为 `None`）→ 返回 `"missing orders"`；
   - 否则遍历每个订单对象：`qty`、`price` 缺失或类型不符时按 0 处理（用 `and_then` + `unwrap_or`）；`name` 取字符串（缺失时用 `"?"`）；`active` 取 Bool（缺失/类型不符时 `false`）；
     - `total` = 所有 `qty * price` 之和（Int）；
     - `active` = `active == true` 的订单数；
     - `names` = 按输入顺序的所有订单名，构造成 JSON 字符串数组；
     - 构造 JSON 对象并 `json_stringify` 返回，字段与值：
       - `"active"`: `json_int(active_count)`
       - `"avg"`: `json_float(float(total) / float(orders.len()))`
       - `"count"`: `json_int(orders.len())`
       - `"names"`: `json_array(每个名字 json_string(...))`
       - `"ok"`: `json_bool(true)`
       - `"total"`: `json_int(total)`
   - 输出：`summary=<describe_orders(text)>`；`invalid=<describe_orders("{bad}")>`；`missing=<describe_orders("{}")>`。
2. `let root = json_parse(text).unwrap()`；打印
   `store=<root.get("store") 的字符串值> orders=<root.len()>`（对对象 `len()` 是键的个数）。
3. `let first = root.get("orders").unwrap().at(0).unwrap()`；打印
   `first=<first.get("name") 的字符串值> qty=<first.get("qty") 的整数值> active=<first.get("active") 的布尔值>`。
4. 构造 `built = json_object(Map { "b": json_int(2), "a": json_array([json_int(1), json_string("x"), json_null()]) })`；打印 `built=<json_stringify(built)>`。
5. 构造 `json_object(Map { "a": json_array([json_int(1), json_bool(false)]) })` 并调用 `to_pretty()`；打印 `pretty=<to_pretty() 返回值>`（`println("pretty={}", ...)`，多行输出）。
6. `let unicode = json_parse("\"caf\\u00e9\"").unwrap().as_string().unwrap()`（JSON 文本为带 `\u00e9` 转义的字符串，解析后应为 `café`）；打印 `unicode=<unicode> bytes=<unicode.len()>`（字节长度）。
7. 打印 `coerce=<json_int(7).as_float()> <json_float(1.5).as_int()>`（`as_float` 对整数返回 `Some`，`as_int` 对浮点返回 `None`）。

最后 `main` 返回 `0`。`Option` 默认格式 `Some(...)`/`None`。

## 提示
- `Json::get(key)` 只对对象有效、返回 `Option<Json>`；`Json::at(i)` 只对数组有效、返回 `Option<Json>`。
- `Json` 的 `as_int()` 对 JSON 整数返回 `Some`，对浮点/其他返回 `None`；`as_float()` 对整数和浮点都返回 `Some(Float)`。
- 构造 `Json` 使用 `json_object(Map<String, Json>)` 等函数，不要用 `json_parse` 拼。
- 注意 `json_bool(true)` 与 `json_int(1)` 是不同类型。

## 自测
`hydrogen run main.hydro`，或 `python3 tests/agent_eval/run_agent_eval.py --task json-transform --solution-dir <包含 main.hydro 的目录>`。
