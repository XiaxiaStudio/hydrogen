# Hydrogen (H) 1.4.22 发布说明

**发布日期**：2027-01-01 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链 aarch64-linux 静态 ELF
**里程碑**：M2 CLI 阶段 2d——H FFI `--link`/`--ffi-abi` 与项目 `[ffi]` libs/abi、test 导入去重、git 旧 lock checkout、AST 自举上限治理；CLI 差分 41/46。

## 亮点

1. **FFI 链接与 ABI**：`--link`/`[ffi] libs` 写入动态 ELF `DT_NEEDED`/`DT_RUNPATH`（已知名映射/自定义 `.so`/默认 libc+libm）；`--ffi-abi`/`[ffi.abi]` 覆盖返回 ABI（s32/u32/s64/u64/f64/cstr/bool/void/raw 及别名）；非法输入与参考逐字节一致。
2. **test 导入**：`--test-mode` 全局 seen 去重（diamond imports 输出 root,b,a,c），根文件 test 优先、深度 32；git 旧 lock commit 复用（cache 目录命名不变）并新增场景。
3. **AST 自举上限治理**：合并 AST 节点 263,763 → **261,738**（低于旧 seed 262,144 上限 406）；`AST_MAX_NODES` 262,144 → **1,048,576**；check_dump 仍 1,976,219 B，sha256 更新 `0cf2b612dcc4792fb06d0dcfa39257f8bd87e513f558d54b64b7f6724516fcc2`（预期，双阶段一致）。下个发布周期起 CI seed 将切至 1.4.22 `hc-aarch64-linux`（更大上限）。
4. **测试**：`run_cli_checks.py` **41/46**（46 场景；新增 ffi_link_abi、ffi_project_abi、test_diamond_imports、project_git_lock_commit）；reference run_tests **634**、tooling **46**、x64 **307**、fmt 1421；H `run_hc_checks` **1734/1734**、M1 **338+1417**、survey **142/142**。
5. **自举**：boot-1421 → fix1==fix2==fix3 **3,441,169 B、sha256 `84b1e228b6b2e42b79f5d8a38486689f3402d7004adfeb8baeef9c48d1452652`**（120/124/116s）；seed12 gate 通过：stage1 hc_h1 **3,441,313 B `50d42381…`**，check_dump `0cf2b612…`，338+1417 双阶段。

## 已知限制（登记 SELF_HOST §16/§17）

- 自定义共享库仅按 basename 生成 DT_NEEDED（不解析 DT_SONAME/传递依赖/符号图）；多个 RUNPATH 目录只保留最后一个。
- `hydrogen test` 未转发 `--include`/`--link`/`--ffi-abi`，且 test-mode 线程未初始化 glibc TLS，在测试线程内调用 libc FFI 会崩溃（`build`/`run`/`check` FFI 正常）。
- MCP/LSP（task-89/94）与 `--target=x86_64-linux` build 未实现；Windows 1.4.22 重新验证待做（上一版云端 `winsrv` host 62/62 + PE 768/768）。

## 发布结果（待验证）

- 推送 `v1.4.22` tag 后补充 Actions run、npm provenance/latest、GitHub Release `hc-aarch64-linux` 资产与 registry 安装验证。
