# Hydrogen (H) 1.4.26 发布说明

**发布日期**：2027-01-01 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链 aarch64-linux 与 x86_64-linux 静态 ELF
**里程碑**：M3 首批语言增量（参考 + H，task-95 完成）；H 运行时 512 MiB GC 堆；H `--target=x86_64-linux` 后端首版；CLI 差分 46/46。

## 亮点

1. **M3 语言增量（参考 C++ 与 H 自举编译器同步）**：声明级 `where`、关联类型默认值、supertrait（`dyn Sub` 继承方法派发 + `dyn Sub → dyn Super` 向上强转，含多父/传递）、struct/enum 泛型 bound、`impl Trait` 参数（单态化）与返回位置（单 bound `dyn` 对象表示）、显式类型实参（`f::<T>`、枚举构造器/类型前缀、泛型静态方法、`Box::<T>::new`）；AST dump 错误消息 NUL 截断与 M3 AST 字段同步。H 侧移植完成 task-95。
2. **H 编译器 x86_64-linux 后端（首版）**：`selfhost/src/hc_x64.hydro`（2,034 行）把共享 AArch64 指令流翻译为 x86-64，含 syscall 桥与静态 x86-64 ELF64 生成；`hc build/check/run --target=x86_64-linux`（别名 `x86_64`/`x86-64`/`x64`）可用，`HYDROGEN_QEMU` 支持在 ARM64 宿主运行；`run_cli_checks.py` **46/46**（`check_and_build_targets` 转绿）。仍干净拒绝线程/Channel 与 `extern "C"` FFI；覆盖范围与剩余缺口见 [X64_BACKEND_H.md](X64_BACKEND_H.md)。
3. **H 运行时 GC 堆 256→512 MiB**：256 MiB 非移动堆在 `Asm.code` 4→8 MiB 连续扩容时找不到 8 MiB 空洞（当时 live 仅 46.75 MiB，基线只是险过）。`hc_rt.hydro` 调整为 512 MiB 堆 + 32 MiB 元数据 + 128 MiB 标记栈，运行时全局区移到元数据 24 MiB 偏移；新编译器 `_start` 实际映射 536,870,912 / 33,554,432 / 134,217,728 字节。`gc_stress_alloc` 夹具循环 300→600（分配量超过 512 MiB）。
4. **Bootstrap 转换**：旧 1.4.25 seed（256 MiB 堆）无法编译新源码；引入 `bootstrap-1.4.26` 过渡预发布资产（H-built 512 MiB seed），workflow 发布前指向它，发布后切到 `v1.4.26/hc-aarch64-linux`。
5. **测试**：reference `run_tests` **690/690**、tooling **46/46**、x64 **307/307**、fmt 全仓 **1520** 文件；H `run_hc_checks` **1861/1861**（+15 正 / +26 负 M3 夹具）、`tests/selfhost/hc_x64` **24/24**、CLI **46/46**、LSP H **33/33**；M1 lexer 21、diag 401 消息、parser 4、AST 4、fuzz 300、官方 379 + 全语料 **1516/1516**；前端 gate 全过（check_dump **2,062,891 B `ac23afc5…`** 不变，stage0/stage1 字节一致，379+1516 双阶段）。
6. **自举**：过渡 512 MiB seed → 1.4.26 源码 fix1==fix2==fix3 **3,730,393 B、sha256 `eb1f37fa393d5bc4a68db8641bf78f4a7920e086c6e51204c97fc7acae8253bf`**（183/177/166s，峰值 RSS ≈617 MB）；H 侧固定点成立。

## 已知限制

- H `--target=x86_64-linux`：线程/Channel（`spawn`、`Channel`、`JoinHandle`、`--test-mode`）与 `extern "C"` FFI 明确拒绝；Float 格式化/解析沿用共享运行时（非参考 x86-64 的最短往返/次正规数语义）；`auto` 在 x86-64 宿主上仍默认 aarch64。`tests/x64` 调查：174 通过 / 47 跳过 / 12 失败（36 线程、6 FFI、5 既有前端缺口、2 Float、若干既有运行时缺口，详见 X64_BACKEND_H.md）。
- H 运行时 GC 仍为固定堆、非移动、保守标记-清扫；虚拟地址预留 512+32+128 MiB（RSS 由触达页决定）。
- M3 未实现项：泛型 trait 声明、const 泛型、用户自定义 `Iterator`/`IntoIterator`、基础 `async/await`；`impl Trait` 返回仅单 bound 且用 `dyn` 对象表示；显式类型实参未覆盖 `Map::<K,V>::new` 等其余内建类型。
- H tooling 3 个既有非 MCP 失败不变；Windows H 编译器未做；M2 全量 gate/1.5.0 仍待后续里程碑。

## 发布结果（已验证）

- **发布提交/tag**：commit `4472515faeb28c33a432f3ebb0486ee8ca82dbf0` / tag `v1.4.26`（含 `0edff3f` task-95、`4cb8fc3` x64 后端、`259a134` 诊断分类、`4472515` 发布准备）。
- **GitHub Actions**：selfhost-checks run **53108488479** success（5m52s，`bootstrap-1.4.26` → stage1 门禁，379+1516 双阶段，check_dump `ac23afc5…`）；npm-publish run **53109151546** 成功（3m46s，`bootstrap-1.4.26` → `hc-aarch64-linux` 3,730,393 B `eb1f37fa…`）。
- **npm**：`@xiaxia212/hydrogen@1.4.26`，`latest=1.4.26`，SLSA provenance，gitHead `4472515faeb28c33a432f3ebb0486ee8ca82dbf0`，shasum `243ad7dae5ec12ad7f92f19777999f26f7057be0`；registry 安装验证 version=1.4.26、`run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **GitHub Release**：`v1.4.26`，资产 `xiaxia212-hydrogen-1.4.26.tgz`（4,808,389 B，sha256 `fed4b261…`，与 npm registry tarball 一致）与 `hc-aarch64-linux`（3,730,393 B，sha256 `eb1f37fa…`；下载核验 + `version`=1.4.26、编译 hello 成功）。
- **Bootstrap seed**：`bootstrap-1.4.26` 过渡预发布资产已发布并核验（3,730,393 B `eb1f37fa…`）；发布后两个 workflow 的 seed 已切到 `v1.4.26/hc-aarch64-linux`（切换提交 `747317c`）；selfhost-checks run **53111179397** 使用 v1.4.26 release seed 成功（6m22s，379+1516 双阶段）。
- **Windows 云端验证（1.4.26）**：MinGW-w64 GCC 14-posix 交叉构建 `hydrogen.exe`（8,349,149 B）；`run_windows_host_tests.py --host winsrv` **62/62 通过**；PE 远程套件 **768/768**（winsrv 串行运行，约 10 分钟）。注：winsrv Defender 将新构建的 `channel` 与 gfx 探针 `prog.exe` 误报为 `Trojan:Win32/Wacatac.*!ml` 并隔离，导致 2 例 `Start-Process` 找不到文件；为 `C:\H\hydrogen-winpe`、`C:\H\hydrogen-remote`、`C:\H\hydrogen-winpe-test` 添加 Defender 排除路径后全量复跑 768/768（过滤复跑与全量复跑均通过）；非代码回归。
