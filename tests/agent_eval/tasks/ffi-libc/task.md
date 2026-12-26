# 任务：FFI——调用 libc/libm 的 extern "C" 函数（ffi-libc）

## 目标
使用 H 的 C FFI：用 `extern "C" fn ...;` 声明并调用系统 C 库函数（`strlen`、`cos`、`atoi`），理解 `String` 作为 C 字符串（`char*`）传入（UTF-8 字节）、Float 的 `double` ABI、Int 返回值。

## 约束
- 不读取 stdin/args/环境变量/文件；不需要也不允许编译任何 C 代码或自带 `.so`。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令（运行器会自动加上这些 flags）：
  `hydrogen run main.hydro --include string.h --include math.h --include stdlib.h`
  （H 的 FFI 要求至少一个头文件；头文件用于推断/校验 C 原型与 ABI。）
- 评测环境要求系统存在 `/usr/include/{string.h,math.h,stdlib.h}`；缺少时该任务会被**跳过**（不算失败）。
- 评测会逐字节比对 stdout，退出码必须为 0。
- 仅使用 `extern "C"` 声明；本题只调用 `libc`/`libm`（自动链接），不需要 `--link`。

## 需要声明并调用的函数
```hydrogen
extern "C" fn strlen(s: String) -> Int;
extern "C" fn cos(x: Float) -> Float;
extern "C" fn atoi(s: String) -> Int;
```
（`atoi` 在 `stdlib.h` 中；如果头文件原型是 `int atoi(const char*)`，H 会按 `s32` 处理并在转换到 `Int` 时正确扩展符号。）

## 输出规格（按顺序）
1. 打印 `bytes=<strlen("héllo")>`。
   注意：`héllo` 的 UTF-8 编码中 `é` 占 2 字节，所以 `strlen` 按 C 字符串字节数返回（不是字符数）。源码直接写 UTF-8 字面量即可。
2. 打印 `cos0=<(cos(0.0) * 1000.0).to_int()> cospi=<(cos(PI) * 1000.0).to_int()>`。
   `PI` 是 H 内建 Float 常量；`cos(0.0)` 为 1.0，`cos(PI)` 为 -1.0（浮点误差在乘 1000 取整后被吸收）。
3. 打印 `atoi=<atoi("42")> <atoi("-7")>`。
4. 返回 `0`。

## 提示
- 含 `extern` 声明的程序会由原生后端生成**动态链接 ELF**（链接 libc/libm），而普通程序是静态自包含 ELF；无需手工编译 C 代码。
- `extern "C" fn` 的参数/返回支持 `Int`/`Float`/`Bool`/`String`（`String` 传 `const char*`，指向 NUL 结尾的 UTF-8 缓冲）。
- 不包含任何头文件时编译器会报错 `extern function '...' requires at least one header`，所以本地运行时请加上 `--include`。
- C 的 `int`（32 位）与 H 的 `Int`（64 位）由 ABI 映射处理；`atoi("42")` 应得到 42，`atoi("-7")` 应得到 -7。

## 自测
`hydrogen run main.hydro --include string.h --include math.h --include stdlib.h`，或
`python3 tests/agent_eval/run_agent_eval.py --task ffi-libc --solution-dir <包含 main.hydro 的目录>`（运行器会在缺少 C 头文件时跳过）。
