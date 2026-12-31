# Hydrogen (H) 1.4.18 发布说明

**发布日期**：2027-01-01 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF（本版未做 Windows 真机验证）
**里程碑**：M2 宿主 OS 原语（参考+H）与 hc CLI 阶段 1；tests/run 142/142、M1 1414 语料一致。

## 亮点

1. **宿主 OS 内建（参考 + H 自举编译器）**：`read_dir`/`is_file`/`is_dir`/`create_dir_all`/`create_dir`/`remove_dir_all`/`remove_file`/`chmod`/`cwd`/`canonical_path`/`self_exe_path`/`host_target`/`read_stdin`/`run_inherit`/`capture_process` + 内建 `ProcessOutput`（`exit_code/stdout/stderr/timed_out`）、`temp_dir`/`process_id`；aarch64-linux/x86_64-linux 完整实现，Windows 编译期明确拒绝（见 `docs/SPEC.md` §9.1）。8 组 `tests/run/host_*` 金标。
2. **H 运行时**：`hc_host_src.hydro` syscall-only 实现（getdents64、newfstatat、mkdirat/unlinkat/fchmodat、canonical_path via O_PATH+`/proc/self/fd`、PATH 查找与 ENOEXEC `/bin/sh` 回退、`capture_process` 四管道 ppoll/非阻塞大 I/O/timeout SIGKILL→124/SIGPIPE 保护）；按需附加，默认/check_dump 代码路径不变。
3. **hc CLI 阶段 1**：`version`/`help`/`build`/`check`/`run`；选项解析、人类与 JSON 诊断（no-main 文案）、`check` 语义扫描、`build` 默认输出、`run` 缓存 `.hydrogen/run/<stem>`、stdin/`--` 参数/退出码传播、移除选项报错；8 个 H 宿主正夹具 + 4 个负夹具；`run_cli_checks.py` **15/34**（其余 19 项为 fmt/doc/explain/doctor/tour/new/init/test/project/MCP/LSP 及 x86_64 build 延后项）。
4. **验证**：tests/run **142/142**（0 CF、0 mismatch）；run_tests **634/634**；tooling 46/46；x64 套件 **307/307**（qemu 复核）；`run_hc_checks.py` **1725/1725**；M1 **1414** 语料（lexer 21、parser 4、AST 4、check 338+1414、diag 375、fuzz 300）；fmt 全仓干净；修复 `run_check_checks.py` 未向 `run_selfhost_diff.py` 传递 `--reference` 的缺陷。
5. **自举/门禁**：fix1==fix2==fix3 **2,926,737 B、sha256 `75e68db7b69ecdb1d6f21c12fad1dbc3213dadf9765c427e40f9c06542ad525f`**（boot-1417 109s/121s/121s；负责人独立 stage1 108.8s 同 sha）；seed12 门禁 hc_h1 **2,926,745 B `ccf3fb99…`**；check_dump **1,976,219 B `0fb5dbe00e965a99645a8142c557e1b02af1640b95809e427897f74f8b45f9c7`**（官方 338+全语料 1414 两阶段一致；因 H sema 注册 ProcessOutput/宿主内建而较 1.4.17 的 `9fb9d535…` 增大）；两 seed 门禁通过/官方 check_dump 一致。

## 已知限制

- hc `check` 复用 hc 编译管线并附加 dummy main（为无 main 文件做语义检查），尚未替换为独立 `check_dump`/H sema 前端；codegen-only 限制与部分诊断分类可能与参考不同。
- hc `run` 通过既有 `exec` shell 包装器执行子进程，stdout/stderr 在结束后回放（非实时交织）、stderr 尾换行归一化；缓存路径 `.hydrogen/run/<stem>`（非哈希后缀）；import 搜索路径/项目模式未实现；build/run 目前仅支持 aarch64-linux；x86_64 build 拒绝。
- H 宿主 runtime 仅 aarch64-linux syscall；用户自定义 `ProcessOutput` 在 hc 得到重名错误而非参考的 reserved 诊断；FFI+线程、TCP DNS 等沿用 1.4.17 限制；Windows 真机测试暂停。
- `run_cli_checks.py` 19 项延后场景属于 task-88/89 范围（fmt/doc/explain/doctor/tour/new/init/test/project/MCP/LSP、x86_64 build）。

## 发布结果（已验证）

- **发布提交/tag**：commit `ce00c1f` / tag `v1.4.18`。
- **GitHub Actions**：npm-publish run 53025595052 成功；selfhost-checks run 53025587030 **success**（v1.4.12 H bootstrap → stage1 门禁，338+1414 两阶段一致，check_dump `0fb5dbe0…`）。
- **npm**：`@xiaxia212/hydrogen@1.4.18`，`dist-tags.latest = 1.4.18`，SLSA provenance，gitHead `ce00c1f9df843e09df70288e221bf6cc50006d48`。
- **GitHub Release**：`v1.4.18`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.18），资产 `xiaxia212-hydrogen-1.4.18.tgz` 与 `hc-aarch64-linux`（2,926,745 B，sha256 `ccf3fb99e7a69580b277a94f1bd9540ac00dca8c82ab88f1c1ca9e666f510870`；下载核验通过）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm1418 @xiaxia212/hydrogen@1.4.18` → `hydrogen version`=1.4.18、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地验证**：`/tmp/hbuild1418rel/hydrogen`（1.4.18）：run_tests 634/634、tooling 46/46；独立复测 run_hc_checks 1725/1725、tests/run 142/142、x64 307/307（qemu）、M1 338/338+1414/1414（修复后的 `run_check_checks.py --compiler --full-corpus`）；独立 stage1 自编译 2,926,737 B `75e68db7…`（108.8s）。
