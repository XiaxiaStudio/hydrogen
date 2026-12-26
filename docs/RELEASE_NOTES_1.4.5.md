# Hydrogen (H) 1.4.5 发布说明

**发布日期**：2026-12-27 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF
**里程碑**：M2 语言扩展——`impl` 固有方法/`self`/静态关联函数与 `type` 别名；完整前端仍可由 hc 编译并保持 330/330 + 993/993 check JSON 一致。

## 亮点

1. **impl 固有方法与静态关联函数**
   - `impl Type { fn m(self, ...) -> T {...} fn new(...) -> Type {...} }` 支持用户 struct/enum（及非泛型别名目标）；首参 `self` 隐式 slot 0，值语义深拷贝、只读（`self.x=`/`self.nums.push` 拒绝）；`match self`、字段访问、方法链、返回 `self` 均支持。
   - 静态 `Type::new(...)` 与实例 `x.m(...)` 分开校验；unsafe 方法上下文检查；>8 总参数（含 self）走栈 ABI；无需新运行时/GC 改动。
   - 明确拒绝 trait/泛型 impl/泛型方法/内建类型 impl/`Self` 类型；重复方法、静态变体冲突、错误调用、非法 `self` 等诊断覆盖。
2. **type alias**
   - 非泛型别名：原始类型/Array/Option/Result/指针/struct/enum/Unit、链式与前向引用、字段/参数/返回/const/构造器/模式/`Type::static`/`impl Alias` 目标、import 可见；循环/重名/保留字/未知目标诊断。
3. **验证与自编译链**
   - `run_hc_checks.py` **569/569**（102 正夹具 + 10 helper + 10 负夹具 + 2 examples）；`fmt --check selfhost/src tests/selfhost/hc` 143 文件；M1 全语料 **993/993**（lexer 21/21、parser 4/4、AST 4/4、check 330+993）；`tests/run_tests.py` 618/618；`tooling` 46/46。
   - 自编译：`hc_x1==hc_x2==hc_x3`，**1,905,215 B，mode 755，sha256 `b85bca5ef1a0064219ec5bbce8bf07502ef02a8abae7910bba66bdf59c25f921`**；stage1 3.43s、stage2 36.19s、stage3 36.18s。
   - 完整前端 `check_dump.hydro`：stage0/stage1 hc 产物同为 1,955,295 B、sha256 `a375fb1a…`；官方 330/330、全语料 993/993 check JSON 逐字节一致（18.6s）。

## 已知限制

- 缺 traits/trait impl、泛型 fn/struct/enum/impl/方法、内建/原始类型 impl、`Self` 类型、闭包/迭代器、Map/Set/Box、type alias 泛型、FFI、线程/原子、format/assert/read_line、sin/cos 等、聚合整体打印/排序；接收者推断依赖 AST 静态类型 peek；保守 GC 256MiB 固定堆/单线程/raw_alloc 不作为根。
- 指针布局非 repr(C)/packed；import 循环拒绝；类型检查为子集检查器，非全部参考 sema 诊断；预编译二进制仍为 C++ 参考编译器；M2 全量门禁/1.5.0、x86_64/Windows 与 M3 语言增量待做。

## 发布结果（已验证）

- **发布提交/tag**：commit `7ea295d` / tag `v1.4.5`。
- **GitHub Actions**：npm-publish run [52025413887](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52025413887) 成功；selfhost-checks run [52025405813](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52025405813) success。
- **npm**：`@xiaxia212/hydrogen@1.4.5`，`dist-tags.latest = 1.4.5`，SLSA provenance，gitHead `7ea295d3878eb98daebdc29df18a5994d25f6e9b`（传播延迟后重查可见）。
- **GitHub Release**：`v1.4.5`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.5），资产 `xiaxia212-hydrogen-1.4.5.tgz`。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm145 @xiaxia212/hydrogen@1.4.5` → `hydrogen version`=1.4.5，`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地构建回归**：`/tmp/hbuild145/hydrogen`：`run_tests.py` 618/618、tooling 46/46。
