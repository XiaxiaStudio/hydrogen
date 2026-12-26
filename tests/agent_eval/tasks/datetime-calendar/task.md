# 任务：stdlib/datetime——ISO-8601 与日历计算（datetime-calendar）

## 目标
使用仓库自带纯 H 标准库 `stdlib/datetime.hydro` 完成 UTC 时间解析/格式化、unix 毫秒转换、日历天数与星期、闰年与月天数计算；并验证非法 ISO-8601 输入返回 `Err`（不 panic）。

## 约束
- 不读取 stdin/args/环境变量/文件（不要调用 `now_utc()` 等读时钟函数，结果必须确定）。
- 把完整程序写入工作目录下的 `main.hydro`，并在文件开头 `import "stdlib/datetime.hydro"`（运行器会把该文件放到工作目录的 `stdlib/` 下）。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- 所有时间都是 UTC；星期编号 0=Sunday .. 6=Saturday。

## 输出规格（按顺序，`<...>` 为待求值表达式）
1. `let dt = parse_iso8601("2024-02-29T12:34:56.789Z").unwrap()`；打印
   `parsed=<format_iso8601(dt)> wd=<dt.weekday> ms=<dt.ms>`。
2. `let epoch = parse_iso8601("1970-01-01").unwrap()`（仅日期）；打印 `epoch_year=<epoch.year> epoch_ms=<to_unix_ms(epoch)>`。
3. 打印 `unix_ms=<to_unix_ms(dt)>`。
4. 打印 `from_ms=<format_iso8601(from_unix_ms(1700000000000))>`。
5. 打印 `neg=<format_iso8601(from_unix_ms(-1))>`（-1ms = 1969-12-31T23:59:59.999Z）。
6. `let next = from_unix_ms(to_unix_ms(dt) + 86400000)`；打印 `next_day=<format_iso8601(next)>`。
7. `let back = civil_from_days(days_from_civil(2025, 12, 31))`；打印
   `civil=<back.year>-<back.month>-<back.day> wd=<weekday_from_days(days_from_civil(2025, 12, 31))>`。
8. 打印 `days=<days_from_civil(2024, 2, 29)> <days_from_civil(1970, 1, 1)>`。
9. 打印 `leap=<is_leap_year(1900)> <is_leap_year(2000)> <is_leap_year(2023)> <is_leap_year(2024)>`。
10. 打印 `dim=<days_in_month(2024, 2)> <days_in_month(2023, 2)> <days_in_month(2024, 4)>`。
11. 打印 `bad=<parse_iso8601("2023-02-29T00:00:00Z").is_err()> <parse_iso8601("2024-13-01T00:00:00Z").is_err()> <parse_iso8601("not a date").is_err()>`。
12. 打印 `roundtrip=<format_iso8601(parse_iso8601("2023-11-14T22:13:20Z").unwrap())>`。

最后 `main` 返回 `0`。

## 提示
- `stdlib/datetime.hydro` 提供 `DateTime`（字段 year/month/day/hour/minute/second/ms/weekday）、`CivilDate`（year/month/day）、`parse_iso8601(s) -> Result<DateTime, String>`、`format_iso8601(dt) -> String`、`from_unix_ms(ms)`、`to_unix_ms(dt)`、`to_unix_s(dt)`、`days_from_civil(y, m, d)`、`civil_from_days(days)`、`weekday_from_days(days)`、`is_leap_year(y)`、`days_in_month(y, m)`。
- 解析仅支持 UTC 的 `Z` 后缀；仅日期（`YYYY-MM-DD`）也可解析，时间部分省略时按 00:00:00。
- `format_iso8601` 在 `ms == 0` 时省略小数秒，否则输出 3 位毫秒。
- 解析非法日期（如非闰年 2 月 29 日、13 月、错误格式）返回 `Result::Err`，不要 `unwrap`。

## 自测
`hydrogen run main.hydro`（需先把仓库的 `stdlib/datetime.hydro` 复制到 `./stdlib/datetime.hydro`），或
`python3 tests/agent_eval/run_agent_eval.py --task datetime-calendar --solution-dir <包含 main.hydro 的目录>`。
