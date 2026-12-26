# Hydrogen (H) 1.4.3 发布说明

**发布日期**：2026-12-27 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF
**里程碑**：2.0 M2 自举达成——H 编写的原生编译器 `hc` **stage0→stage1→stage2→stage3 自编译逐字节一致**；补齐 Float、运行时 I/O 内建与值堆 GC。

## 亮点

1. **完整自编译链（aarch64-linux）**
   - `./build/hydrogen build selfhost/src/hc.hydro -o /tmp/hc_h`（C++ stage0）→ `hc_h selfhost/src/hc.hydro -o hc_h1` → `hc_h1 selfhost/src/hc.hydro -o hc_h2` → `hc_h2 selfhost/src/hc.hydro -o hc_h3`。
   - 实测 `hc_h1 == hc_h2 == hc_h3`，均为 **1,852,743 字节、mode 755、sha256 `9f98899f0762f489c47f6093e01a84c7bf5dfeaedcd28d836e5147adccfa8336`**；stage1 约 2.8s，stage2/3 各约 27.4s，最大 RSS≈297 MiB。
   - stage1/2/3 均可编译 `examples/hello.hydro`、GC 夹具与 `parse_dump.hydro`，运行输出与参考/金标一致。
2. **Float 类型与数值转换**
   - Float 类型/字面量（编译期精确 IEEE 位）/8 字节槽/局部/参数/返回/字段/数组/枚举/Option/Result/指针；`+ - * / %`（fmod 精确参考）、一元 `-`、IEEE 比较/复合赋值；聚合（数组/struct/enum/Option/Result）`==`/`!=` 结构相等。
   - 参考精确 `%.15g` 格式化（15 位有效数字、round-half-to-even、科学计数条件、去尾零、inf/nan/-0；324 随机位型 + 120 随机字面量验证）；`to_int`（截断/非有限/越界参考 panic 文本）、`to_float`、`int`/`float`/`str`、`abs`/`min`/`max`/`sqrt`/`floor`/`ceil`/`round`/`pow`（整数/0.5 指数）；`String.parse_int`/`parse_float`（精确十进制大整数舍入、十六进制、inf/nan、None/panic 文本）；`panic(String)`。
3. **运行时 I/O 内建与 `filled_array`**
   - `args()`（真实 argv 含 argv0）、`env(name)`（Option<String>）、`read_file`（二进制/NUL/大文件/目录/缺失错误文本）、`write_file`（`Result<Unit,String>`，0666/umask，支持 Unit payload）、`exec`（PATH 查找/绝对路径/argv/stderr+env 继承/捕获 stdout/退出码/信号错误文本）、`filled_array(value, count)`（泛型深拷贝；负数 panic）。
   - syscall-only（openat/close/read/write/pipe2/dup3/clone/execve/wait4/exit_group），无 libc；嵌入 H 运行时辅助源 `hc_runtime_src.hydro`（12 行/34.3 KB）。
4. **值堆 GC**
   - 256 MiB 固定托管值堆 + 16 MiB 位图/元数据 + 64 MiB 标记栈；16 字节块头（用户指针 chunk+16；String 数据 chunk+24，length 仍在 `[ptr-8]`）；保守标记-清扫（栈 `[SP, initial SP)` + 寄存器现场，内部指针定位含块，不移动）；大小类空闲链表（≤4KiB 精确 16B 类、4KiB 桶到 16MiB、>16MiB 首适配）+ 相邻空闲合并 + 大块切分；阈值 8MiB→`max(8MiB, 2*live)`；活集溢出才 panic OOM 101。
   - `raw_alloc`/`raw_free` 独立 mmap 区域不扫描/不移动/不回收；插桩见 138 次回收、最大活集≈50.4MB。

## 验证摘要（2026-12-27，aarch64-linux，stage0 `build/hydrogen` 1.2.0）

| 检查 | 结果 |
|---|---|
| `python3 tests/selfhost/run_hc_checks.py` | **514 passed / 0 failed**（95 根夹具 + 9 helper + 2 examples） |
| `hydrogen fmt --check selfhost/src tests/selfhost/hc` | **125 files** 通过 |
| `python3 tests/run_tests.py` | **618 passed / 0 failed** |
| `python3 tests/tools_cli/run_tooling_tests.py` | **46 passed / 0 failed** |
| M1 全语料 | **975/975**（lexer 21/21、parser 4/4、AST 4/4、check 330+975） |
| 自编译链 | `hc_v1==hc_v2==hc_v3` sha256 `9f98899f…`；1,852,743 B |

新增夹具：`float_basic`、`float_aggregates`、`float_parse`、`float_toint_nonfinite_panic`、`float_toint_range_panic`、`float_int_invalid_panic`、`float_string_invalid_panic`；`io_args_env`、`io_files`、`io_exec`、`filled_array`、`filled_array_negative_panic`；`gc_stress_alloc`、`gc_roots`、`gc_raw_alloc`（含 `.args`/`.env` sidecar 支持）。

## 已知限制

- GC 为保守标记-清扫（可能误保留栈/载荷中的指针样式字），256 MiB 固定堆无压缩/扩容，碎片可能提前耗尽；单线程/8 字节栈槽/hc ABI 假设；`raw_alloc` 区域不作为根且其中仅存 H 值不保活；`read_line`/`assert` 仍未实现。
- `hc` 语言面仍为自举子集：无 >8 参数、impl 方法/`self`、泛型/trait、闭包、Map/Set、type alias、FFI、线程/原子/同步；无 `format()`/`sin/cos/tan/log/exp`/任意分数 `pow`/顶层 Float 常量/PI/Float 字面量模式/十六进制 parse_float >13 位/聚合排序与整体打印；指针布局为 8 字节槽非参考 repr(C)/packed，无 size_of/align_of/offset_of/repr；import 循环拒绝（参考容忍）。
- M2 全量门禁（stage2/3 跑全语料与套件）、1.5.0、x86_64/Windows 移植与 M3 2.0 语言增量尚未完成；预编译二进制仍为 C++ 参考编译器。

## 发布结果（已验证）

- **发布提交/tag**：commit `dd19a32` / tag `v1.4.3`。
- **GitHub Actions**：run [52017445379](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52017445379) **2m16s 全部成功**（双平台参考编译器构建、prepack 校验、npm publish、GitHub Release 创建）；selfhost-checks run [52017438717](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52017438717) **success**（M1 全语料差分 + M2 hc 514 项）。
- **npm**：`@xiaxia212/hydrogen@1.4.3`，`dist-tags.latest = 1.4.3`，带 SLSA provenance（gitHead `dd19a32c26c8a254da07739df6bf226344739c59`）；版本列表包含 1.4.3。
- **GitHub Release**：`v1.4.3`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.3），资产 `xiaxia212-hydrogen-1.4.3.tgz`。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm143 @xiaxia212/hydrogen@1.4.3` → `hydrogen version`=`Hydrogen (H) 1.4.3`，`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地构建回归**：`/tmp/hbuild143/hydrogen`：`tests/run_tests.py` **618/618**、`tests/tools_cli/run_tooling_tests.py` **46/46**。
