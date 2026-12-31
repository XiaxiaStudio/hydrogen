# Hydrogen (H) 1.4.16 发布说明

**发布日期**：2027-01-01 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF（本版未做 Windows 真机验证）
**里程碑**：M2 系统/布局/Json/钩子；tests/run 调查 129/134 通过、0 mismatch（剩余 FFI 3、TCP 2）。

## 亮点

1. **repr 感知布局**：`#[repr(C)]`、`#[repr(packed)]`、`#[repr(align(N))]`（可组合）的 struct 布局模型，`size_of`/`align_of`/`offset_of` 与参考一致；新布局字段加载/存储/描述符；默认 struct 程序保留原 8 字节路径，`check_dump` 字节不变。
2. **`#[panic_handler]`**：签名/返回 `Never`/重复/位置诊断；所有 panic 入口（assert、越界、除零、OOM 等）分发到自定义处理器；处理器入口临时禁用自定义分配器以便格式化打印。
3. **`Allocator` + `#[global_allocator]`**：alloc/dealloc 校验、工厂调用、hook 启动、GC 禁用、reference-rounded hook 尺寸、OOM 路径、数组增长 dealloc；仅当程序声明 Allocator impl/工厂时注册。为 hc 堆上的 hook/计数包装（非 arena 替代，raw_alloc/raw_free 绕过）。
4. **Json**：`Json` 类型、json_* 内建、方法、格式化/相等、parse/stringify/pretty；按需发射 JSON 运行时（raw 16 字节 tagged 节点）；float 使用 hc 既有格式化（极端精度/量级与参考有边界差异）。
5. **测试**：`run_hc_checks.py` **1623/1623**（203 正 + helpers + 301 负 + 2 examples + stress）；fmt selfhost/src+tests/selfhost/hc **523**（全仓 1377）；M1 语料 **1373/1373**（lexer 21/21、parser 4/4、AST 4/4、check 330+1373）；run_tests 618/618；tooling 46/46；diag 375；fuzz 300；tests/run 调查 **129/134 通过 / 5 编译失败（FFI 3、TCP 2）/ 0 mismatch**。
6. **自编译**：**fix1==fix2==fix3 2,787,025 B、sha256 `475eef466ef5daf59232637bd4ffd66f3ef1108a2751d6b370a25d181bccdc2a`**（v1.4.15 bootstrap 104s；fix2 107s；fix3 105s）；v1.4.12 种子门禁 stage1 hc 2,787,041 B `8b6dbf08…`；官方门禁两 seed 全通过；check_dump 仍 **1,968,987 B、`9fb9d5359e276e4fe84eba15bec0a0cecd8e37e6b323de295e78a2e0daebc570`**（330+1373 两阶段一致）。

## 已知限制

- 自定义分配器为 hc 堆上的 hook/计数包装：GC 禁用，不替代 arena；dealloc 仅在数组增长触发，`raw_alloc`/`raw_free` 绕过；通用回收不调用 dealloc。panic handler 入口临时禁用分配器。
- Json float 使用既有格式化而非最短往返，极端精度/高量级整数与参考不同，`1e-400` 被拒绝。
- 剩余 5 个 tests/run 夹具：`ffi_abi_aapcs64`、`ffi_demo`、`ffi_link_name`、`stdlib_httpc`、`tcp_repeated_connect`（下一任务 FFI/TCP）。
- Windows 真机验证按用户要求暂停；`x86_64-windows` 目标未做真机确认。
- const dyn、supertraits/泛型 trait/关联类型默认值、lock poisoning/AtomicI*/AtomicPtr/timed Condvar、H 实现 CLI/工具链、x86_64/Windows 后端与 M3 语言增量仍待后续。

## 发布结果（已验证）

- **发布提交/tag**：commit `2ab7864` / tag `v1.4.16`。
- **GitHub Actions**：npm-publish run 53005613155 成功；selfhost-checks run 53005597849 **success**（v1.4.12 H bootstrap → stage1 门禁，330+1373 两阶段一致，check_dump `9fb9d535…`）。
- **npm**：`@xiaxia212/hydrogen@1.4.16`，`dist-tags.latest = 1.4.16`，SLSA provenance，gitHead `2ab78645bb8d7badc386cdc1201d938b1e97c394`。
- **GitHub Release**：`v1.4.16`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.16），资产 `xiaxia212-hydrogen-1.4.16.tgz` 与 `hc-aarch64-linux`（2,787,041 B，sha256 `8b6dbf08d6c244e29aed87c5705419c7a472e8fabb38f35b61fe39b4527817be`；下载核验通过）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm1416 @xiaxia212/hydrogen@1.4.16` → `hydrogen version`=1.4.16、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地构建回归**：`/tmp/hbuild1417/hydrogen`：`run_tests.py` 618/618、tooling 46/46；`run_hc_checks.py --compiler /tmp/hbuild1416/hydrogen` 独立验证 1623/1623、M1 1373/1373、tests/run 调查 129/134、fixpoint 475eef46 独立复测。
