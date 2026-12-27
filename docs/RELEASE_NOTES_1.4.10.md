# Hydrogen (H) 1.4.10 发布说明

**发布日期**：2026-12-27 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF
**里程碑**：M2 静态 traits——trait 声明/实现、默认方法、泛型约束、关联类型与投影；a64 32 位代码缓冲降低自编译 heap。

## 亮点

1. **静态 traits**：trait 声明/impl（struct/enum/Int/Float/Bool/String/Box<T>）、default 方法/覆盖/Self、泛型 bounds（多约束/调用/实例化检查）、固有/内建/trait 方法优先级、泛型 impl/方法模板与目标匹配、trait/impl 签名与默认体深度校验及重复/缺失/误用诊断。
2. **关联类型**：声明/约束/impl 绑定/泛型 impl 绑定；本地/限定/嵌套/`Self` 投影；字段/别名/签名投影；递归/缺失/歧义检查。
3. **编译器内存优化**：a64 32 位 word 代码缓冲 + 原始 string-table 指针，降低自编译峰值 heap；输出 ELF 字节不变。
4. **验证**：`run_hc_checks.py` **1067/1067**（5 新正 + 40 新负夹具）；fmt selfhost/src+tests/selfhost/hc **334**（全仓 1188）；M1 全语料 **1184/1184**（lexer 21/21、parser 4/4、AST 4/4、check 330+1184）；`run_tests.py` 618/618；上游 trait 运行夹具 12/13 匹配参考（独立复测 12/12 PASS）；trait compile_fail needle 30/42 匹配。
   - check_dump 同 sha `6a8862b8160a04ea7021b0714e1dec40297bd54b5d3cedc9397a5a460fae3346`（1,968,723 B；stage0/stage1 一致；330/330 + 1184/1184）。
   - 自编译 fixpoint：**g1==g2==g3（2,441,969 B，sha256 `ef1d25eb7b86430ffc76ed984552f144262cb4e5265b4273af20a8c123315dd1`，79/79/81s）**；新 hc 绝对路径自编译 77.85s 产同 sha；官方 `run_hc_frontend_checks.py --with-stage1` 通过。

## 已知限制

- `dyn Trait` 对象延后（显式拒绝 `dyn trait objects are not supported in this slice`；无 vtable/object-safety/coercion）；supertraits、泛型 trait 声明、关联类型默认值仍 parser 拒绝；Allocator/global_allocator hooks 未支持；generic impl body 提前校验导致一处诊断与参考不同。
- 旧 1.4.9 fixpoint hc 直接编译最终源码在本机 256MiB heap 下 OOM（32MiB 连续旧 code buffer）；经 inter2（`5038a6bf…`，由预格式化快照 + 当前 a64 构建）过渡到 g1；自举新 hc 绝对/相对自编译均正常；本机 8GB 参考 stage0 自编译 OOM，CI 标准链验证。
- 上游 `set_elements` 仍受 const Set 延后影响；const Set/Map、FFI/线程、CLI/工具链、x86_64/Windows、M3 2.0 增量与既有保守 GC 256MiB/单线程/raw_alloc/指针布局/预编译二进制为 C++ 参考等限制不变。

## 发布结果（已验证）

- **发布提交/tag**：commit `f9ff407` / tag `v1.4.10`。
- **GitHub Actions**：npm-publish run [52072670875](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52072670875) 成功；selfhost-checks run [52072665362](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52072665362) success（标准参考 stage0 自编译链、1067 hc 夹具、1184 全语料、前端 stage0+stage1 门禁）。
- **npm**：`@xiaxia212/hydrogen@1.4.10`，`dist-tags.latest = 1.4.10`，SLSA provenance，gitHead `f9ff407c3602a9404e8aa92b93b97322dab40290`（传播延迟后重查可见）。
- **GitHub Release**：`v1.4.10`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.10），资产 `xiaxia212-hydrogen-1.4.10.tgz`。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm1410 @xiaxia212/hydrogen@1.4.10` → `hydrogen version`=1.4.10、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地构建回归**：`/tmp/hbuild1410/hydrogen`：`run_tests.py` 618/618、tooling 46/46。
