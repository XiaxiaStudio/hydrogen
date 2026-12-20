# Hydrogen 0.x → 1.0 迁移说明

## 1.0 → 1.1：源文件扩展名 `.hydro`

1.1.0 起源文件扩展名由 `.hy` 改为 **`.hydro`**（1.0.0 的 `.hy` 不再被接受）：

- 把所有 `.hy` 源文件改名为 `.hydro`（含平台门控模块 `*.linux.hy`/`*.windows.hy` → `*.linux.hydro`/`*.windows.hydro`）。
- `import "x"` 省略扩展名时自动解析为 `x.hydro`，无需改动；显式写了 `.hy` 的 import 需改为 `.hydro`。
- `hydrogen.toml` 的 `entry` 缺省改为 `src/main.hydro`；若有显式 `entry = "src/main.hy"` 请同步改名。
- 语言语义、H 内部 ABI、ELF64/PE32+ 产物格式与运行时行为不变。详见 [RELEASE_NOTES_1.1.0.md](RELEASE_NOTES_1.1.0.md)。



> 读者：从 0.1–0.4（或 0.5.0-dev 早期快照）迁移到 1.0.0 的 H 用户。
> 1.0 尚在预发布验证中；本文件随实现同步，发布前以 `docs/CHANGELOG.md` 的 1.0.0 条目与 `docs/SPEC.md` 为准。

## 1. 一句话总结

1.0 在 0.4 的语言/标准库/工具链基础上做了三件大事，**旧 H 代码绝大多数可直接重新编译**：

1. **C++ 后端彻底移除，原生后端成为唯一后端**，默认目标为当前主机（`aarch64-linux` / `x86_64-linux`），并新增 `x86_64-windows`（PE64）目标。
2. **语言与标准库补齐**：`dyn Trait`、关联类型与泛型 trait 方法、`Iterator<T>` 协议、`Box<T>`/递归类型、Int 范围/结构体/数组模式、同步原语 `Mutex`/`RwLock`/`Condvar`/`Once`、`Set<T>`、`unsafe`/裸指针/`volatile`/布局 `repr`/原子与 `Ordering`/`fence`、异步 FFI（动态 ELF）与游戏/音频纯 H 库。
3. **工具链与验证**：`hydrogen check`/`test`/`lsp` 增强、跨目标审计、冻结 golden、sanitizer/fuzz、Windows 远程夹具。

## 2. 构建、CLI 与产物

| 项目 | 旧行为（0.4 及更早） | 1.0 行为 | 迁移动作 |
|---|---|---|---|
| 后端选择 | `--backend=cpp`（C++ 后端）或 `native` | 仅原生后端；`--backend` 只接受 `native` | 移除 `--backend=cpp` 及依赖 C++ 后端产物的脚本 |
| C++ 发射 | `--emit-cpp` / 生成 C++ 源码后调用 C++ 编译器 | 已移除 | 删除相关脚本；直接用 `hydrogen build` |
| 构建依赖 | 需要 C++ 编译器参与生成 C++ 代码 | 编译 H 程序不需要 C/C++ 编译器；只有 FFI 动态链接（`extern "C"`）需要目标平台动态加载器与库 | 纯 H 程序可直接用静态 ELF/PE |
| 默认产物 | ARM64 Linux ELF | 主机默认目标：ARM64 Linux 静态 ELF、x86-64 Linux 静态 ELF（无 FFI 时）；Windows 目标输出 `.exe` | 显式需要其他目标时用 `--target=x86_64-linux` / `--target=x86_64-windows` |
| 运行时 | 构建期嵌入 `runtime/h_runtime.hpp` | 编译器按程序所需发射纯机器码运行时模块 | 不再需要 `runtime/` 目录 |
| `hydrogen test` | 无内建 test 模式 | 原生 test 模式：每个 `test` 块在 worker 线程运行，失败/panic 捕获为 `FAILED: msg` 后继续 | 移除自定义测试脚本，改用 `test` 块（或保留外部脚本） |
| `hydrogen check` | 仅语法/类型检查 | 完整前端检查，不生成产物 | 可直接用于 CI 预检 |
| 包/项目 | 无 | `hydrogen.toml`、`hydrogen.lock`、路径/git 依赖、`new`/`init` | 需要包管理时迁移到 `hydrogen.toml` |

## 3. 语言兼容性要点

### 3.1 仍兼容的旧代码

- 函数、结构体、枚举、trait、`impl`、泛型、闭包、`match`（含 guard 与 `or` 模式）、`if let`/`while let`、`?`/`Option`/`Result`、`Array`/`String`/`Map`、JSON、IO、线程/Channel、TCP/DNS、FFI 的既有语法/语义保持不变。
- 0.4 的静态可执行文件布局、退出码与大多数输出保持不变（跨目标 golden 302→… 已逐字节比对，见 `tests/native_diff_report.md`）。

### 3.2 需要检查的变化

1. **`match` 必须穷尽**（0.5.0-dev 起）：没有 `_` 兜底且未覆盖所有值时编译失败。旧代码若依赖默认分支，补 `_ => ...`。
   - Int 范围模式按有符号 64 位区间精确判定；结构体模式按字段矩阵判定；数组模式按长度+元素判定（固定长度/rest；`[..]`/`[..name]` 不可反驳；有限长度展开超过 512 保守判非穷尽）。
   - 新诊断会报不可达 arm、重复绑定、多个 `..`、非数组 scrutinee 等；按错误信息修正模式即可。
2. **新增保留/前导内建类型名**（不能再用作用户类型名，或用用户定义遮蔽的规则不同）：
   - `Box<T>`（用户可显式声明 `struct Box<T>` 遮蔽内建 `Box`，遮蔽后同文件不能再用内建 `Box` 递归）；
   - `Iterator<T>`、`IterPair`、`Indexed`、`Set<T>`、`Ordering`；
   - 同步原语句柄 `Mutex`/`MutexGuard`/`RwLock`/`RwReadGuard`/`RwWriteGuard`/`Condvar`/`Once`；
   - 原子 `AtomicBool`/`AtomicU8`/`AtomicU16`/`AtomicU32`/`AtomicU64`/`AtomicUsize`；
   - `Ordering` 为**保留名**：旧代码若定义了 `enum Ordering { ... }` 等会被拒绝，需改名为其他名字（如 `Rank`）。
3. **新增上下文关键字**：`unsafe`、`as`、`*const`/`*mut` 中的 `mut`、属性 `#`（`#[repr(...)]`/`#[panic_handler]`/`#[global_allocator]` 等）。它们按上下文解析，旧代码把 `as`/`unsafe`/`mut` 当普通标识符在大多数位置仍可用；如遇歧义按报错加括号/改名。
4. **新内建函数/方法名**：`len`/`is_empty` 等扩展到了新类型，`String`/`Array`/`Map` 方法表扩充；用户定义的同名自由函数/方法仍按作用域优先规则解析（trait/固有 impl 优先于内建方法）。
5. **`unsafe` 安全边界**：裸指针解引用/算术/volatile/调用 `unsafe fn` 必须在 `unsafe { ... }` 或 `unsafe fn` 中；旧代码没有裸指针用法时不受影响。
6. **值与句柄语义**：`Box<T>`、`Array`/`Map`/`Set`/结构体/`Option`/`Result`/闭包捕获为值语义（赋值/传参/返回深克隆）；`Mutex`/`RwLock`/`Condvar`/`Once`/`Atomic*`/`Channel`/`JoinHandle`/迭代器句柄复制共享堆单元。若旧代码把 `Array` 当引用别名使用（旧版本也是值语义，但 x64 0.5 早期曾对聚合实参克隆有 O(n²) 问题），1.0 已修复为共享实参（不复制），行为与 ARM64 一致。

## 4. 标准库/运行时行为

- **Map / Set**：线性扫描实现、保持插入顺序；`Set<T>` 为新增集合（`insert`/`remove`/`contains`/`len`/`is_empty`/`clear`/`values`/`iter`/`into_iter`）；`Set([...])` 格式化；无序集合相等。`Set` 元素必须结构相等且可深克隆；`Function`/`Iterator`/`Channel`/句柄/原子等被拒绝。大规模数据建议关注 `Map`/`Set` 的 O(n) 查找（哈希优化属 1.x）。
- **bump 分配**：运行时堆（字符串/数组/Map/Set/Box/线程栈/同步单元/迭代器节点等）来自 bump 分配器，**不回收**；长期运行/频繁分配的程序需注意内存占用（与 0.4 相同）。1.0 增加 `#[global_allocator]` 钩子与 `raw_alloc`/`raw_free` 供自定义分配器使用（见 SPEC §14）。
- **panic 文本**：默认 `panic: <msg>` + 退出码 101（test 模式捕获为 `FAILED: msg`）；同步原语/原子的部分 panic 文本已稳定并写入 SPEC §8/§14.5；不要依赖未文档化的内部消息。`#[panic_handler]` 可完全接管 panic 输出/退出。
- **Float 格式化/数学**：最短往返/格式化与 0.4 一致；x64 与 ARM64 位精确一致（`tests/tools/x64_math_test.cpp`）。

## 5. 平台与后端的差异（迁移前必读）

- **ARM64 Linux（Tier 1）**：完整语言面、运行时、FFI、同步/原子、系统编程切片、游戏无头/音频库。
- **x86-64 Linux**：全语言面完成（数组模式、`Set<T>`、系统钩子 `#[panic_handler]`/`#[global_allocator]`/`raw_alloc`、同步原语、`Iterator<T>`、关联类型/泛型 trait 方法、`Box<T>`/`dyn Trait`、Int 范围/结构体/数组模式、`unsafe`/指针/`volatile`/`repr`/原子与 `Ordering`、FFI/动态 ELF、调用约定 ABI 别名 + `#[link_name]`）；`docs/X64_BACKEND.md` §14–§24。纯 H L1 标准库模块 `stdlib/{regex,datetime,log,httpc}.hydro` 已提供（`docs/STDLIB.md`）。
  - FFI ABI：SysV AMD64，支持 >6 整数/>8 Float 栈参数（优于 ARM64 的 >8 拒绝）。
- **x86-64 Windows（PE64）**：
  - W0–W5 已实现并在真实 Windows 验证（PE64 生成/元数据/栈 8 MiB、args/stdin/env/文件/时间/exec、线程/TLS/Channel/JoinHandle/worker panic 捕获/test 模式、Winsock 网络、`extern "C"` FFI 动态加载 DLL、W5 User32/GDI32/WinMM 图形音频 + 三示例无头 golden；真实 Windows 768 项 + x64 173/173 可运行夹具 + games Windows 51）；真实窗口/音频的交互桌面人工验证 pending 用户确认（SSH Session 0 下 API 成功但不可见/不可听，见 `docs/GAME_DEV.md` §14.5）。
  - 未实现的 Windows 特性在编译期给出清晰 `... x86_64-windows target yet` 诊断，不生成半成品。
  - Windows 默认 PE 栈保留已提升到 **8 MiB**（避免 0.5 早期 1 MiB 栈在深递归时 `STATUS_STACK_OVERFLOW`）；如程序需要更深栈，需在系统层面/自定义入口调整（或避免超深递归）。
- **FFI 动态 ELF（Linux x64/ARM64）**：
  - 仅主线程 FFI；不运行 `__libc_start_main`/atexit/stdio flush；不支持 C `float`/`long double`/`__int128`/结构体按值/回调/可变参数 `AL`；非 PIE；`.dynsym` 仅函数导入（0.4 以来边界，1.0 未变）。
  - `--link` 的 DSO 需目标机可加载；WSL `docker-desktop` 等无 glibc 的最小环境无法运行动态 FFI 夹具（静态 H 程序可运行）。
- **数组模式 / `Set<T>` / 系统编程切片与钩子** 已在 ARM64 与 x86-64 Linux 完成；Windows 目标支持 unsafe/裸指针/volatile/布局/repr（W5），原子/同步原语/数组模式/Set/系统钩子仍以清晰诊断拒绝。

## 6. 工具链

- **LSP**：成员补全（`.`）、模式绑定/结构体字段/枚举变体/`Type::`/`Self::` 补全、嵌套 `documentSymbol`、跨导入文件顶层符号与作用域内局部 `rename`/`prepareRename`（不支持字段/方法/变体重命名）；见 `docs/LSP.md`。
- **fmt**：新语法（`#[repr]`、`*const`/`*mut`、`as`、`unsafe`、数组模式、`Set` 字面量、原子/同步）已格式化幂等；旧代码 `hydrogen fmt` 结果与 0.4 基本一致。
- **包/测试**：`hydrogen test` 使用 `test` 块；`hydrogen.lock` 版本固定；`tests/` 运行器仅供开发，不构成语言 API。

## 7. 已知不兼容/已移除项清单

- 移除 C++ 后端（`src/codegen.*`、`runtime/h_runtime.hpp`、`--emit-cpp`、`--backend=cpp`）。
- 0.5.0-dev 期间曾移除 `tests/x64/unsupported/tcp.*`（网络已支持，不再是 unsupported 负例）。
- ARM64 FFI >8 参数仍拒绝（文档/测试明确）；x64 支持。
- Windows 目标已支持线程/Channel/FFI/网络/图形音频（W0–W5）；原子/同步原语/数组模式/Set/系统钩子仍不支持（诊断拒绝）。
- 自举（用 H 重写编译器）**不纳入 1.0**（决策门，1.x；见 `docs/1.0_PLAN.md` §7）。
- 1.0 仍不包含：`impl Trait`、运算符重载、async/await、用户自定义 `Iterator`/`IntoIterator` trait、泛型 trait 参数/where/supertrait、关联类型默认值、内联汇编/naked/freestanding；调试信息仅 ARM64 静态 ELF `-g` DWARF 行表/符号（无变量/类型信息、x64/Windows 暂无；见 `docs/DEBUG.md`）。

## 8. 迁移检查清单

- [ ] 移除 `--backend=cpp`/`--emit-cpp` 调用；`hydrogen build`/`run` 直接使用默认原生后端。
- [ ] 检查保留/内建类型名冲突（尤其 `Ordering`、`Set`、`Box`、同步/原子类型名）。
- [ ] 为不穷尽的 `match` 补 `_` 兜底或穷尽分支（数组模式注意 `[..]`/catch-all）。
- [ ] 若使用裸指针/volatile/布局/原子：确认代码在 `unsafe` 边界内，且符合文档化的 UB/别名/对齐契约（无运行时检查）。
- [ ] 重新编译并运行 `hydrogen check`、`hydrogen fmt --check`、测试块；对照 `docs/SPEC.md` 更新后的 panic/诊断文本。
- [ ] 使用 FFI 动态库的程序确认目标机有对应 loader/DSO；Windows 目标确认所需特性已由 W0–W5 覆盖（原子/同步原语/数组模式/Set/系统钩子除外）。
- [ ] 长运行程序评估 bump 分配内存占用；如需自定义分配器使用 `#[global_allocator]` 钩子（SPEC §14）。
