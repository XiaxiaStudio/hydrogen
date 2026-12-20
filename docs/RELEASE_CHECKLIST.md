# 发布检查清单（1.0.0 及后续版本）

> 本文件是执行清单，不代表 1.0 已达到条件。1.0 的退出标准见 [1.0_PLAN.md](1.0_PLAN.md) §8；当前仍为 `0.5.0-dev` 预开发，**不提前发布 1.0**。
> 0.x 阶段仍保持 GitHub Release 为 pre-release；仅当 1.0 退出标准全部满足后才发布正式 `1.0.0`。

## 0. 发布前必须全部为 PASS

- [ ] 本地门禁：`python3 tests/release_check.py --full`（build / fmt / run_tests / native_diff / x64 suite / corpus audit / stability / large-frame / games 38 项 / Windows 765/768 项（本地/真机） / games 38 本地 / 51 Windows（含无头三示例 golden） / remote selftest 20 项 / dwarf 272 项 / x64 selftest / dwarf-selftest 272 项 / sanitizers / fuzz / x64-math / pe64-selftest）
- [ ] 远程门禁：`python3 tests/release_check.py --remote-host win --require-remote`（WSL2 真实 x86-64：x64 307、corpus 200；真实 Windows：W0–W5 夹具与 `tests/windows/run_windows_tests.py` 768 项、games Windows 51、x64 可运行 173）
- [ ] 1.0 L0 能力清单（[1.0_PLAN.md](1.0_PLAN.md) §3–§5、§11）：语言/类型系统、标准库、系统编程语言能力、应用/游戏 profile、Windows x86-64（W0–W5 已实现并真机验证）、工具链；未完成 L1 项在发布说明中明确列出
- [ ] 三目标验证：Linux ARM64（真实主机）、Linux x86-64（真实主机或 WSL2 真实内核 + 裸机记录）、Windows x86-64（SSH 真机）；平台差异与未支持项在 `docs/CROSS_PLATFORM.md` / `docs/SPEC.md` 公开记录
- [ ] 游戏/图形：`tests/games/run_game_tests.py` 本地 38 项、`--windows-host win` 51 项通过（三示例无头帧缓冲像素 golden 与 `--audio --audio-device null` 摘要真机逐字节一致）；Linux X11/ALSA 与 Windows GDI/WinMM **交互桌面手动验证记录**（SSH Session 0 下窗口/音频 API 成功但不可见/不可听，不算交互验证；Windows 真实窗口/音频交互验证 pending 用户确认）；音频输出为 L1，未完成项列入发布说明
- [ ] Windows 远程：`remote_run_selftest.py --windows-host win --wsl-host win` 全部通过；真实 Windows 上 H 生成的 exe 夹具/审计通过
- [ ] 稳定性：`tests/stability_smoke.py`、fuzz campaign、ASan/UBSan 无报告；已知限制公开记录（`docs/STABILITY.md`、`docs/X64_BACKEND.md`、`docs/SPEC.md`）
- [ ] 性能门禁：`benchmarks/RESULTS.md` 更新；相对 C++/Go/Java 无回归；发布说明包含真实数字与测量条件
- [ ] 文档：README/SPEC/CHANGELOG/ROADMAP/COMPILER/STABILITY/CROSS_PLATFORM/X64_BACKEND/WINDOWS_BACKEND/1.0_PLAN 计数与状态一致；文档链接有效
- [ ] 许可/贡献/发布说明：LICENSE、CONTRIBUTING、SECURITY（如适用）、发布说明与 0.x→1.0 迁移说明
- [ ] 自举决策记录：默认不纳入 1.0（决策门，1.x）；若用户要求纳入，按 1.0_PLAN §7 执行并重新评估门禁

## 1. 版本与元数据

- [ ] 版本号：`src/main.cpp`（help/version）、`src/lsp.cpp` serverInfo、README/CHANGELOG/1.0_PLAN 等从 `0.5.0-dev` 更新为 `1.0.0`（或相应版本）
- [ ] `CHANGELOG.md`：把 `0.5.0-dev` 整理为 `1.0.0` 条目，补齐新增/变更/移除/修复/已知限制/迁移说明
- [ ] `README.md`：安装/构建/用法/测试/基准/平台矩阵/限制与 1.0 范围一致
- [ ] `docs/SPEC.md` 与实现一致；LSP/fmt/包管理/测试文档一致
- [ ] `docs/ROADMAP.md`：1.0 完成状态与 1.x 计划
- [ ] Git 状态干净，main 与 origin/main 一致，CI/本地门禁通过

## 2. 构建与产物

- [ ] 从干净工作区构建：`make clean && make -j4`（无警告）；记录编译器/环境版本
- [ ] 运行全量本地与远程门禁并保存 `tests/release_check_report.md` 到发布说明附件（报告文件不入库）
- [ ] 验证源码包可构建：`git archive`/GitHub tarball 在临时目录解压后 `make -j4` + 最小 smoke
- [ ] 运行示例：ARM64/x64 Linux 示例、Windows 示例（远程验证）、游戏示例无头渲染
- [ ] 版本输出：`./build/hydrogen version` = 目标版本；`hydrogen --help` 正确

## 3. 打标签与发布

- [ ] 创建发布提交（版本号 + 文档），提交并推送 main
- [ ] `git tag -a vX.Y.Z -m "Hydrogen X.Y.Z"` 并推送 tag
- [ ] 生成发布说明（从 CHANGELOG 摘要 + 验证结果 + 已知限制 + 下载/安装说明）
- [ ] `gh release create vX.Y.Z`：1.0.0 为正式 release（**不加 `--prerelease`**）；0.x 保持 `--prerelease`
- [ ] 上传/核对产物（源码包由 GitHub 生成；如需二进制包，附 SHA-256）
- [ ] 验证发布页面：标题、tag、说明、链接（README/SPEC/CHANGELOG/CROSS_PLATFORM）、已知限制

## 4. 发布后验证

- [ ] 从 release 源码包重新构建并跑最小 smoke（ARM64 + x64 交叉 + Windows 远程 hello）
- [ ] 核对 tag 指向的提交与发布说明中的 SHA/计数一致
- [ ] 更新 Timeline/Goal 状态；只有 1.0 退出标准全部满足且发布完成后才标记 1.0 目标完成并暂停自动继续任务
- [ ] 记录遗留 L1/1.x 项与后续版本计划

## 5. 0.x 预发布补充（在 1.0 之前每次 0.x release）

- [ ] 保持 `0.x` 版本号与 `--prerelease`
- [ ] 不宣称“1.0 已发布/完成”；在发布说明中给出 1.0 剩余范围链接
- [ ] 与上一 0.x 的变更/测试计数/验证结果对比
