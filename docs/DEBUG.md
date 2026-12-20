# Hydrogen 调试信息（DWARF）与 gdb 使用

> 状态：**已实现并验证**（2026-12-20，ARM64 Linux 静态 ELF）。
> 范围：`-g`/`--debug` 编译选项、ELF 符号表与 DWARF v4 行号/函数信息、gdb 使用方式、限制。
> 相关：`docs/COMPILER.md`（后端架构）、`docs/SPEC.md`（语言规范）、`tests/tools/dwarf_selftest.py`（验证脚本）。

## 1. 快速开始

```bash
# 构建带调试信息的静态 ELF（默认关闭；-g 与 --debug 等价）
hydrogen build prog.hydro -g -o prog
hydrogen build prog.hydro --debug -o prog

# 直接运行（构建后立即执行，调试信息不影响运行行为）
hydrogen run prog.hydro -g

# 用 gdb 调试
gdb ./prog
```

- `-g` / `--debug` 只对 `hydrogen build` / `hydrogen run` 有意义；默认关闭。
- `--release` 仍是兼容用的无操作选项（原生输出始终为优化机器码）。
- `hydrogen test` 接受 `-g`/`--debug` 但不发射调试信息（测试模式不生成）。
- 仅 **aarch64-linux 静态 ELF**（程序中没有任何 `extern "C"` 声明）会发射调试信息；
  `x86_64-linux` / `x86_64-windows` 目标与动态 FFI ELF 路径会**忽略**该选项（不报错、不发射）。
- 调试信息是纯元数据：**生成的机器码、代码/数据布局与非调试构建逐字节相同**，
  非调试构建本身也保持原有字节输出（无 section header），全部既有 golden 不变。

## 2. 发射内容

### 2.1 ELF 布局

非调试构建（基线，完全不变）：ET_EXEC、2 个 PT_LOAD（R|X 代码段 + R|W 数据段）、
无 section header（`e_shoff = e_shentsize = e_shnum = e_shstrndx = 0`），文件在数据段末尾结束。

`-g` 构建在数据段之后追加 section header 表与 9 个 section（`e_shentsize = 64`、
`e_shnum = 9`、`e_shstrndx = 8`，`e_shoff` 指向文件末尾的 section header 表）：

| 序号 | 名称 | 类型 | 说明 |
|---|---|---|---|
| 0 | （空） | SHT_NULL | 保留项 |
| 1 | `.text` | PROGBITS, ALLOC\|EXEC | 指向已有代码段（`sh_addr = 0x4000b0`、`sh_offset = 0xb0`、`sh_size = 代码字节数`），不复制、不移动 |
| 2 | `.data` | PROGBITS, WRITE\|ALLOC | 指向已有数据段（`sh_addr = 0x410000`、`sh_offset = 0x10000`） |
| 3 | `.symtab` | SYMTAB | 函数符号；`sh_link = .strtab`、`sh_info = 1`、`sh_entsize = 24` |
| 4 | `.strtab` | STRTAB | 符号名 |
| 5 | `.debug_info` | PROGBITS | DWARF v4 编译单元与函数 DIE |
| 6 | `.debug_abbrev` | PROGBITS | 2 个 abbrev（compile_unit / subprogram） |
| 7 | `.debug_line` | PROGBITS | DWARF v4 行号程序（单一序列） |
| 8 | `.shstrtab` | STRTAB | section 名（`e_shstrndx = 8`） |

- 两个 `PT_LOAD` 的 `p_offset/p_vaddr/p_filesz/p_memsz/p_flags/p_align` 完全不变；
  ELF header 除 `e_shoff`、`e_shentsize`、`e_shnum`、`e_shstrndx` 外逐字节不变；
  程序头、代码字节、数据字节逐字节不变。
- 追加的 section 全部位于 PT_LOAD 覆盖范围之外且不带 `SHF_ALLOC`，内核/动态加载器不会映射它们，
  程序运行行为不变。
- 注意 `.text`/`.data` 的 `sh_offset` 指向加载映像中已有的字节（不重复存储），
  其余 section 位于数据段之后。

### 2.2 符号表（`.symtab`/`.strtab`）

- 每个被发射的 H 函数一个 `STB_GLOBAL` / `STT_FUNC` 符号：
  `st_value = 代码虚拟地址`（`codeBase + 函数起始偏移`，`codeBase = 0x4000b0`）、
  `st_size = 函数机器码字节数`、`st_shndx = .text`。
- 符号名：
  - 顶层函数：源码名（如 `main`、`add`）；
  - 方法：`类型名::方法名`（如 `Point::sum`；在 gdb 中引用含 `::` 的符号需加引号，
    例如 `break 'Point::sum'`、`disassemble /s 'Point::sum'`）；
  - lambda：内部标签名（如 `.lambda_3`）。
- 当前 const 声明在访问点内联展开，没有独立的 const 函数符号；`h_const_*` 生成路径
  若未来被使用会以 const 名记录。
- 泛型实例化共用源码名（可能出现同名多条符号）。
- 不含运行时辅助函数（`h_rt_*`、`h_clone_*` 等）、`_start` 与局部标签（v1 范围）。
- `readelf -s prog` 可直接查看。

### 2.3 DWARF（v4）

- 版本：**DWARF v4**，32-bit DWARF，`address_size = 8`；单个编译单元（整个 `.text` 一个 CU）；
  行号表为单一序列（single sequence）。
- `.debug_abbrev`：2 个 abbreviation
  - `DW_TAG_compile_unit`（有 children）；
  - `DW_TAG_subprogram`（无 children）。
- `.debug_info`：
  - CU DIE 属性：`DW_AT_producer`（`Hydrogen (H) native backend`）、
    `DW_AT_language`（`DW_LANG_C99 = 12`，无 H 专用语言码）、
    `DW_AT_name`（主源文件绝对路径）、`DW_AT_comp_dir`（主源文件目录）、
    `DW_AT_low_pc`（代码段起始 `0x4000b0`）、
    `DW_AT_high_pc`（`DW_FORM_data8`，代码字节数偏移）、`DW_AT_stmt_list = 0`。
  - 每个函数一个 `DW_TAG_subprogram` 子 DIE：`DW_AT_name`、`DW_AT_low_pc`、
    `DW_AT_high_pc`（`DW_FORM_data8`，函数字节数偏移）、`DW_AT_decl_file`（行表文件号，1 起）、
    `DW_AT_decl_line`、`DW_AT_decl_column`。
- `.debug_line`（v4）：
  - header：`minimum_instruction_length = 4`、`maximum_operations_per_instruction = 1`、
    `default_is_stmt = 1`、`line_base = -5`、`line_range = 14`、`opcode_base = 13`，
    标准 opcode 长度表与 DWARF v4 规范一致；
  - `include_directories` 为空（目录 0 即 `DW_AT_comp_dir`）；
  - file table：每个源文件一个条目，名称是绝对路径、`dir_index = 0`；
  - 行号程序：`DW_LNE_set_address` 起始地址，随后按地址递增使用
    `DW_LNS_advance_pc` / `DW_LNS_set_file` / `DW_LNS_set_column` /
    `DW_LNS_advance_line` / `DW_LNS_copy`，最后 `DW_LNE_end_sequence`。
- 不使用 `.debug_str`（字符串用 `DW_FORM_string` 内联）；没有 `.debug_aranges`、
  `.debug_frame`/`.eh_frame`、`.debug_ranges`、`.debug_loc`。

## 3. 行号映射规则

- 每条语句开始（`genStmt`）与每个表达式开始（`evalExpr`）记录「当前代码偏移 → (file, line, col)」；
  同一地址只保留最先记录的一条（外层语句/表达式优先）；同一行在后续地址重复时不产生新行
  （上一行已覆盖该地址区间）。
- 函数入口（prologue 之前）映射到 `fn` 声明行；`fn` 的 `DW_AT_decl_line` 与之相同。
- 分支/循环：
  - `if` 条件映射到 `if` 行，分支体各语句映射到各自源行，`else` 体同理；
  - `while` 循环体各语句按源行映射；循环底部条件回边处记录 `while` 语句行，
    因此条件判断（首次与回边）映射到 `while` 行；
  - `for` 循环的自增段记录 `for` 行，回边条件映射到循环头附近；
  - `loop { ... }` 循环体按源行映射，`break`/`continue` 映射到各自语句行。
- 列号：parser 提供的 1-based 列，写入 `DW_AT_decl_column` 与行表 `DW_LNS_set_column`。
- 运行时辅助函数（`h_rt_*`、`_start` 等）**没有**行号；其地址在行表中没有对应行。
- `-g` 不改变任何指令、寄存器分配、栈帧或数据布局：非调试构建字节不变；
  调试构建的加载映像（ELF header 中 4 个 section 字段除外、程序头、代码、数据）
  与非调试构建逐字节相同。

## 4. gdb 使用

```bash
hydrogen build tests/tools/dwarf_fixture.hydro -g -o /tmp/fx
gdb /tmp/fx
```

常用命令：

```text
(gdb) break main                  # 断在 main 第一条语句（函数声明行之后）
(gdb) run
(gdb) bt                          # 回溯（依赖生成的 x29/x30 帧链）
(gdb) list                        # 显示源码（源文件需可读）
(gdb) next                        # 单步，按行号表推进
(gdb) info line tests/tools/dwarf_fixture.hydro:16
(gdb) disassemble /s main         # 反汇编并与源码交错显示
```

批量/脚本方式（`-batch`）：

```bash
gdb -batch -ex 'info line tests/tools/dwarf_fixture.hydro:16' \
           -ex 'disassemble /s main' /tmp/fx
gdb -batch -ex 'break main' -ex run -ex bt -ex next -ex continue /tmp/fx
```

实际输出示例（本机 ARM64，fixture 第 16 行是 `total = total + i`）：

```text
Line 16 of ".../tests/tools/dwarf_fixture.hydro" starts at address 0x40d9c0 <classify+168> and ends at 0x40d9c8 <classify+176>.
Dump of assembler code for function main:
.../tests/tools/dwarf_fixture.hydro:
22	fn main() {
   0x000000000040d83c <+0>:	stp	x29, x30, [sp, #-16]!
   ...
23	    let x = add(2, 3) // @dwarf:main.call
   0x000000000040d850 <+20>:	mov	x0, #0x2
   0x000000000040d854 <+24>:	mov	x1, #0x3
   0x000000000040d858 <+28>:	bl	0x40d8cc <add>
   ...
```

```text
Breakpoint 1 at 0x40d850: file .../tests/tools/dwarf_fixture.hydro, line 23.
Breakpoint 1, main () at .../tests/tools/dwarf_fixture.hydro:23
23	    let x = add(2, 3) // @dwarf:main.call
#0  main () at .../tests/tools/dwarf_fixture.hydro:23
24	    let y = classify(x) // @dwarf:main.classify
dwarf fixture: 10
[Inferior 1 (process ...) exited normally]
```

说明：

- 行表文件表使用**绝对路径**；gdb 的 `info line` 接受绝对路径，也接受可唯一匹配的路径后缀
  （`dwarf_fixture.hydro:16`、`tests/tools/dwarf_fixture.hydro:16` 均可）。
- 源文件内容不嵌入可执行文件；gdb 需要能在原路径（或 `directory`/`set substitute-path`
  指定的路径）读取源码才能 `list` / `disassemble /s` 显示源码。
- 行表使用相对 `DW_AT_comp_dir` 的目录 0 + 绝对文件名；无需设置 `solib-search-path`。
- 没有变量位置信息（见 §5），`info locals`、`print x` 不可用。

`readelf` 交叉检查：

```bash
readelf -h /tmp/fx            # EXEC / AArch64 / 9 section headers / shstrndx 8
readelf -S /tmp/fx            # .text .data .symtab .strtab .debug_info .debug_abbrev .debug_line .shstrtab
readelf -s /tmp/fx            # main/add/classify: FUNC GLOBAL, value=代码地址, size=函数字节数
readelf -l /tmp/fx            # 仍为 2 个 LOAD（PT_LOAD 未变）
readelf --debug-dump=info /tmp/fx
readelf --debug-dump=rawline /tmp/fx
readelf --debug-dump=decodedline /tmp/fx
```

## 5. 限制与未实现

| 项目 | 现状 |
|---|---|
| 目标平台 | **仅 aarch64-linux 静态 ELF**。`x86_64-linux`、`x86_64-windows` 目标暂不发射调试信息（`-g`/`--debug` 被接受但忽略）。 |
| 动态 FFI ELF | 含 `extern "C"` 的程序走动态链接 ELF 路径，**不发射**调试信息（`-g` 被忽略，不报错）。 |
| 测试模式 | `hydrogen test -g` 不发射调试信息。 |
| 变量位置 | **未实现**：不发射 `DW_TAG_variable` / `DW_TAG_formal_parameter`，没有 `DW_AT_location`；`info locals`、`print 变量`、`info args` 不可用。局部变量实际位于寄存器或栈槽（如 `[x29, #-8]`），但未描述。 |
| 类型信息 | **未实现**：无 `DW_TAG_base_type` / 结构体 / 枚举 / 数组 DIE，无 `DW_AT_type`；`ptype` 不可用。 |
| 函数参数 | 未发射形参 DIE（见「变量位置」）。 |
| 词法块/内联 | 无 `DW_TAG_lexical_block`、无内联信息、无模板/泛型参数描述。 |
| 栈展开/CFI | 无 `.debug_frame`/`.eh_frame`/`DW_AT_frame_base`。`bt` 依赖生成的 `x29/x30` 帧链与 gdb 的 AArch64 启发式（实测可用）；被 shrink-wrap 优化掉的函数路径不保证完整回溯。 |
| 调试信息覆盖范围 | 仅 H 函数；运行时辅助函数（`h_rt_*`）与 `_start` 没有行号/函数 DIE。 |
| 编译单元 | 单一 CU、单一函数/行号序列、无 `.debug_aranges`；gdb 通过 CU 的 `low_pc/high_pc` 与行表查找地址（工作正常）。 |
| 可复现性 | 调试版本内嵌主源文件的**绝对路径**（`DW_AT_name`/`DW_AT_comp_dir`/行表），因此在另一目录构建会得到不同字节；**非调试版本仍逐字节可复现**。移动源码树后需 `set substitute-path` 或 `directory`。 |
| 符号名 | 泛型实例化共用源码名；方法使用 `Type::method`；lambda 使用内部标签名（如 `.lambda_3`）；未做源码级签名/模板参数展示。 |
| 崩溃回溯 | `h_rt_panic` 的 panic 输出未集成 gdb 地址→行号解析；没有额外的 crash 符号化工具。 |
| 语言码 | `DW_AT_language` 使用 `DW_LANG_C99`（DWARF 没有 H 语言码），仅用于让调试器接受该 CU。 |
| 体积/性能 | `-g` 只增加编译期元数据记录（标记/函数范围）与输出文件体积；不改变生成的机器码与运行性能。 |

## 6. 验证

- `make test-dwarf` 运行 `tests/tools/dwarf_selftest.py`（新增；不改变 `run_tests` 计数）。
- 自测夹具为 `tests/tools/dwarf_fixture.hydro`（新增，**不放入 `tests/run`**，避免 golden 计数变化）；
  行号通过 `// @dwarf:<name>` 标记注释定位，不硬编码行号。
- 自测内容（当前开发主机上 272 项检查，readelf/gdb 可用时）：
  1. 运行时等价：`-g` 与非 `-g` 二进制输出/退出码一致；`hydrogen run -g` 正常；
     `-g` 与 `--debug` 输出字节一致（确定性）。
  2. 非调试不变量：非 `-g` 构建 `e_shoff/e_shentsize/e_shnum/e_shstrndx == 0`、无 `.debug_*`、
     文件在数据段末尾结束；`-g` 构建的 ELF header（section 字段除外）、程序头、代码、数据
     与非 `-g` 构建逐字节相同。
  3. ELF 结构：`e_shoff/e_shentsize/e_shnum/e_shstrndx`、9 个 section 的名称/顺序/类型/flags/
     地址/偏移/链接、`.symtab` 的 `STT_FUNC` 符号（名字/地址/大小/.text 索引）、
     section header 表恰好结束于 EOF。
  4. 自包含 DWARF v4 解析（不依赖第三方 Python 包）：`.debug_abbrev`/`.debug_info`/`.debug_line`
     的 CU DIE、subprogram DIE、文件表与行号程序；每个 `@dwarf:` 标记行必须映射到所在函数
     地址范围内；函数入口映射到声明行；while 条件/循环体/自增行按源码顺序映射；
     if 条件先于分支体。
  5. 外部工具（未安装时 SKIP）：`readelf -h/-S/-s/-l` 与 `--debug-dump=info,rawline,decodedline`；
     `gdb -batch -ex 'info line <file>:<line>' -ex 'disassemble /s main'`；
     `gdb -batch -ex 'break main' -ex run -ex bt -ex next -ex 'info line *$pc' -ex continue`。
  6. 范围限制：动态 FFI ELF + `-g`、`hydrogen test -g` 均不产生 `.debug_*`（环境无法构建时 SKIP）。
- `tests/release_check.py` 的本地步骤新增 `dwarf-selftest`（`--list` 共 13 项，此前 12 项，
  含 `build`）；`--full` 步骤不变。
- 回归基线（本次验证）：干净重建 0 warning；`run_tests` 594/0；`native_diff --write-report`
  385/385；x64 套件 251/0；`x64_corpus_audit` 194 = 182/12；`stability_smoke` 44；
  `fmt --check --quiet` 通过；`make test-dwarf` 272/0；`tests/run_sanitizers.sh` 通过。

## 7. 实现位置

| 文件 | 内容 |
|---|---|
| `src/arm64.hpp` | `a64::Asm` 调试元数据：`debugInfo`、`debugMainFile`/`debugCompDir`、`debugFiles`、`DebugLineMark`/`DebugFunction`、`debugFileIndex()`、`markLine()`、`recordDebugFunction()`、`appendDebugSections()` 声明 |
| `src/arm64.cpp` | `markLine`/`recordDebugFunction`（仅记录元数据）；`appendDebugSections()` 生成 `.symtab`/`.strtab`/`.debug_abbrev`/`.debug_info`/`.debug_line`/`.shstrtab` 与 section header 表；`buildElf()` 仅在 `debugInfo` 为真时调用（非调试路径逐字节不变）；`buildDynamicElf()` 不变 |
| `src/native_codegen.hpp` | `generate(bool testMode, bool debug)`；`debugInfo_`、`markLoc()`、`recordDebugFunction()` 辅助声明 |
| `src/native_codegen.cpp` | `generate()` 在静态路径启用调试元数据并设置 CU 文件/目录；`genStmt`/`evalExpr` 记录行标记；`emitFunction`/`emitMethod`/`emitConstFn`/`emitLambdaBody` 记录函数入口/声明行/范围；`emitWhileGeneric` 与 `evalFor` 在回边/自增处记录循环行 |
| `src/main.cpp` | `parseBuildFlag()` 接受 `-g`（与 `--debug` 等价）；`compileToNative(..., bool debug)` 透传；`buildFile()` 传入 `opts.debug`；`NativeCodegen::generate(testMode, debug)`；帮助文本更新 |
| `Makefile` | 末尾追加 `test-dwarf` 目标（仅追加） |
| `tests/tools/dwarf_selftest.py` | 新增自测（ELF/DWARF 自解析 + readelf/gdb 交叉检查） |
| `tests/tools/dwarf_fixture.hydro` | 新增自测夹具（不在 `tests/run`） |
| `tests/release_check.py` | 本地步骤新增一行 `dwarf-selftest` |

扩展点（后续做变量位置时）：在 `Asm` 增加变量/位置记录（如 `DebugVar { name, file, line,
col, frameOffset/register }`），在 `NativeCodegen` 声明/赋值处记录当前槽位，DWARF 增加
`DW_TAG_variable`/`DW_TAG_formal_parameter` + `DW_AT_location`（`DW_OP_fbreg` 或 loclist），
以及 `DW_TAG_base_type` 与 `DW_AT_type`。

## 8. 后续工作

- 变量位置与类型信息（`DW_AT_location`、`DW_TAG_base_type`、结构体/枚举/数组 DIE、形参 DIE）。
- `x86_64-linux`（DWARF）与 `x86_64-windows`（CodeView/PDB 或 DWARF）调试信息。
- 动态 FFI ELF 的调试信息（当前动态布局无 section header）。
- 相对路径/可复现的 `DW_AT_comp_dir`、`.debug_aranges`、`.eh_frame`/CFI、`.debug_str`。
- gdb 集成/远程验证（真实主机 CI 中的调试会话）、崩溃地址符号化。
