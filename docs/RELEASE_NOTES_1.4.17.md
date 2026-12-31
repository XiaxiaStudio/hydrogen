# Hydrogen (H) 1.4.17 发布说明

**发布日期**：2027-01-01 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF（本版未做 Windows 真机验证）
**里程碑**：M2 FFI 动态 ELF 与 TCP 运行时；tests/run 全量 134/134、0 mismatch。

## 亮点

1. **FFI（`extern "C"` / `extern "aapcs64"`）**：`--include <header>` 要求、`#[link_name]` 映射、libc/libm 调用（`strlen`/`atoi`/`abs`/`sin`/`cos`/`getenv`/`pow` 等）、EABI String/Int/Float 传参与返回值适配；H 直接构造动态 ELF64（PT_INTERP/PT_DYNAMIC、DT_NEEDED、SysV hash、PLT/GOT、BIND_NOW），不调用外部链接器；非 FFI 程序保持静态 ELF 且 `check_dump` 字节不变。
2. **TCP 运行时**：`tcp_listen`/`tcp_accept`/`tcp_connect`/`tcp_read`/`tcp_write`/`tcp_close`，按需嵌入运行时源码；IPv4/IPv6 字面量、`[::1]`、`localhost`、每次 connect 全新候选表、参考错误文案；`stdlib/httpc.hydro` 可完整编译并匹配 HTTP 解析金标。
3. **测试**：`run_hc_checks.py` **1677/1677**（5 正 +14 负新夹具；`.flags` sidecar；动态 ELF 校验）；tests/run **134/134**；M1 语料 **1393/1393**（lexer 21/parser 4/AST 4/check 330+1393、diag 375、fuzz 300）；`run_tests.py` 618/618、tooling 46/46；fmt 全仓干净。
4. **自举**：**fix1==fix2==fix3 2,845,497 B、sha256 `5c3e8ae08c3b08b593d52e57fd23f91bfa56d3e7527b3f7a06e33005f6e55023`**（v1.4.16 bootstrap 113s/137s/130s；负责人独立 stage1 复测 2m24s 同 sha）；v1.4.12 种子门禁 gate stage1 `hc_h1` 2,845,489 B `56a39619…`；`check_dump.hydro` 仍 1,968,987 B `9fb9d535…`（330+1393 两阶段一致）；官方两 seed 门禁通过。

## 已知限制

- FFI 头文件不解析原型，仅用于 `--include` 契约；ABI/返回宽度按内建 libc/libm 表，未知符号回退 64 位 Int / double / CStr；每个 extern 声明都会生成 eager import；`--link`/自定义共享库/`--ffi-abi` 未实现；FFI+线程未测试/不支持（TPIDR_EL0 TLS 交互）。FFI 仅 aarch64-linux。
- TCP 仅 IPv4/IPv6 字面量与 `localhost`，无 DNS/`/etc/hosts`；listener 为 IPv4 基础（IPv6 连接得到 Connection refused）；string hostname 其他解析失败文案为 `connect: cannot resolve host <host>`。
- Windows 真机测试暂停；x86_64/Windows 自举目标、H CLI/工具链、M3 语言增量的 H 侧移植仍待后续。
- 参考侧 M3 参考实现（where/关联类型默认值/supertrait/struct·enum 泛型 bound）位于隔离分支，未包含在本版发布。

## 发布结果（已验证）

- **发布提交/tag**：commit `90219c5` / tag `v1.4.17`。
- **GitHub Actions**：npm-publish run 53014190151 成功；selfhost-checks run 53014182532 **success**（v1.4.12 H bootstrap → stage1 门禁，330+1393 两阶段一致，check_dump `9fb9d535…`）。
- **npm**：`@xiaxia212/hydrogen@1.4.17`，`dist-tags.latest = 1.4.17`，SLSA provenance，gitHead `90219c57faabe226db792f6c46194f15de8e7bec`。
- **GitHub Release**：`v1.4.17`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.17），资产 `xiaxia212-hydrogen-1.4.17.tgz` 与 `hc-aarch64-linux`（2,845,489 B，sha256 `56a39619d005d9d3456e0e75c179e5b341a26645597f8d9964db455188ac82ab`；下载核验通过）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm1417 @xiaxia212/hydrogen@1.4.17` → `hydrogen version`=1.4.17、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地验证**：`/tmp/hbuild1417b/hydrogen`（1.4.17）：run_tests 618/618、tooling 46/46；`run_hc_checks.py --compiler /tmp/hbuild1417/hydrogen` 独立 1677/1677；tests/run 调查独立 134/134；M1 语料 1393（CI）；fix1==fix2==fix3 2,845,497 B `5c3e8ae0…`（独立 stage1 144.3s 同 sha）；seed12 gate hc_h1 2,845,489 B `56a39619…`。
