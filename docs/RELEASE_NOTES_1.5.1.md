# Hydrogen (H) 1.5.1 发布说明

**发布日期**：2027-01-01
**发布标签**：`v1.5.1`
**类型**：npm 分发包补全（语言/运行时/编译器后端行为与 1.5.0 相同）

## 为什么有 1.5.1

1.5.0 的 npm 包只包含编译器二进制，用户安装后没有 `examples/`、`stdlib/`、`docs/`，无法直接运行官方示例（尤其是 `examples/gui_demo.hydro` 依赖 `../stdlib/gfx/`）；单独下载示例文件也会因相对导入找不到 `stdlib` 而失败。1.5.1 把仓库的用户态资源直接打进 npm 包，**安装后无需克隆仓库即可运行示例、查看标准库和文档**。

## 变更内容

- **npm 包新增资源**（`npm/package.json` 的 `files`）：
  - `examples/`（42 个文件，约 0.13 MB）：`hello.hydro`、`gui_demo.hydro`、`games/`、`learn/` 等。
  - `stdlib/`（34 个文件，约 0.30 MB）：标准库与 `stdlib/gfx/` 及 Linux/Windows FFI 头文件。
  - `docs/`（71 个文件，约 2.25 MB）：`SPEC.md`、`DIAGNOSTICS.md`、`learn/`、`CHANGELOG.md`、历史发布说明等。
- **打包流程**：`npm/scripts/prepare-package.js` 在 `prepack` 阶段从仓库根复制上述目录到 npm 包内（跳过 `__pycache__`/`.DS_Store`），并校验两个预编译编译器版本与 `package.json` 一致；`npm pack`/发布无需手工复制。
- **包内 README 重写**：更新到 1.5.1，补充 `examples/`/`stdlib/`/`docs/` 说明、如何用 `npm root -g` 定位包根、`gui_demo.hydro` 的 Linux/Windows 构建与无头运行命令，以及 1.5.0 语言特性（泛型 trait、const 泛型、`Map::<K,V>::new`、async/await）与未实现的 `Iterator` 设计门。
- **版本号**：`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json` 同步为 **1.5.1**；H 自举源码/文档保持 1.4.26 冻结，不随包发布。
- **仓库 `.gitignore`**：忽略 `npm/examples/`、`npm/stdlib/`、`npm/docs/` 等打包时生成的副本。

## 使用方式（安装 1.5.1 后）

```bash
npm install -g @xiaxia212/hydrogen@1.5.1
hydrogen version    # Hydrogen (H) 1.5.1

PKG="$(npm root -g)/@xiaxia212/hydrogen"
hydrogen run "$PKG/examples/hello.hydro"
ls "$PKG/examples" "$PKG/stdlib" "$PKG/docs"
```

Windows PowerShell：

```powershell
$pkg = Join-Path (npm root -g) '@xiaxia212\hydrogen'
hydrogen run "$pkg\examples\hello.hydro"
hydrogen build "$pkg\examples\gui_demo.hydro" --target=x86_64-windows `
  -o HydrogenGuiDemo.exe --include "$pkg\stdlib\gfx\win32_min.h" `
  --link kernel32 --link user32 --link gdi32 --link winmm
.\HydrogenGuiDemo.exe --headless --frames 2 --out .
```

Linux 无头运行 `gui_demo`（X11/ALSA 参数仍必须带，程序参数放在 `--` 后）：

```bash
PKG="$(npm root -g)/@xiaxia212/hydrogen"
hydrogen run "$PKG/examples/gui_demo.hydro" \
  --include "$PKG/stdlib/gfx/x11_min.h" --include "$PKG/stdlib/gfx/alsa_min.h" \
  --link X11 --link asound -- --headless --frames 2 --out /tmp
```

> 入口文件始终是传入的路径；示例里的 `import "../stdlib/gfx/..."` 按示例文件自身位置解析，不会用 npm 包内文件替换用户当前目录的同名文件。

## 验证（2027-01-01）

- **构建**：Linux ARM64 `build/hydrogen` 1.5.1（**4,698,888 B**，sha256 `01fb769c150495938f9397977e1e28995e75abcdaae30ed088e1c247141063d5`）；MinGW-w64 GCC 14-posix 交叉构建 `build/win/hydrogen.exe` 1.5.1（**8,523,302 B**，sha256 `21ef341f78de7b115d7ffd87aa446a28825d6bb881bd372144ae8747e90b6191`）。
- **本地全量门禁**：`python3 tests/release_check.py --skip-build`（QEMU/X64_TOOLS 已配置）**18/18 步全部通过**：run_tests **742/742**、tooling **46/46**、learn **13/13**、agent_eval **25/25**、runtime-safety **12/12**、GC ARM64 **14/14** + x64 **34/34**、golden-audit **496/496**、DWARF **272/272**、x64 suite **309/309**、x64-corpus **231（0 failures）**、stability 44、large-frame 20、games **38/38**、win-structural **765/765**、remote-selftest 20、x64-selftest ALL CHECKS PASSED；fmt 干净。
- **Windows 云端**：`build/win/hydrogen.exe` 1.5.1 在 winsrv 运行 host 测试 **62/62 通过**（TEMP/TMP 指向已排除的 `C:\H\hydrogen-remote\tmp`，规避 Defender 对默认临时目录 exe 的误报）；`--version` 显示 1.5.1。
- **npm 本地预检**：`npm pack` 得到 `xiaxia212-hydrogen-1.5.1.tgz`（**6,022,299 B**，153 个文件，sha256 `b8be711ffae188b1993ce521a73efb6b5f2c57fd79babcc8dbdf8b2881c87380`）；包内含 `examples/` 42 文件、`stdlib/` 34 文件、`docs/` 71 文件。安装本地 tarball 到 `/tmp/npmtest151` 后 `hydrogen version` = 1.5.1、`hydrogen run <pkg>/examples/hello.hydro` 输出 `Hello, Hydrogen!`；用包内 `gui_demo.hydro` + 包内 FFI 头/标准库无头运行 2 帧成功（`hash=751b61435811749a`，与 1.5.0 仓库示例一致）。
- **CI**：Reference compiler checks run **53159801222**（main，commit `fc01706`）success（约 77 s）。
- **npm-publish**：run **53160071236**（tag `v1.5.1` 触发，15:38:58Z→15:40:44Z，约 1m46s）success；Linux ARM64 + Windows x64 预编译构建、npm 打包（154 文件，包内 6.0 MB）、Trusted Publishing + provenance 与 GitHub Release 创建均完成。
- **npm 发布**：`@xiaxia212/hydrogen@1.5.1`（`latest=1.5.1`）；gitHead `fc0170675b05418977111f6f24679b23bcde03fa`，shasum `4f0a608e669d128f39457dd37e4ab02df874b2ed`，integrity `sha512-jaGWnf8TfpcX9OFk+kPcVO1WmVsmqX+YCV3qjqmfo3RWh4MxFVZ31bXAaEsfZBdFUlDulARXFm5mbY3AfrS8XA==`；registry tarball **5,972,080 B**，sha256 `e716e05811358965b9188dd6fc09bf76fbc08ee18219c2991d93bd03556658d5`。
- **GitHub Release**：`v1.5.1` 已创建（非草稿/非预发布，`https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.5.1`），资产 `xiaxia212-hydrogen-1.5.1.tgz`（5,972,080 B，sha256 `e716e058…`，与 npm registry tarball 一致；154 个文件）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm151 @xiaxia212/hydrogen@1.5.1` 成功；`hydrogen version` = `Hydrogen (H) 1.5.1`；包内 `examples/hello.hydro` 运行输出 `Hello, Hydrogen!`；包内 `gui_demo.hydro` + 包内 `stdlib/gfx` 无头 2 帧成功（hash `751b61435811749a`）；包内含 `examples/`、`stdlib/`、`docs/`。
- 本地预检 tarball（仅记录）：6,022,299 B、153 文件、sha256 `b8be711f…`；CI 产物与 registry/Release 资产一致。
- 发布后文档回填提交不移动 `v1.5.1` 标签；GitHub Release notes 同步更新为最终版。

## 已知限制（未变化）

- npm 包仅支持 **Linux ARM64** 与 **Windows x64** 宿主（Linux x64/macOS/Windows ARM64 需源码构建）。
- H 自举编译器不随包发布（冻结为实验性/后续）；1.5.1 不包含用户 `Iterator`/`IntoIterator` 实现。
- async 为线程支持的首版最小实现（每任务 2 线程 + 1 ms 轮询）；详见 1.5.0 发布说明与 `docs/SPEC.md`。
