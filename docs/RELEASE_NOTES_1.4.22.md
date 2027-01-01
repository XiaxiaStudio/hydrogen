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

## 发布结果（已验证）

- **发布提交/tag**：commit `6f0bd3b` / tag `v1.4.22`。
- **GitHub Actions**：npm-publish run 53057328017 成功；selfhost-checks run 53057321342 success（v1.4.12 seed → stage1 门禁，338+1417 双阶段，stage1 hc_h1 3,441,313 B `50d42381…`，check_dump `0cf2b612…`）。
- **npm**：`@xiaxia212/hydrogen@1.4.22`，`dist-tags.latest = 1.4.22`，SLSA provenance，gitHead `6f0bd3b5e72e6c394b5633ca7003d4c72464f73f`。
- **GitHub Release**：`v1.4.22`，资产 `xiaxia212-hydrogen-1.4.22.tgz` 与 `hc-aarch64-linux`（3,441,313 B，sha256 `50d42381099033983ff011bc5975c962b435375810bf0581b76fe30e116be2f1`；下载核验通过）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm1422 @xiaxia212/hydrogen@1.4.22` → version=1.4.22、`run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **Bootstrap seed 更新**：CI 两个 workflow 的 seed 从 v1.4.12 更新为 v1.4.22 `hc-aarch64-linux`（AST_MAX_NODES 1,048,576）；后续 MCP/LSP/M3 可使用完整 4x 节点余量；1.4.22 tag CI 仍由旧 seed 编译当前 261,738 节点通过。
- **Windows 云端验证**：MinGW-w64 GCC 14-posix 交叉构建 1.4.22 `hydrogen.exe`（8,301,379 B）；`run_windows_host_tests.py --host winsrv` **62/62 通过**；完整 PE 远程套件 `run_windows_tests.py --host winsrv --remote-dir C:/H/hydrogen-winpe` **768 passed, 0 failed**（含 gfx hardware probe）。
- **新 seed 验证**：seed 更新提交 `303c67f` 触发 selfhost-checks run 53058238860 success（v1.4.22 `hc-aarch64-linux` 作为新 bootstrap seed 编译当前源，338+1417 双阶段通过）。
