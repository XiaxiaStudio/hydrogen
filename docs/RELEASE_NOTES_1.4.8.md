# Hydrogen (H) 1.4.8 发布说明

**发布日期**：2026-12-27 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF
**里程碑**：M2 泛型单态化——泛型函数、泛型 struct/enum、泛型固有 impl/方法、特化/部分 impl 与显式类型实参。

## 亮点

1. **泛型函数**：多类型参数、递归/互递归、泛型调用泛型、Array/Option/Result/Box/指针/函数类型实参、闭包/高阶回调、期望函数类型下的泛型函数值、单态化缓存；声明期未实例化也检查签名/体；多态递归上限 32。
2. **泛型 struct/enum**：推导/显式构造、多参数/嵌套泛型、别名到实例化、模式、格式化/相等/克隆/描述符/GC、经 Box 的递归；直接/增长值递归与多态递归嵌套诊断。
3. **泛型 impl/方法**：`impl<T> W<T>`、特化 `impl W<Int>`、部分 `impl<T> W<Option<T>>`、泛型方法/静态关联函数/普通类型上的泛型方法、重复方法/接收者/目标匹配诊断；impl 目标/模板字段/变体声明期校验。
4. **显式类型实参**：自由调用 `f::<T>(...)` 支持（hc 扩展；参考拒绝所有用户显式类型实参，差异已知并记录）；方法 turbofish 同参考 parser 拒绝。
5. **验证**：`run_hc_checks.py` **822/822**（4 新正夹具 + 24 新负夹具）；fmt 全仓 **1085 文件**；M1 全语料 **1081/1081**（lexer 21/21、parser 4/4、AST 4/4、check 330+1081）；`run_tests.py` 618/618。
   - `check_dump` 同 sha `6a8862b8160a04ea7021b0714e1dec40297bd54b5d3cedc9397a5a460fae3346`（1,968,723 B；stage0/stage1 一致；330/330 + 1081/1081）。
   - 自编译 fixpoint：1.4.7 fixpoint `/tmp/hc_b2`（`a84e3878…`）→ **g1==g2==g3（2,184,985 B，sha256 `4395f3419704f8271bea6f0054300fc44c94bde9debdade05b6de16dd44a4bce`，53.63/53.62/53.60s）**。

## 已知限制

- 未实现 traits/trait impl/已声明 trait bounds（trait 声明直接拒绝；未知 trait 报 unknown trait）、dyn Trait、关联类型/projection、where 子句、const 泛型、泛型类型别名声明、方法 turbofish；M1 H 前端对特化 impl 错误接收者诊断与参考不同（该负夹具为 `.hydro.txt`）。
- hc 接受自由显式 `f::<T>`（参考拒绝）；既有保守 GC 256MiB 固定堆/单线程/raw_alloc 不作为根、指针布局/无 repr、预编译二进制为 C++ 参考等限制不变。
- 本机 8GB 上参考 stage0 hc 自编译仍 OOM（约 7.0GB 峰值）；标准参考 stage0 链由更大内存 CI runner 验证（1.4.7 run 52040579807 通过）。

## 发布结果（待验证）

- 推送 `v1.4.8` tag 后补充 GitHub Actions run、npm provenance/latest、GitHub Release 与 registry 安装验证结果。
