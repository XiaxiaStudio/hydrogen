# Hydrogen (H) 1.4.12 发布说明

**发布日期**：2026-12-27 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF
**里程碑**：M2 bootstrap 修复——`raw_alloc_keepgc` 保持 GC 开启，修复参考 stage0 hc 自编译 OOM 并恢复 CI stage0/stage1 门禁。

## 亮点

1. **`raw_alloc_keepgc` 内建**：unsafe；与 `raw_alloc` 相同的 mmap 原始块语义（16 字节对齐、零初始化、与 `raw_free` 兼容、独立于 H 堆/全局分配器），但不设置 GC sticky 关闭；块仍在 GC 区域表之外、不被扫描。
2. **自举 arena 迁移**：`parser.hydro`/`types.hydro`/`sema.hydro` 的整数 arena 使用 `raw_alloc_keepgc`；参考 stage0 hc_h 编译 hc.hydro 时参考 GC 保持开启，内存大幅下降（本机 8GB 与 CI 8GB 不再 OOM）；`raw_alloc` 既有关闭 GC 行为与 `tests/gc` 期望不变。
3. **实现面**：参考 C++ sema、ARM64 `native_runtime`/`native_codegen`、x86-64 Linux `x64_gc`/`x64_codegen`（Windows 随 `raw_alloc` 拒绝）；H sema；`hc`（作为 `raw_alloc` 别名）。
4. **验证**：`run_hc_checks.py` **1141/1141**；`run_tests.py` 618/618；tooling 46/46；fmt selfhost/src+tests/selfhost/hc **365**（全仓 1219）；M1 全语料 **1215/1215**（lexer 21/21、parser 4/4、AST 4/4、check 330+1215）。
   - 自编译：参考 stage0 hc_h → hc1 **122.72s**（本机 8GB 成功）；hc1 → hc2 84s；**hc1==hc2 2,512,649 B、sha256 `df978b3a78f9137d98626c36aac246dacb174514dea69d22af0d7a845c7ec080`**。
   - 官方 `run_hc_frontend_checks.py --with-stage1` 全通过：stage0 hc 编译 check_dump 45.25s、stage1 自编译 122.72s、stage1 check_dump 37.57s；stage0/stage1 check_dump 同 sha `9fb9d5359e276e4fe84eba15bec0a0cecd8e37e6b323de295e78a2e0daebc570`（**1,968,987 B**；330/330 + 1215/1215；sha/大小因 keepgc 内建字面量变化，行为/输出不变）。
   - `raw_alloc_keepgc` 手工 ARM64 运行验证通过；x64 ELF 构建成功（本机无 qemu，未运行）。

## 修复的 1.4.11 问题

- 1.4.11 selfhost-checks run 52079902032 在 stage1 自编译失败：旧 `raw_alloc` sticky 关闭参考 GC，参考 stage0 hc 编译 hc.hydro 峰值超过 CI 8GB；1.4.12 以 keepgc arena 修复。1.4.11 的 npm/GitHub Release 本身已成功发布。

## 已知限制

- const dyn、supertraits/泛型 trait/关联类型默认值/Allocator hooks、const Set/Map、FFI/线程、CLI/工具链、x86_64/Windows、M3 2.0 增量仍待做；既有保守 GC 256MiB/单线程/raw_alloc 不作为根/指针布局/预编译二进制为 C++ 参考等限制不变。

## 发布结果（已验证）

- **发布提交/tag**：commit `da9d467` / tag `v1.4.12`。
- **GitHub Actions**：npm-publish run 52082661941 成功；selfhost-checks run 52082654979 **success**（3m52s：标准参考 stage0 在 keepgc 下自编译 hc.hydro + stage0/stage1 前端门禁，1141 hc 夹具 + 1215 语料）。
- **npm**：`@xiaxia212/hydrogen@1.4.12`，`dist-tags.latest = 1.4.12`，SLSA provenance，gitHead `da9d467b50f7737b30725d45eed79617231b5652`。
- **GitHub Release**：`v1.4.12`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.12），资产 `xiaxia212-hydrogen-1.4.12.tgz`。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm1412 @xiaxia212/hydrogen@1.4.12` → `hydrogen version`=1.4.12、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地构建回归**：`/tmp/hbuild1412/hydrogen`：`run_tests.py` 618/618、tooling 46/46、`run_hc_checks.py` 1141/1141。
