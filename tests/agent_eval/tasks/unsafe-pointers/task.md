# 任务：unsafe、裸指针与 raw_alloc（unsafe-pointers）

## 目标
练习 H 的系统编程切片：`unsafe` 块/函数、`addr_of`/`addr_of_mut`、`*const T`/`*mut T` 的解引用与赋值、指针与 `Int` 的互转、指针比较与 `is_null()`、`byte_add` 偏移、`raw_alloc`/`raw_free` 手工内存（零初始化、16 字节对齐）。

## 约束
- 不读取 stdin/args/环境变量/文件。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- 指针解引用、`addr_of_mut` 等操作放在 `unsafe { ... }` 块或 `unsafe fn` 中；`raw_alloc(size)` 返回 `*mut Bool`，失败/`size <= 0` 时返回空指针；`raw_free(ptr, size)` 释放（对空指针为空操作）。
- 不要打印地址本身（不稳定）；只打印本任务要求的数值/布尔。

## 程序行为与输出（按顺序）
1. `var x = 10`；`var y = 20`；在 `unsafe` 块中取 `px = addr_of_mut(x)`、`py = addr_of_mut(y)`：
   - 打印 `init=<*px> <*py>`。
   - 执行 `*px = 42`；打印 `write=<x>`（通过指针写入后局部变量 `x` 应为 42）。
   - 调用你实现的 `unsafe fn swap(a: *mut Int, b: *mut Int)` 交换 `px`、`py` 指向的值；打印 `swap=<x> <y>`。
   - `let q: *const Int = addr_of(x)`；打印 `read=<*q> same=<q == px> null=<q.is_null()>`。
   - `let as_int = px as Int`；`let round = as_int as *mut Int`；打印 `roundtrip=<round == px> <*round>`。
2. 定义 `unsafe fn fill(p: *mut Int, n: Int, value: Int)`：用 `while` 循环 `i` 从 0 到 n-1，执行 `*(p.byte_add(i * 8)) = value + i`（每个 Int 占 8 字节）。
3. 分配与释放：
   - `let block = raw_alloc(64)`（64 字节）；`let bp: *mut Int = block as *mut Int`。
   - 打印 `alloc=<!block.is_null()> aligned=<(block as Int) % 16 == 0>`（`raw_alloc` 返回 16 字节对齐）。
   - 打印 `zero=<*bp> <*(bp.byte_add(56))>`（刚分配的内存零初始化；56 是第 8 个 Int 的字节偏移）。
   - 调用 `fill(bp, 8, 100)`；打印 `filled=<*bp> <*(bp.byte_add(3 * 8))> <*(bp.byte_add(7 * 8))>`。
   - `let bytes: *mut Bool = block as *mut Bool`；打印 `byte0=<(*bytes).to_int()> byte1=<(*bytes.byte_add(1)).to_int()>`。
     （`*mut Bool` 是 1 字节视图：`(*bytes).to_int()` 读取第一个字节并按该字节的数值转成 Int，`(*bytes.byte_add(1)).to_int()` 读取第二个字节；不是把非零归一化为 1。第 0 个 Int 的值 100 = 0x64 在 little-endian 内存中的字节序列为 `64 00 00 00 00 00 00 00`。）
   - 调用 `raw_free(block, 64)`。
4. `let z = raw_alloc(0)`；打印 `empty_null=<z.is_null()>`。
5. 返回 `0`。

最后不要输出其他内容。布尔按 `true`/`false`，Int 按十进制。

## 提示
- 方法 `ptr.byte_add(n)` 返回偏移 n 字节的同类型指针；对 `*mut Int` 读写作 `*(p.byte_add(k))` / `*(p.byte_add(k)) = v`。
- `p as Int` / `n as *mut Int` 是唯一的指针↔整数转换方式；`0 as *const Int` 是空指针。
- `raw_alloc`/`raw_free`/`addr_of`/`addr_of_mut` 与裸指针类型见 README 4.20 与 tests/run/systems_raw_*.hydro。
- `fill` 里每步偏移 8 字节，因为 `Int` 是 8 字节；`value + i` 直接计算写入值。

## 自测
`hydrogen run main.hydro`，或 `python3 tests/agent_eval/run_agent_eval.py --task unsafe-pointers --solution-dir <包含 main.hydro 的目录>`。
