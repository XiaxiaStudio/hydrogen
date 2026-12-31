# Hydrogen (H) 1.4.19 发布说明

**发布日期**：2027-01-01 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF（本版未做 Windows 真机验证）
**里程碑**：M2 CLI 阶段 2 子集（new/init、project 基础、test、fmt、doc、explain、doctor）；CLI 差分 29/34。

## 亮点

1. **new/init 与项目基础**：basic/cli/lib 模板逐字节、按项目名替换、`.gitignore`/`hydrogen.toml`/tests；非空目录/未知模板/已有 manifest 拒绝；项目 `[package].entry/name`、无参 check/run/build 向上查找与 `target/<name>` 默认输出。
2. **test**：文件/目录递归、项目默认测试路径；逐 test block 合成 main 子进程编译运行，捕获 panic/自定义 assert、正确汇总与退出码。
3. **fmt/doc/explain/doctor**：fmt `--check`/`--quiet`/递归/跳过目录/消息/语法错误；doc `//!`/`///`/markdown/json/`--out`；explain `--list`/`--json`/大小写/部分内置库；doctor 字段/项目检测/PATH/gcc/git/QEMU 对齐。
4. **测试**：`run_cli_checks.py` **29/34**（核心 15 + 阶段 2 全 14；剩余 mcp×2、lsp×2 与 x86_64 build）；reference `run_tests.py` **634**、tooling **46**、x64 **307**、fmt 1418；H `run_hc_checks.py` **1725/1725**、tests/run **142/142**、M1 **338+1414**；无新增 `.hydro` 夹具。
5. **自举/门禁**：boot-1418 → fix1==fix2==fix3 **3,000,473 B、sha256 `f4d8bd05c0126706d3bfe4918c30113a003b8d65a91135c0a64d86e1e2f6e74b`**（106/105/105s）；seed12 门禁 stage1 hc_h1 **3,000,577 B `4db9e6f4…`**；check_dump 不变 **1,976,219 B `0fb5dbe0…`**（338+1414 两阶段一致）；fixpoint/gate 全通过。

## 已知限制（task-91 补齐）

- **test-mode**：未实现 worker-thread PROG_TESTS / `--test-mode` 运行时；测试进程 stdout 丢弃、`--` 参数不转发、`native_test/*` 未移植；当前为逐 test 合成 main 子进程。
- **项目模式**：无 `[dependencies]` path/git/版本约束、`hydrogen.lock`、`[ffi] includes/libs/abi`、`searchPaths`、包命令。
- **fmt**：仅单行简单函数体规范化；多行/注释/空白行/struct/match 完整格式化待做。
- **doc/explain/tour**：doc 缺 impl 方法与跨行签名；explain 数据库仅部分移植；tour 未实现。
- **MCP/LSP**（task-89）与 `--target=x86_64-linux` build 未实现；CLI check 复用编译管线+dummy main；run shell 包装、结束回放、缓存非 hash；Windows 真机测试暂停。
- 无新增 H `.hydro` 夹具，M1 语料保持 1414（check_dump 不变）。

## 发布结果（待验证）

- 推送 `v1.4.19` tag 后补充 GitHub Actions run、npm provenance/latest、GitHub Release（含 `hc-aarch64-linux` 资产）与 registry 安装验证结果。
