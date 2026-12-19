# Hydrogen PE32+ (x86-64 Windows) 映像写出器：设计契约、ABI 假设与验证

> 状态：独立基础件（feature 分支 `feat/pe64-writer`）。**尚未**接入编译器、`Makefile`、
> `--target` 或 x64 代码生成；`src/x64*`、运行时、测试框架与本文件之外的任何文件均未改动。
> 对应实现：`src/pe64.hpp` / `src/pe64.cpp`；自测：`tests/tools/pe64_selftest.cpp` +
> `tests/tools/pe64_selftest.py` + `tests/tools/pe64_selftest.ref`。
> 验证环境：x86-64 Linux 主机（g++ 14.2、Python 3.13、file 5.46）；本机**没有** Windows/Wine、
> w64-mingw32 工具链或支持 `pei-x86-64` 的 objdump/llvm-readobj，结构级验证在 Linux 上完成。
> **2026-12-19 更新**：已通过 SSH 在真实 Windows 主机（`win`，OpenSSH Server + PowerShell 5.1，
> `Microsoft Windows [版本 10.0.26300.9818]`）上实测运行本写入器生成的 PE64：
> `minimal.exe`（入口返回，退出码 0）与 `tests/tools/pe64_run_smoke.cpp` 生成的 hello
> （导入 KERNEL32 `GetStdHandle`/`WriteFile`/`ExitProcess`，stdout 输出
> `Hello from PE64 on Windows!`，退出码 7）。导入目录/IAT/`FF 25` stub、Win64 入口栈对齐与
> 退出码在真实 Windows 加载器下工作；重定位（非首选基址/ASLR）、TEB/PEB、更多系统 DLL 与
> DLL 导出校验仍未实测（见 §5、§6）。远程传输协议与 `--transport-test` 见
> [CROSS_PLATFORM.md](CROSS_PLATFORM.md) §6。

## 1. 范围与结论

`pe64` 是一个自包含、无外部依赖、确定性的 PE32+（64 位 Windows）**EXE** 映像写出器。它把
调用方准备好的节字节、DLL 导入列表与 DIR64 重定位位置组装为完整 PE 文件：DOS 头/桩、
PE/COFF 头、OptionalHeader64、节表、原始节内容、`.idata`（导入目录/ILT/IAT/Hint-Name/DLL 名）、
`.reloc`（DIR64 基址重定位块）。它不编码指令、不解析 `.lib/.def`、不运行 Windows 加载器，
也不依赖 libc 之外的任何东西（编译器本身仍是 C++20 程序）。

设计优先级：**正确性/确定性/可验证 > 功能广度**；所有调用方可见的错误都是带 `pe64: ` 前缀的
`std::invalid_argument`；任何错误路径都不会产出半成品文件。

已实现的能力（均有自测覆盖）：

| 能力 | 说明 |
|---|---|
| PE32+ EXE 头 | MZ DOS 头 + 标准 DOS 桩（`e_lfanew=0x80`）；`PE\0\0`；COFF `Machine=0x8664`、`EXECUTABLE_IMAGE|LARGE_ADDRESS_AWARE`（无重定位时加 `RELOCS_STRIPPED`）；240 字节 OptionalHeader64，`NumberOfRvaAndSizes=16`。 |
| 节 | 调用方注册的节（惯例 `.text` RX、`.rdata` R、`.data` RW、`addBss(".bss", n)` 仅虚拟）按注册顺序排列，其后追加生成的 `.idata`、`.reloc`；SectionAlignment/FileAlignment 对齐、零填充、`.bss` 的 `VirtualSize>SizeOfRawData`（`SizeOfRawData=0`、`PointerToRawData=0`）。 |
| 导入 | 多 DLL；按名导入（Hint=0）；IDT + 全部 ILT + 连续且 8 字节对齐的全部 IAT + 偶数对齐的 Hint/Name + DLL 名；每表以 0 结尾；DLL 名大小写不敏感合并、函数名精确去重，保留首次注册顺序。`DataDirectory[1]`、`[12]`。 |
| 导入桩 | `makeImportStub(stubRva, iatRva)` / `Layout::importStub(...)` 生成 6 字节 `FF 25 rel32`（`jmp qword ptr [rip+disp]`，rel32 指向 IAT 槽）。 |
| 基址重定位 | `addReloc(section, offset)` / `addRelocRva(rva)` 声明 8 字节对齐的 DIR64 字段；`.reloc` 按 4 KiB 页分块，块内偏移升序，奇数项用 `IMAGE_REL_BASED_ABSOLUTE` 补 4 字节对齐；`DataDirectory[5]`。无重定位时不生成 `.reloc`，自动清 `DYNAMIC_BASE|HIGH_ENTROPY_VA`。 |
| 布局辅助 | `plan()` 在代码发射前/后返回全部 RVA/尺寸/导入槽；`sectionData()` 原地补丁；`Layout::preferredVa(rva)` = ImageBase+RVA；`ripRelativeDisplacement(nextRva, targetRva)` 带范围检查的 rel32 计算。 |
| 校验 | 选项/对齐、节名（≤8、保留名、重复、NUL）、空节、虚拟/原始尺寸、`.bss` 标志一致性、导入名（≤255/≤1023、NUL、空）、入口位于代码节已初始化字节、重定位位置必须在调用方节的已初始化字节内且 8 字节对齐、重复重定位、32 位 RVA/文件偏移/SizeOfImage/ImageBase 溢出、节数超过头部空间等。 |

## 2. Windows 目标契约与 ABI 假设

写出器与 ABI 无关：它只决定映像布局与表项，不约束寄存器和调用约定。未来接入时须先定下
下面两点（建议按"**H 内部约定 + Win32 边界适配**"推进）。

### 2.1 Windows x64（MS ABI）要点

- 整数/指针参数：`RCX, RDX, R8, R9`；浮点参数：`XMM0..XMM3`（按类别独立计数）；其余走栈。
- 调用者必须在 `call` 前为被调用者预留 **32 字节 shadow space**（4 个寄存器参数的主空间），
  并保证 `call` 前 `RSP % 16 == 0`（入口 `RSP % 16 == 8`）；**没有 red zone**。
- 返回值：整数/指针 `RAX`，浮点 `XMM0`。
- 被调用者保存（callee-saved）：`RBX, RBP, RDI, RSI, RSP, R12..R15` 与 `XMM6..XMM15`；
  易失（caller-saved）：`RAX, RCX, RDX, R8..R11, XMM0..XMM5`。
- 非叶子函数若使用栈且需要异常/栈回溯，必须有 `.pdata`/UNWIND_INFO；本写出器暂不生成。
- 栈探测：超过一页的栈帧需要探测保护页；本写出器不处理。

### 2.2 H 在 Linux x64 上的内部约定（`src/x64*` 现状，供对照）

- 整数/指针参数：`RDI, RSI, RDX, RCX, R8, R9`；浮点参数：`XMM0..XMM7`（独立计数）；
  闭包环境指针：`R10`；返回值：`RAX` / `XMM0`。
- 超出寄存器数量的参数经调用者预留的 16 字节槽从栈传递；`call` 前 `RSP % 16 == 0`。
- 被调用者保存：`RBX, RBP, R12..R15`；其余（含 `RDI/RSI/RCX/RDX/R8..R11/XMM0..15`）易失。
- 运行时通过 `syscall`（Linux ABI）访问内核，不用 libc。

### 2.3 建议的 Windows 目标契约（待代码生成阶段确认）

1. **H-to-H 调用沿用 H 内部约定**：可以直接移植 `x64_codegen` 的值布局/调用模型，避免重写
   寄存器分配与栈槽逻辑；此时 H 函数之间按 H 规则传递参数与保存寄存器是自洽的（入口是 H 代码，
   不经过 MS ABI 调用者）。
2. **每个 Win32/CRT API 调用点使用 MS ABI 适配层**：把参数从 H 约定搬到 `RCX/RDX/R8/R9` 与
   `XMM0..3`，分配 32 字节 shadow space 并保持 16 字节对齐，通过 IAT 桩（`FF 25 rel32`）调用；
   返回后把 `RAX`/`XMM0` 搬回 H 约定。注意 API 调用会破坏 `RAX, RCX, RDX, R8..R11, XMM0..5`
   （MS ABI 的易失集合）；同时 MS ABI 会把 `RDI/RSI/XMM6..15` 当作被调用者保存，所以 H 代码
   若把 `RDI/RSI` 当临时寄存器使用，跨 API 调用时仍需自行保存（H 约定不保证它们）。反过来，
   若 H 函数会被 Windows 回调（窗口过程、线程入口等），它必须按 MS ABI 保存 `RDI/RSI/R12..15/
   XMM6..15` 并预留 shadow space；第一版可先不支持回调。
3. **入口与退出**：PE 入口 `AddressOfEntryPoint` 指向 `.text` 的 H 启动桩；入口不依赖参数，
   通过 `GS:[0x60]`（PEB）或导入 `GetCommandLineA/W` 取命令行，使用 `GetStdHandle`/`WriteFile`/
   `ReadFile` 做 I/O，结束时调用导入的 `ExitProcess`（不要依赖从入口 `ret` 的退出语义）。
4. **整型宽度**：Windows x64 上 `long` 为 32 位（LLP64）；H 的 `Int` 仍是 64 位；FFI/系统结构体
   声明须按 Windows 宽度处理。

> 备选方案是完全采用 MS ABI 作为 H 的 Windows 目标约定（FFI 更直接），但需要同步改 x64
> 代码生成、运行时与参数/闭包寄存器模型，改动面大。本写出器对两种选择都不作限制。

## 3. 映像布局与 API

### 3.1 文件与 RVA 布局（默认选项）

默认 `ImageBase=0x140000000`、`SectionAlignment=0x1000`、`FileAlignment=0x200`、
`Subsystem=3`（CUI）、`DllCharacteristics=0x0160`（`HIGH_ENTROPY_VA|DYNAMIC_BASE|NX_COMPAT`）、
OS 6.0 / Subsystem 6.0 / Image 0.0 / Linker 1.0、栈 1 MiB（commit 4 KiB）、堆 1 MiB（commit 4 KiB）、
`CheckSum=0`、`TimeDateStamp=0`。

```
文件偏移 0x000   DOS 头（64B；"MZ"，e_lfanew@0x3C=0x80）
文件偏移 0x040   DOS 桩（64B："This program cannot be run in DOS mode." 标准 0x0E/0x1F/... 桩）
文件偏移 0x080   "PE\0\0" + COFF FileHeader(20) + OptionalHeader64(240，含 16 个数据目录)
文件偏移 0x188   节表（每项 40B）；其后零填充到 SizeOfHeaders（FileAlignment 对齐，且 <= SectionAlignment）
文件偏移 SizeOfHeaders  各节原始数据，按 RVA 顺序、FileAlignment 对齐

RVA 0x1000 + k*SectionAlignment：调用方节（注册顺序）→ .idata（有导入时）→ .reloc（有重定位时）
```

- `VirtualSize` = 声明的虚拟大小（≥ 已初始化字节数）；`SizeOfRawData` = 已初始化字节数向上取整到
  `FileAlignment`。`addBss` 节：`VirtualSize=n`、`SizeOfRawData=0`、`PointerToRawData=0`，由加载器
  零填充。已初始化节可用 `virtualSize > data.size()` 申请尾部零填充。
- 头部固定字段：`SizeOfHeaders` 对齐到 FileAlignment 并必须 ≤ SectionAlignment（默认 0x1000，约可容纳
  90 多个节）；`SizeOfImage` = 最后一节末尾向上取整到 SectionAlignment。
- `SizeOfCode` = 所有 `CNT_CODE` 节的 `SizeOfRawData` 之和；`SizeOfInitializedData` = 所有
  `CNT_INITIALIZED_DATA` 节的 `SizeOfRawData` 之和；`SizeOfUninitializedData` = 所有
  `CNT_UNINITIALIZED_DATA` 节的 `VirtualSize` 之和；`BaseOfCode` = 第一个代码节 RVA。
- `DataDirectory[1]` = 导入描述符表 `{RVA, 20*(DLL数+1)}`；`DataDirectory[5]` = `.reloc`
  实际字节 `{RVA, 块总字节}`；`DataDirectory[12]` = 全部 IAT `{首 IAT RVA, 所有 IAT（含每 DLL 终止项）字节数}`；
  其余目录（Export/Resource/Exception/Certificate/Debug/Architecture/GlobalPtr/TLS/LoadConfig/
  BoundImport 等）为 0。**不生成** `.pdata`/异常目录、TLS、资源、导出、调试信息、LoadConfig。
- 无重定位时：不生成 `.reloc`，COFF 置 `RELOCS_STRIPPED`，`DllCharacteristics` 自动清除
  `DYNAMIC_BASE|HIGH_ENTROPY_VA`（默认变成 0x0100，即 `NX_COMPAT`）。有重定位时按配置保留；默认
  允许 ASLR，加载器在非首选基址时对每个 DIR64 字段加 `(实际基址 - ImageBase)`。

### 3.2 `.idata` 精确布局

设 DLL 数 n，第 i 个 DLL 的函数数为 m_i；各段按以下顺序紧密排列，`.idata` 的 `VirtualSize` 为总字节、
`SizeOfRawData` 向上取整到 FileAlignment：

```
偏移 0                        Import Directory Table：n 个 20 字节描述符 + 1 个全零终止描述符
align8                        DLL 0..n-1 的 ILT（OriginalFirstThunk）：各 (m_i+1) 个 8 字节 thunk，末项 0
（紧接，8 字节对齐）           DLL 0..n-1 的 IAT（FirstThunk）：各 (m_i+1) 个 8 字节 thunk，末项 0
                                —— 全部 IAT 连续，DataDirectory[12] 覆盖这一段
每个表项 align2              Hint/Name：WORD hint=0 + 函数名 + NUL；DLL 0 的全部函数，然后 DLL 1……
每个 DLL 名紧接              DLL 名 + NUL（DLL 0..n-1；此后无填充，因此节末尾正好是最后一个 NUL 之后）
```

- 描述符：`OriginalFirstThunk=ILT RVA`、`TimeDateStamp=0`、`ForwarderChain=0`、`Name=DLL 名 RVA`、
  `FirstThunk=IAT RVA`。ILT/IAT thunk 初值均为对应 Hint/Name 的 32 位 RVA（64 位 thunk 高 32 位为 0）；
  加载器解析导入时覆盖 IAT 槽为函数地址，ILT 保持不变。
- 只支持按名导入（hint=0），不支持序号导入/转发器；DLL 名 ≤255 字节、函数名 ≤1023 字节、不得含 NUL；
  DLL 名按 ASCII 大小写不敏感合并（保留首次拼写），函数名精确去重；顺序 = 首次注册顺序，确定性。
- 校验：`.idata` 的标志为 `CNT_INITIALIZED_DATA|MEM_READ|MEM_WRITE`。

### 3.3 `.reloc` 精确布局与 DIR64 语义

- 只生成 `IMAGE_REL_BASED_DIR64`（类型 10）。每个 4 KiB 页一个块：
  `PageRVA(u32, 页对齐) + BlockSize(u32, =8+2*项数, 4 的倍数) + WORD 项...`，项 = `(10<<12)|(rva&0xFFF)`。
- 同页内按偏移升序；块按 PageRVA 升序；每页最多 512 个 8 字节对齐的 DIR64 项（块 ≤ 1032 字节）。
  项数为奇数时块尾追加一个 `IMAGE_REL_BASED_ABSOLUTE`（0x0000）使块大小为 4 的倍数；偶数时不追加。
- **字段内容语义（关键）**：重定位位置本身用 RVA 指定（`addReloc(section, offset)` 或
  `addRelocRva(rva)`，必须 8 字节对齐、位于调用方已初始化字节内、不得重复/不得落在 `.bss` 或虚拟
  尾部）。写出器**不填充**这些字段；调用方必须在字段中写入目标的**首选虚拟地址**
  `ImageBase + 目标 RVA`（用 `Layout::preferredVa(targetRva)` 计算）。在首选基址加载时该值已经正确；
  被重定位时加载器给每个 DIR64 字段加上 `(实际基址 - ImageBase)`。写入裸 RVA 是错误的（即使不启用
  ASLR 也会指向前 4 GiB）。能用 RIP 相对寻址时优先用 RIP 相对（例如 IAT 槽由 `FF 25 rel32` 桩访问）；
  所有绝对 64 位指针/立即数都要保持 8 字节对齐并全部登记，否则 ASLR 重定位后会指向错误地址。
- `.reloc` 标志为 `CNT_INITIALIZED_DATA|MEM_DISCARDABLE|MEM_READ`（0x42000040）。

### 3.4 C++ API（`namespace pe64`）

```cpp
pe64::Options opt;                       // 可改 ImageBase/对齐/Subsystem/DllCharacteristics/版本/栈堆
pe64::Builder b(opt);
auto text  = b.addSection(".text",  pe64::kTextCharacteristics, code);
auto rdata = b.addSection(".rdata", pe64::kRdataCharacteristics, rodata);
auto data  = b.addSection(".data",  pe64::kDataCharacteristics, dataBytes);
auto bss   = b.addBss(".bss", 0x1000);   // 可选，仅虚拟
b.addImports("KERNEL32.dll", {"ExitProcess", "WriteFile"});
b.setEntry(text, 0);
pe64::Layout l = b.plan();               // 所有 RVA/导入槽在此之后可用
auto& codeBytes = b.sectionData(text);   // 原地打补丁；不要改变大小
auto stub = l.importStub(l.sectionRva(".text") + off, "KERNEL32.dll", "ExitProcess");
std::copy(stub.begin(), stub.end(), codeBytes.begin() + off);
uint64_t va = l.preferredVa(l.sectionRva(".rdata") + 0x20);
std::memcpy(b.sectionData(data).data() + 8, &va, 8);  // 绝对指针存首选 VA
b.addReloc(data, 8);                     // 登记 DIR64 字段
pe64::Image img = b.build();             // img.bytes 为完整 PE；img.layout 为最终布局
```

- 节顺序 = `addSection`/`addBss` 顺序；`.idata`/`.reloc` 是保留名，由写出器追加在最后。
- `plan()` 可重复调用。**RVA 稳定性**：在不改变节集合、节数据大小和导入集合的前提下，后加的
  `addReloc()`/`addRelocRva()` 只会把 `.reloc` 追加到最后，`layout.sectionRva()`、`iatRva()`、
  `entryRva`、`preferredVa()` 结果不变；`SizeOfHeaders`、原始文件偏移、`SizeOfImage`、`relocDir*`
  以最终 `build()` 的 `Image::layout` 为准。若改变节/导入/数据大小（如 `sectionData().push_back`），
  必须重新 `plan()`；`addSection`/`addBss` 会使既有节数据引用失效。
- `Layout` 查询：`section(name)`（缺失抛错）、`sectionRva(name)`、`iatRva(dll, func)`（DLL 大小写不敏感、
  函数精确）、`importStub(stubRva, dll, func)`、`preferredVa(rva)`；`imports` 列出每个槽的
  `library/function/iatRva/hintNameRva`。
- 独立工具：`buildBaseRelocSection(rvas)`（排序、分页、奇数项 ABSOLUTE 填充、重复/对齐校验）、
  `makeImportStub(stubRva, iatRva)`、`ripRelativeDisplacement(nextRva, targetRva)`（rel32 范围检查）。
- 可选常量：`kScn*`、`kText/Rdata/Data/Bss/Idata/RelocCharacteristics`、`kFile*`、`kDll*`、
  `kSubsystem*`、`kRelBased*`、`kMaxSectionNameLength=8`、`kMaxDllNameLength=255`、
  `kMaxImportNameLength=1023`、`kPeHeaderOffset=0x80`。

### 3.5 错误与限制摘要

- 错误：全部为 `std::invalid_argument`，消息前缀 `pe64: `；内部写越界/不变量失败为 `std::logic_error`
  （测试与 ASan/UBSan 未触发）。不会因错误写出部分文件。
- 仅 PE32+ **EXE**：不支持 `IMAGE_FILE_DLL`、导出、TLS、资源、异常目录/`.pdata`、调试目录、
  LoadConfig、延迟导入、序号导入/转发器、32 位重定位（HIGHLOW 等）、PE32（32 位）。
- `CheckSum=0`（非驱动映像加载器不校验）；`TimeDateStamp=0`；节名 ≤8 字节；RVA、文件偏移、
  `SizeOfImage` 均须在 32 位内；DLL/函数名仅支持 ASCII/UTF-8 字节且不含 NUL。
- `SectionAlignment` 必须 ≥0x1000 且为 2 的幂；`FileAlignment` 在 0x200..0x10000、2 的幂且 ≤
  `SectionAlignment`；`ImageBase` 非零且 64 KiB 对齐；Subsystem 取文档值集合；`DllCharacteristics`
  只允许掩码 0xFFE0 内的位；栈/堆 commit ≤ reserve。
- 没有校验和、Rich 头、调试符号、PDB、重定位后的实际加载结果。

## 4. TEB/PEB 访问、系统调用与 kernel32 路线

- **TEB/PEB**：Windows x64 通过 `GS` 段访问当前线程环境块。常用偏移（x64，稳定）：
  `GS:[0x30]` = TEB 自指针；`GS:[0x60]` = PEB 指针；`GS:[0x08]` = StackBase；`GS:[0x10]` =
  StackLimit；`GS:[0x40]` = ClientId（UniqueProcess/UniqueThread）；`GS:[0x58]` = TLS 指针数组；
  `GS:[0x68]` = LastErrorValue。PEB：`+0x02` BeingDebugged、`+0x10` ImageBaseAddress、`+0x18` Ldr、
  `+0x20` ProcessParameters（含 ImagePathName/CommandLine/Environment 的 UNICODE_STRING）、
  `+0x30` ProcessHeap。代码生成需要支持 **`0x65` GS 段前缀**的 `[gs:disp32]` 内存操作数；
  当前 `src/x64.*` 编码器**没有**段前缀/GS 支持（仅 REX/0x66/0xF2 等），这是接入 Windows 目标前
  必须补的编码器能力。写出器本身不提供 TEB/PEB 访问；只负责把头/导入/表项写对。
- **导入 vs 系统调用**：第一版应使用 `kernel32.dll` 的稳定 API（`ExitProcess`、`GetStdHandle`、
  `WriteFile`、`ReadFile`、`GetCommandLineA/W`、`HeapAlloc/HeapFree`/`GetProcessHeap`、
  `VirtualAlloc/VirtualProtect/VirtualFree`、`GetLastError`、`QueryPerformanceCounter` 等）经 IAT 桩
  调用。`kernel32.dll` 在正常进程总已加载，API-set 转发由加载器处理。**不建议**第一版直接 `syscall`：
  Windows x64 系统调用号为各 Windows 版本内部常量，需从 `ntdll.dll` 解析或随版本硬编码；
  `syscall` ABI 为 `RAX=SSN`、参数 `R10, RDX, R8, R9`（R10 对应 RCX），`RCX/R11` 被破坏，且需自行
  处理 `NTSTATUS` 与 Win32 错误码映射。后续如走 ntdll/直接系统调用，可复用同一导入/重定位机制
  （可导入 `ntdll.dll` 的 `Nt*` 函数，或从 PEB→Ldr 解析导出表）。
- **启动/退出建议**：入口桩（`.text`）→ 在需要调用 API 前预留 shadow space 并对齐栈 → 调
  `GetStdHandle`/`GetCommandLineA` 等取得环境 → 运行 `h_main`（H 约定）→ 调 `ExitProcess(code)`。
  入口不依赖加载器传入参数；`args()` 可由 PEB ProcessParameters 的 CommandLine 或
  `GetCommandLineA/W` 构造。

## 5. 验证（本机实测）

环境：Debian x86-64 主机，`g++ 14.2.0`、`python3 3.13.5`、`file 5.46`；
`objdump -i` 仅含 `pei-aarch64-little`（无 `pei-x86-64`），无 `llvm-readobj`、
`x86_64-w64-mingw32-objdump`、Wine/Windows。

```
g++ -std=gnu++20 -O2 -Wall -Wextra -Isrc tests/tools/pe64_selftest.cpp src/pe64.cpp -o /tmp/pe64_selftest
  -> 无任何警告；/tmp/pe64_selftest --dump <dir> -> "pe64_selftest: 654 checks, 0 failures"
python3 tests/tools/pe64_selftest.py
  -> PASS: 6 fixtures, 1640 Python checks, 0 failures
```

C++ 自测（654 项）覆盖：DIR64 块构造（奇数/偶数项、ABSOLUTE 填充、跨页、满页 512 项、顶端 RVA
0xFFFFFFF8、未对齐/重复错误）；`makeImportStub`/`ripRelativeDisplacement`（正/负/边界 INT32_MIN、
0x7FFFFFFF、越界/未对齐/顶端无空间）；六个夹具的布局、导入/桩字节、首选 VA 指针、头部字段与节表；
`plan()` 在 `addReloc` 前后的 RVA 稳定性与重复 `build()` 确定性；导入归一化（DLL 大小写合并、函数
去重、顺序、失败调用的事务性）；以及大量错误路径（选项、节名/内容/标志、`.bss`、32 位溢出、节数
超出头部空间、导入名、入口、重定位位置/重复/越界/`.bss`/虚拟尾部/生成节、查询缺失、`sectionData`
扩容生效等）。夹具（`tests/tools/pe64_selftest.cpp` 生成，Python 独立解析）：

| 夹具 | 内容 | 关键点 |
|---|---|---|
| `minimal.exe` | 仅 `.text`（11 字节退出式代码） | 1 节、无导入、无重定位、`RELOCS_STRIPPED`、SizeOfHeaders 0x200 |
| `imports_single.exe` | `.text` + `.rdata` + 导入 KERNEL32 3 个函数 | 去重（重复 WriteFile）、两个 `FF 25` 桩、`.idata` 0x9E 字节 |
| `imports_multi.exe` | 3 个 DLL、7 个函数、4 个桩、`.data` | DLL 大小写合并（`kernel32.DLL`）、IAT 目录 0x50、`.idata` 0x179 字节 |
| `reloc_basic.exe` | `.text/.rdata/.data/.bss` + 2 导入 + 4 个 DIR64 项 | `.bss` VirtualSize 0x1234 无原始数据；两页各奇数项（ABS 填充）；首选 VA 指针；`DYNAMIC_BASE` 保留 |
| `reloc_even.exe` | `.text` + `.data`（VirtualSize 0x1000 / 原始 16B）+ 2 项重定位 | 同页偶数项无填充；无导入；`plan()` 前后 RVA 稳定 |
| `options_custom.exe` | ImageBase 0x180000000、SA 0x2000、FA 0x400、GUI(2)、自定义版本/栈堆/Linker 2.7、1 导入 1 重定位 | 非默认对齐与全部头字段传播 |

Python 端（1640 项检查）：
1. 编译并运行 C++ 自测两次（两个临时目录），校验全部夹具逐字节一致（跨进程确定性）。
2. 独立 `struct` 解析每个 `.exe`：DOS 头/桩、PE/COFF、OptionalHeader64 全字段、16 个数据目录、
   节表/对齐/无重叠/零填充、原始节内容（内容 + 填充逐字节）、导入描述符/ILT/IAT/Hint-Name/DLL 名、
   IAT 目录连续性、`.reloc` 块/项/填充规则、COFF/DllCharacteristics 与重定位存在性的联动。
3. 由夹具规格独立计算期望布局（各节 RVA/尺寸/偏移、`.idata` 完整序列化、`.reloc` 完整字节、
   导入槽、被打补丁的桩与首选 VA 指针），与解析结果和原始字节逐项比较。
4. `file` 外部校验：6/6 识别为 `PE32+ executable ... x86-64`，控制台/GUI 子系统与节数一致。
5. 可选工具：`objdump`（需 `-i` 含 `pei-x86-64`，或 `PE64_OBJDUMP`）与 `llvm-readobj`（或
   `PE64_LLVM_READOBJ`）在本机不存在 → 打印 SKIP；脚本已实现调用路径，但**本机未实际跑过**
   （不能声称已验证）。可执行性（Windows/Wine）同样 SKIP。
6. 额外手工验证：用 `g++ -fsanitize=address,undefined` 与 `-D_GLIBCXX_DEBUG` 构建自测并运行，均
   654 项通过、产物与普通构建逐字节一致。
7. 黄金哈希：`tests/tools/pe64_selftest.ref` 记录 6 个夹具的字节数与 SHA-256；`--write-ref` 可
   在有意变更后重生成，便于 review diff。当前哈希：见该文件。

**已在真实 Windows 验证（2026-12-19，经 SSH 远程）**：Windows 加载器加载 PE64、导入解析
（KERNEL32 `GetStdHandle`/`WriteFile`/`ExitProcess`）、`FF 25` IAT stub、Win64 入口调用约定
（16 字节栈对齐 + 32 字节 shadow space + 第 5 参数栈槽）、stdout 文件捕获与 `ExitProcess`
退出码（`minimal.exe` 退出 0；hello 退出 7、stdout 精确匹配）。复现：
`tests/tools/remote_run.py --host win --target x86_64-windows --platform windows
--transport-test`（minimal）与 `remote_run_selftest.py --windows-host win`
（含 `pe64_run_smoke` 导入冒烟，22 项检查）。

**仍未验证项**：非首选基址加载/ASLR 下的 DIR64 重定位修正、TEB/PEB 访问及相关 ABI 适配、
Windows 版本兼容性矩阵、SmartScreen/签名、`file` 以外的第三方解析器（dumpbin/llvm-readobj）
与 DLL 导出表校验（当前仅按名导入）；Windows 上的线程/文件/时间/Winsock/控制台输入等运行时
尚未接入（见 [CROSS_PLATFORM.md](CROSS_PLATFORM.md) W0–W5）。

## 6. 限制与后续步骤

限制（当前基础件）：

- 仅 EXE、x64；无 DLL/导出、TLS、资源、`.pdata`/UNWIND_INFO、调试、LoadConfig、延迟导入、
  序号导入、转发器、证书、校验和。
- 绝对地址必须由调用方以首选 VA 写入并逐项登记 DIR64；写出器不扫描/不自动发现绝对引用；
  RIP 相对/绝对/重定位的补丁逻辑仍需未来代码生成器实现（`ripRelativeDisplacement`/
  `preferredVa`/`importStub` 提供基础）。
- 只支持按名导入；DLL 与函数名仅字节校验（不验证目标 DLL 是否真的导出该函数）。
- 无 ASLR 之外的安全特性（CFG、GS cookie、DEP 仅 `NX_COMPAT` 标记）。
- 写出器 API 为一次性内存构建（`std::vector`）；不适合超大映像（数 GB）流式输出。
- 未接入构建系统（这是本分支有意为之：先像 x64 编码器那样独立验证，再接代码生成）。

下一步（建议顺序）：

1. `src/x64.*` 增加 `GS:` 段前缀（0x65）与 `[gs:disp32]` 操作数，支持 TEB/PEB 读取；若需要
   绝对 64 位指针行内立即数，约定 8 字节对齐槽并用 `addReloc(sec, off)` 登记。
2. 未来 `x64_codegen` 的 Windows 目标：优先输出 RIP 相对引用；绝对指针/表用 `preferredVa()`
   并登记重定位；导入桩直接使用 `Layout::importStub()`；最终接入 `--target=x86_64-windows`。
3. 运行时：`kernel32.dll` 导入版 `write/exit/alloc/args`；随后按需引入 ntdll/直接系统调用、
   `GetCommandLineW`、异常/栈回溯（`.pdata`）与线程/TLS。
4. FFI：未来从 `.lib/.def` 或显式 DLL+函数声明收集导入（当前 API 已支持任意多 DLL/函数）。
5. 可选增强：把 `.idata` 合并进 `.rdata`、生成 `.pdata`、`CheckSum` 计算、DLL/导出、Wine/Windows
   CI 上的执行与重定位测试；在安装 `llvm-readobj`/`objdump` 支持 `pei-x86-64` 的机器上跑通
   `pe64_selftest.py` 的可选外部校验路径。
