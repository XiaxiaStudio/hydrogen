# Hydrogen (H) 1.1.0 发布说明

发布/标签：`v1.1.0`（正式 release）
发布日期：2026-12-20；发布提交 `97a10f5fb8f778ebdc004b84b532d0f7930eadc6`（tag `v1.1.0`）
仓库：<https://github.com/XiaxiaStudio/hydrogen>

> 1.1.0 是一个聚焦的破坏性变更版本：**源文件扩展名由 `.hy` 改为 `.hydro`**，并同步更新所有文件名规则、工具链、测试夹具与文档。语言语义、H 内部 ABI、ELF64/PE32+ 产物格式与运行时行为与 1.0.0 相同。1.0.0 的发布说明见 [RELEASE_NOTES_1.0.0.md](RELEASE_NOTES_1.0.0.md)。

## 1. 变更

### 破坏性：源文件扩展名 `.hy` → `.hydro`

- 唯一源文件扩展名改为 **`.hydro`**；**不再接受 `.hy`**（1.0.0 的源文件需改扩展名）。
- 文件名规则同步：
  - `import "x"` 未写扩展名时自动补全为 `x.hydro`；显式导入需写 `.hydro`。
  - 平台门控模块后缀：`.linux.hy`/`.windows.hy` → **`.linux.hydro`/`.windows.hydro`**（`stdlib/gfx/x11_ffi.linux.hydro`、`alsa_ffi.linux.hydro`、`win32_ffi.windows.hydro`）；平台门控构建约定本身不变。
  - 默认项目入口：`src/main.hy` → **`src/main.hydro`**（`hydrogen.toml` 缺省 `entry`）；`hydrogen new`/`hydrogen init` 生成 `src/main.hydro` 与 `tests/test_blocks/basic.hydro`。
  - `hydrogen test`/`fmt` 的目录扫描、LSP 文件过滤与 rename 的 `.hydro` 检查、帮助文本与错误信息全部更新。
- 全仓库 783 个 `.hy` 文件重命名：`tests/` 737 个、`stdlib/`、`examples/`、`benchmarks/`；测试脚本/夹具/golden、`hydrogen.toml`、文档中的 `.hy` 引用同步替换（`docs/RELEASE_NOTES_1.0.0.md` 作为 1.0.0 历史文档保留原样，并加注 1.1.0 变更）。
- 目的：`.hy` 已被 GitHub Linguist 注册为 **Hy**（Lisp 方言，`language_id 159`）的扩展名；改用 `.hydro`（当前未被 Linguist 占用）可避免扩展名冲突，并便于后续向 `github/linguist` 提交 Hydrogen 语言条目。

### 修复

- `src/x64_codegen.cpp` 的 `.windows.hydro` 平台门控后缀长度检查改为 14 字节并加上长度保护，避免短文件名触发 `basic_string::compare` 越界（Windows FFI/gfx 构建路径）。
- `tests/native_diff.py` 的用例字段名由 `hy` 同步为 `hydro`。

## 2. 迁移（1.0.0 → 1.1.0）

1. 把项目内所有 `.hy` 源文件改为 `.hydro`（如 `main.hy` → `main.hydro`；`foo.linux.hy` → `foo.linux.hydro`）。
2. 若 `import "..."` 写明了扩展名，改为 `.hydro`；省略扩展名的导入无需改动。
3. 更新 `hydrogen.toml` 的 `entry` 字段（若有显式值）及脚本/CI 中的 `.hy` 路径。
4. 重新构建/运行即可；语言语义、内部 ABI、ELF/PE 产物格式不变。

## 3. 验证结果

> 环境同 1.0.0：ARM64 Linux 主机（g++ 14.2）；qemu-x86_64-static；真实 Windows 11 主机 `win`（OpenSSH，Session 0）；WSL2 `docker-desktop`（真实 x86-64 内核）。

| 门禁 | 结果 |
|---|---|
| `make clean && make -j4` | 0 warnings；`hydrogen version` = `Hydrogen (H) 1.1.0` |
| `tests/run_tests.py` | **618 passed, 0 failed** |
| `tests/native_diff.py` | **403/403**（报告重新生成，`.hydro` 路径） |
| `tests/x64/run_x64_tests.py`（netns） | **307 passed, 0 failed** |
| `tests/x64_corpus_audit.py` | **200 = 199 matched / 1 unsupported / 0 failures** |
| `tests/stability_smoke.py` | **44 cases, 0 failures** |
| `tests/games/run_game_tests.py` | 本地 **38/0**；Windows 真机 **51/0** |
| `tests/windows/run_windows_tests.py` | 本地 **765/0**；真实 Windows **768/0** |
| `tests/tools/remote_run.py --suite x64`（真实 Windows，可运行夹具） | **173/0/0** |
| WSL2 真实 x86-64 内核 | x64 **220/0/0**；corpus **182/0/0** |
| `make test-dwarf` / `make test-pe64` | 272 / 10 fixtures · 3802 checks |
| `tests/release_check.py --full` | 见下"最终门禁" |

**最终门禁**（1.1.0 release 构建，ARM64 主机，`unshare -rn` 下运行）：`python3 tests/release_check.py --full` → **17/17 steps PASS**：build / fmt-check / run-tests 618/0 / golden-audit 403/403 / dwarf-selftest 272 / x64-suite 307/0 / x64-corpus 200=199/1/0 / stability 44/0 / large-frame 20 cases 0 failures / games 38/0 / win-structural 765/0 / remote-selftest 20/0 / x64-selftest ALL CHECKS PASSED / **sanitizers PASS（1552.8s，无报告）** / fuzz-smoke 270 runs 0 failures / x64-math 10,873 cases 0 mismatches / pe64-selftest 10 fixtures · 3802 checks 0 failures。

补充远程验证（同一 1.1.0 构建）：真实 Windows `run_windows_tests.py --host win` **768/0**、`run_game_tests.py --windows-host win` **51/0**、`remote_run.py --suite x64` 可运行夹具 **173/0/0**、`remote_run_selftest.py --windows-host win --windows-remote-dir F:/H/hydrogen-remote --wsl-host win` **23/0**；WSL2 真实 x86-64 内核：x64 **220/0/0**、corpus **182/0/0**。

**发布后验证（2026-12-20）**：GitHub Release <https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.1.0> 已创建（`isPrerelease=false`、`isDraft=false`）；从 release 源包 `hydrogen-1.1.0.tar.gz`（2,046,255 字节）解压后 `make -j4` 构建成功（`hydrogen version` = `Hydrogen (H) 1.1.0`）；`examples/hello.hydro` 在 ARM64 本机、x86-64 交叉构建 + qemu 运行、以及 Windows x86_64 交叉构建后在真实 Windows 主机通过 `remote_run.py --transport-test` 运行，输出均为 `Hello, Hydrogen!`（退出码 0）。

## 5. npm 分发

- npm 包：`@xiaxia212/hydrogen`（<https://www.npmjs.com/package/@xiaxia212/hydrogen>）；安装 `npm install -g @xiaxia212/hydrogen`，提供 `hydrogen` 命令。当前包包含 linux-arm64 预编译编译器 + Node 启动器（Node ≥16 仅用于启动器，编译器本身无 Node 依赖）。
- 包元数据（`npm/package.json`）绑定本仓库：`repository` = `git+https://github.com/XiaxiaStudio/hydrogen.git`、`homepage`、`bugs`、MIT 许可、`publishConfig.registry=https://registry.npmjs.org`。
- 打包容错：`prepack` 运行 `npm/scripts/prepare-package.js`，要求 `build/hydrogen version` 与 `package.json` 版本一致后复制到 `prebuilds/linux-arm64/hydrogen`；`npm/prebuilds/` 与 `*.tgz` 已加入 `.gitignore`。
- **发布结果（2026-12-20T11:40Z）**：`@xiaxia212/hydrogen@1.1.0` 已发布到 registry.npmjs.org，`dist-tags.latest = 1.1.0`；tarball shasum `4ed4296e3548137602bb2a0aff88b1037333a447`；从 registry 安装到临时 prefix 验证 `hydrogen version` = 1.1.0、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`；registry 元数据 repository/homepage/bugs 指向本 GitHub 仓库。
- 本地验证：`npm pack` 生成 5 文件 tarball；离线 `npm install -g ./xiaxia212-hydrogen-1.1.0.tgz` 后 `hydrogen version`、`hydrogen run examples/hello.hydro` 正常；启动器在缺少预编译二进制时退出码 127 并给出提示，编译错误退出码原样透传。
- 本机 PATH：`~/.local/bin/hydrogen` → `/home/xiaxia212/hydrogen/build/hydrogen`（`~/.local/bin` 已在 `~/.bashrc`/`~/.profile` 的 PATH 中）；测试 `bash -ic 'hydrogen version'` 与 `cd /tmp && hydrogen run ...` 通过，`env -i PATH=/usr/bin:/bin hydrogen build ...` 也能构建运行（不依赖外部工具链）。

## 4. 已知限制

与 1.0.0 相同（见 [RELEASE_NOTES_1.0.0.md](RELEASE_NOTES_1.0.0.md) §4）；此外：

- 1.0.0 的 `.hy` 文件在本版本不再被识别，无自动迁移脚本（简单批量改名即可；import 省略扩展名时无需改动内容）。
- GitHub 语言栏在 `github/linguist` 合入 Hydrogen 语言定义前不会显示 "Hydrogen"（新扩展名 `.hydro` 目前不被 Linguist 识别）；提交 Linguist PR 是可选的后续步骤。
- 交互桌面手动验证（Windows/Linux 真实窗口与音频）仍 pending 用户确认，同 1.0.0。
