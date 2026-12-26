# 任务：stdlib/regex——日志扫描与替换（regex-logscan）

## 目标
使用仓库自带纯 H 标准库 `stdlib/regex.hydro`（评测工作目录中会提供 `stdlib/regex.hydro`）完成日志分析：编译正则、`is_match`、`find`/`find_all`（`Match` 的 `start`/`end` 是字节偏移）、`replace_all` 与捕获组引用、`group_count`，以及非法模式的 `Result::Err` 处理和字节（非 Unicode 字符）匹配语义。

## 约束
- 不读取 stdin/args/环境变量/文件。
- 把完整程序写入工作目录下的 `main.hydro`，并在文件开头 `import "stdlib/regex.hydro"`（路径相对于 `main.hydro`；运行器会把 `stdlib/regex.hydro` 放到工作目录的 `stdlib/` 下）。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- 不要重新实现正则引擎；使用 `Regex::new` 等库 API。`Regex::new(pattern)` 返回 `Result<Regex, String>`；本题模式都合法（非法模式一项只检查 `is_err()`）。
- 注意 H 字符串里反斜杠需要转义：H 源码中的 `"\\d+"` 表示正则 `\d+`。

## 输入行
`let line = "2024-01-02 ERROR user=alice code=500; 2024-01-02 INFO user=bob code=200"`

## 输出规格（按顺序，`<...>` 是待求值表达式）
1. 编译 `Regex::new("(\\w+)=(\\w+)")`（名为 `kv`）：
   - 打印 `kv=<kv.replace_all(line, "$2:$1")>`；
   - 打印 `groups=<kv.group_count()>`（捕获组个数，不含组 0）。
2. 编译 `Regex::new("\\d+")`（名为 `nums`）：
   - `let found = nums.find_all(line)`；
   - 用 `line.slice(m.start, m.end)` 对每个 `Match` 取出匹配文本，按顺序收集到 `vals: Array<String>`；
   - 打印 `count=<found.len()> nums=<vals>`。
3. `let date = Regex::new("\\d+-\\d+-\\d+").unwrap()`；
   打印 `date_prefix=<date.is_match("2024-01-02 ERROR")> date_all=<date.find_all("x 2024-01-02 y 2025-12-31 z").len()>`。
4. 字节语义：
   - `let single = Regex::new("^.$").unwrap()`；打印 `utf8=<single.is_match("x")> <single.is_match("é")>`；
   - `let two = Regex::new("^..$").unwrap()`；打印 `two_bytes=<two.is_match("é")>`（é 在 UTF-8 中占 2 字节，`.` 匹配 1 字节）。
5. `let upper = Regex::new("[A-Z]+").unwrap()`；打印 `upper=<upper.find_all(line).len()>`。
6. `let masked = Regex::new("\\d+").unwrap()`；打印 `masked=<masked.replace_all("a1b22c333", "N")>`。
7. `let ws = Regex::new("\\s+").unwrap()`；令 `words = ws.replace_all("  hello   hydrogen  world ", " ").trim()`；打印 `words=<words>`。
8. 打印 `bad_pattern=<Regex::new("(abc").is_err()>`（非法模式应返回 `Err`，不 panic）。
9. `let opt = Regex::new("(foo)").unwrap()`；打印 `nomatch=<opt.find("bar").is_none()> <opt.replace_all("bar", "X")>`（无匹配时 `find` 返回 `None`，`replace_all` 原样返回）。
10. `let alt = Regex::new("cat|dog").unwrap()`；打印 `alt=<alt.replace_all("a cat and a dog", "pet")>`。

最后 `main` 返回 `0`。

## 提示
- `Match { start, end }`：`end` 不含；匹配文本是 `text.slice(start, end)`。
- `replace_all` 的替换串中 `$0` 是整个匹配、`$1`.. 是捕获组；`$$` 表示字面 `$`。
- 模式 `.` 不匹配 `\n`；字符类 `[A-Z]` 是 ASCII 范围；`|` 是分支；`\w` = `[0-9A-Za-z_]`、`\d` = `[0-9]`、`\s` = 空白。
- 本库的匹配按字节进行，不是 Unicode 字符类。

## 自测
`hydrogen run main.hydro`（需先把仓库的 `stdlib/regex.hydro` 复制到 `./stdlib/regex.hydro`），或
`python3 tests/agent_eval/run_agent_eval.py --task regex-logscan --solution-dir <包含 main.hydro 的目录>`（运行器会自动放入 stdlib 文件）。
