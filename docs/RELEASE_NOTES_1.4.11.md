# Hydrogen (H) 1.4.11 发布说明

**发布日期**：2026-12-27 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF
**里程碑**：M2 dyn Trait 对象——vtable 动态分发、期望类型 coercion、全类型位置、值语义/GC、相等/格式化、对象安全诊断。

## 亮点

1. **dyn Trait 类型/coercion**：`dyn Trait` 覆盖局部/参数/返回/字段/枚举/Array/Option/Result/Map/Set/Box/别名/泛型实参/裸指针/闭包/函数值/嵌套；期望类型驱动 coercion 深克隆 payload 到 16 字节 GC cell；同 dyn 恒等、跨 dyn/缺 impl 诊断；泛型 bound 与包装 payload。
2. **vtable 动态分发**：`(trait, concrete)` 表含 type id/clone/eq/str thunks/方法表；支持 default/override、收/返 dyn、`Array<dyn>`、>8 参数、Float payload、空 trait、多 trait 同名方法、链式 dyn 返回、裸指针接收者、泛型 `T=dyn`。
3. **值语义/相等/格式化**：深克隆贯穿复合与 Box/Map/Set；dyn-aware collection runtime 仅在源码含 dyn 时附加；相等规则（不同具体类型 false；同类型可比较结构相等含嵌套 dyn；不可比较同类型受控 panic exit 101）；payload 递归格式化/`<unprintable>`/嵌套。
4. **对象安全诊断**：关联类型、泛型方法、Self 参数/返回/嵌套、未知/非 trait、trait-as-type、coercion、方法可见性、ordering、Map key、impl 目标、接收者变异；定位到 dyn token。
5. **验证**：`run_hc_checks.py` **1141/1141**（4 正 + 27 负夹具）；fmt selfhost/src+tests/selfhost/hc **365**（全仓 1219）；M1 全语料 **1215/1215**（lexer 21/21、parser 4/4、AST 4/4、check 330+1215）；`run_tests.py` 618/618；上游 dyn 运行夹具 3/4（`dyn_trait_value_semantics` 受 Channel 阻断）、13/13 dyn compile_fail 匹配；上游 trait 12/13（set_elements 受 const Set 影响）。
   - check_dump 同 sha `6a8862b8160a04ea7021b0714e1dec40297bd54b5d3cedc9397a5a460fae3346`（1,968,723 B；stage0/stage1 一致；330/330 + 1215/1215）。
   - 自编译 fixpoint：**hc1==hc2==hc3（2,512,265 B，sha256 `8dbb2990b2e029f543c46c7e6b88f0642572e380e2cb473e77fc535f6f1bbcff`，≈81–83s）**；官方 `run_hc_frontend_checks.py --with-stage1` 通过。

## 已知限制

- `const dyn Trait` 不支持（常量仅 Int/Bool/String；参考接受）；supertraits、泛型 trait 声明、关联类型默认值仍 parser 拒绝；Allocator/global_allocator hooks 未支持；`Channel` 内建未支持阻断 `dyn_trait_value_semantics`；`generic_trait_method_arg_mismatch` 诊断差异。
- const Set/Map、FFI/线程、CLI/工具链、x86_64/Windows、M3 2.0 增量仍待做；本机 8GB 参考 stage0 自编译 OOM，CI 标准链验证；既有保守 GC 256MiB/单线程/raw_alloc/指针布局/预编译二进制为 C++ 参考等限制不变。

## 发布结果

- **发布提交/tag**：commit `b2fe263` / tag `v1.4.11`。
- **npm-publish**：run 52079909869 成功；npm `@xiaxia212/hydrogen@1.4.11`（provenance）、GitHub Release `v1.4.11` 附 `xiaxia212-hydrogen-1.4.11.tgz`。
- **selfhost-checks**：run 52079902032 **失败**于 `M2 hc-built full frontend differential (stage0 + stage1)` 的 stage1 自编译（`panic: out of memory`）：旧 `raw_alloc` sticky 关闭参考 GC，参考 stage0 hc 编译 1.4.11 的 hc.hydro 超过 CI 8GB。
- **修复**：1.4.12 引入 `raw_alloc_keepgc` 并迁移自举 arena，标准 stage0/stage1 门禁恢复（见 RELEASE_NOTES_1.4.12.md）。
