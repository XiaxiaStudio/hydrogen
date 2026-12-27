# Hydrogen (H) 1.4.9 发布说明

**发布日期**：2026-12-27 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF
**里程碑**：M2 集合与迭代器——内建 Map<K,V>、Set<T>、Iterator<T> 核心与适配器、IterPair/Indexed、for-in 迭代。

## 亮点

1. **Set<T>**：字面量/`Set::new()`（推断 + turbofish）、insert/remove/contains/len/is_empty/clear/values/iter/into_iter、len(set)、插入顺序、结构相等/NaN、深克隆/GC、`Set([..])` 格式化、元素/键规则与递归检查。
2. **Map<K,V>**：字面量、insert/get/contains_key/remove/clear/keys/values/len/is_empty/iter/into_iter/keys_iter/values_iter、len(map)、索引读写/复合赋值/字段 lvalue 变异、缺失 key panic、IterPair<A,B>、结构相等/格式化/深克隆/GC、闭包/函数值 value、键规则。
3. **Iterator<T>**：Array/String/Set/Map/range 的 iter/into_iter 快照；next/collect/map/filter/filter_map/fold/reduce/count/any/all/find/skip/take/zip/enumerate；Indexed；for-in Iterator；惰性/短路/回调推断/值语义。
4. **运行时按需扩展**：仅源码使用集合/迭代器时附 collection 运行时扩展；普通程序保持 baseline，check_dump 哈希不变。
5. **验证**：`run_hc_checks.py` **962/962**（6 新正 + 55 新负夹具）；fmt selfhost/src+tests/selfhost/hc **292**（全仓 1146）；M1 全语料 **1142/1142**（lexer 21/21、parser 4/4、AST 4/4、check 330+1142）；`run_tests.py` 618/618；上游 collections/iterators_core/map_struct/map_fn/reduce_fn/set_basics/set_generics_iter/infer_literals 8 项匹配参考。
   - check_dump 同 sha `6a8862b8160a04ea7021b0714e1dec40297bd54b5d3cedc9397a5a460fae3346`（1,968,723 B；stage0/stage1-fixpoint 一致；330/330 + 1142/1142）。
   - 自编译 fixpoint：1.4.8 fixpoint hc → **m1==m2==m3（2,327,129 B，sha256 `76a2b50389cb878d1987ff1f7bca93a9b810310f41aaf0ba8f1fa6082d5dc678`，68.51/68.58/68.57s）**。

## 已知限制

- const Set/Map 延后；参考无 Map::new/Iterator.for_each（hc 同样拒绝）；`Array.map` 回调返回 Never 未支持。
- 自举 hc 固定 256MiB GC heap 在绝对路径自编译当前 hc.hydro 时可能 OOM（相对路径 fixpoint 正常；stage1-fixpoint hc 编译 check_dump 正常）；本机 8GB 参考 stage0 自编译 OOM，CI 标准链验证。
- 上游 iterators_consumers/for_control 依赖 Channel、iterators_semantics 依赖 trait、set_elements 依赖 const Set；traits/dyn/关联类型、FFI/线程、CLI/工具链、x86_64/Windows 与 M3 待做；既有保守 GC 256MiB/单线程/raw_alloc/指针布局/预编译二进制为 C++ 参考等限制不变。

## 发布结果（已验证）

- **发布提交/tag**：commit `6aefa08` / tag `v1.4.9`。
- **GitHub Actions**：npm-publish run [52060339278](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52060339278) 成功；selfhost-checks run [52060334334](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52060334334) success（标准参考 stage0 自编译链、962 hc 夹具、1142 全语料、前端 stage0+stage1 门禁；CI 环境确认绝对路径 hc 自编译通过）。
- **npm**：`@xiaxia212/hydrogen@1.4.9`，`dist-tags.latest = 1.4.9`，SLSA provenance，gitHead `6aefa08e6723c4633f96d315affc12738d705fde`（传播延迟后重查可见）。
- **GitHub Release**：`v1.4.9`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.9），资产 `xiaxia212-hydrogen-1.4.9.tgz`。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm149 @xiaxia212/hydrogen@1.4.9` → `hydrogen version`=1.4.9、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地构建回归**：`/tmp/hbuild149/hydrogen`：`run_tests.py` 618/618、tooling 46/46。
