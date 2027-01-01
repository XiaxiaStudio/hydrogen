#pragma once

// Offline knowledge for `hydrogen explain <code|topic>` and diagnostic help.
// Kept as header-only tables so the single-binary compiler needs no data files.

#include <cctype>
#include <string>
#include <vector>

struct ExplainCodeEntry {
    const char* code;
    const char* title;
    const char* text;  // Markdown-ish explanation, causes and examples
};

struct ExplainTopicEntry {
    const char* name;
    const char* text;
};

inline const std::vector<ExplainCodeEntry>& explainCodeEntries() {
    static const std::vector<ExplainCodeEntry> entries = {
        {"H0001", "文件 / 项目 / IO 错误",
         "**何时出现**：找不到源文件、import 路径无法解析、读写文件失败、hydrogen.toml 配置/依赖问题。\n\n"
         "**怎么修**：\n"
         "- 相对 import 以**当前文件所在目录**为基准（`import \"../util.hydro\"`）；找不到时检查路径与扩展名（可省略 `.hydro`）。\n"
         "- 入口文件必须存在；项目模式看 `hydrogen.toml` 的 `[package].entry`。\n"
         "- 不要在 `.hydrogen/`、`target/` 里找源码或放源码。\n"
         "- 读写文件前确认父目录已存在（`write_file` 不自动建目录，参见 SPEC §10）。\n"},
        {"H0002", "命令行用法错误",
         "**何时出现**：未知子命令/选项、缺少参数值、多余参数、目标名拼写错误。\n\n"
         "**怎么修**：运行 `hydrogen help`；常用命令：`hydrogen run/check/test/build/fmt/doc/explain/doctor/tour/new/init/lsp`。\n"
         "目标名：`auto`、`aarch64-linux`、`x86_64-linux`、`x86_64-windows`。\n"},
        {"H0100", "语法错误（通用）",
         "**何时出现**：源码不符合 H 语法，解析器无法继续。\n\n"
         "**常见原因**：\n"
         "- 语句末尾误加分号 `;`（H 不用分号，语句按换行分隔）。\n"
         "- 使用了中文标点（`；`、`（`、`）`、`“”`）或花括号不配对。\n"
         "- `fn` 缺少参数/返回类型（`fn f(x: Int) -> Int { ... }`）、`if` 条件缺括号外花括号。\n"
         "- `match` 分支写成 `模式 => 表达式,`；分支体是表达式，也可以是块 `{ ... }`。\n"
         "**提示**：先跑 `hydrogen fmt --check` 或 `hydrogen check`，从最早一条错误开始修。\n"},
        {"H0101", "意外的 token / 字符",
         "**何时出现**：解析器遇到不符合当前语法位置的 token 或非法字符。\n\n"
         "**怎么修**：检查错误列附近是否漏了 `)`/`]`/`}`、逗号、`:`、`->`；是否拼错关键字；是否混入中文标点或不可见字符。\n"
         "示例错误：`let x = (1 + 2;` → 补上 `)` 并去掉 `;`。\n"},
        {"H0102", "字面量/注释未闭合",
         "**何时出现**：字符串或块注释没有正确的结束符。\n\n"
         "**怎么修**：H 字符串用双引号 `\"...\"`，字符串不能跨行，换行需写 `\\n`；检查是否漏了结尾 `\"` 或转义 `\\\\` 把引号吃掉了。\n"},
        {"H0103", "缺少或多余的分隔符 / 期望的 token",
         "**何时出现**：期望 `)`、`]`、`}`、`:`、`=`、类型标注或块，但遇到别的内容。\n\n"
         "**怎么修**：检查括号配对；`fn` 参数需 `name: Type`；`let x = 值` 必须有初始值；`if cond { ... } else { ... }`；\n"
         "`struct P { x: Int, y: Int }` 字段用逗号分隔。\n"},
        {"H0104", "非法字面量",
         "**何时出现**：整数/浮点/转义/字符字面量写法不合法。\n\n"
         "**怎么修**：整数可用十进制/`0x`/`0o`/`0b` 与 `_` 分隔；浮点需小数点（`1.0`）；转义仅支持常见序列（`\\n`、`\\t`、`\\r`、`\\\\`、`\\\"`、`\\0` 等）。\n"},
        {"H0200", "类型不匹配（type mismatch）",
         "**何时出现**：`expected 期望类型, found 实际类型` —— 赋值、传参、返回值、数组元素、分支结果或 `if` 条件类型不一致。\n\n"
         "**关键规则**：H **没有隐式数值转换**：`Int` 与 `Float` 不能混用。\n"
         "- `Int -> Float`：`x.to_float()`；`Float -> Int`：`x.to_int()`（截断）。\n"
         "- `Bool -> Int`：`b.to_int()`；`Int -> String`：`str(x)` 或 `\"...{}\", x`。\n"
         "- `if`/`match` 各分支的表达式类型必须一致；不返回值时写 `-> Unit` 或省略返回类型，块内不产生值。\n"
         "**例**：`let n: Int = 1.5` 错；`let n: Int = 1.5.to_int()` 对。\n"},
        {"H0201", "运算符不适用于当前操作数",
         "**何时出现**：操作数类型不支持该运算符/比较（例如 `MutexGuard<Int> == MutexGuard<Int>`、`dyn Show < dyn Show`、字符串与其他类型比较）。\n\n"
         "**怎么修**：先把操作数转换成相同且支持运算的类型（如 `.to_int()`/`.to_float()`/`str(x)`），或先解包/取值（如 `g.get()`）再比较；\n"
         "结构体/枚举的比较需要实现 `Eq`/`Compare`（或 `Show` 用于格式化）。\n"},
        {"H0202", "参数个数 / 格式占位符数量不匹配",
         "**何时出现**：函数/方法调用实参个数不对，或 `\"{} {}\"` 占位符与实参数量不一致。\n\n"
         "**怎么修**：数清形参与 `{}`；字面量格式串在编译期检查（`format string expects N argument(s)`），变量格式串在运行时 panic。\n"
         "要输出字面花括号写 `{{` / `}}`；打印一个值直接 `println(\"{}\", x)`。\n"},
        {"H0204", "值/类型不满足操作、格式或容器要求",
         "**何时出现**：把不支持格式化的类型直接传给 `println`/`format`（如 `Mutex<Int>`、`AtomicU32`、函数、迭代器等）；\n"
         "或容器元素/键类型不满足要求：`Map` 键必须是 `Int`/`Float`/`Bool`/`String`；`Set` 元素必须可相等比较且可克隆（不能是 `Atomic*`、迭代器、函数或不可比较类型）。\n\n"
         "**怎么修**：\n"
         "- 打印前先取出实际负载：`g.get()`、`m.with(|v| ...)` 或在 `match` 中解包；自定义类型实现 `Show` trait 以支持 `{}` 格式化。\n"
         "- `Map` 键改用基本类型（如整数 ID 或 `String`）；需要复合键时先 `str()`/编码成 `String`。\n"
         "- `Set` 元素使用基本类型或实现了相等比较/克隆的结构体（参见 SPEC 的 `Eq`/`Set` 章节）。\n"},
        {"H0701", "原子 / 同步原语用法错误",
         "**何时出现**：原子操作使用了不合法的 `Ordering`（`load` 只允许 `Relaxed`/`Acquire`/`SeqCst`；`store` 只允许 `Relaxed`/`Release`/`SeqCst`；\n"
         "`compare_exchange` 的失败序不能是 `Release`/`AcqRel` 且不能强于成功序）；或 `Condvar.wait` 传入了非 `MutexGuard`；或对锁/原子值直接格式化。\n\n"
         "**怎么修**：按操作语义选择内存序（一般 `SeqCst` 或 `Acquire`/`Release` 配对）；`Condvar.wait` 的第一个参数必须是该互斥锁的 `MutexGuard`；\n"
         "锁/原子/守卫先取值再打印（`g.get()`、`m.with(|v| ...)`）。详见 SPEC §14.5/§14.6。\n"},
        {"H0203", "`?` 的错误类型不匹配",
         "**何时出现**：`?` 的错误类型/None 与当前函数返回类型不一致。\n\n"
         "**怎么修**：让函数返回 `Result<_, E>`（与 `?` 的错误类型相同），或改用 `match`/`if let` 显式处理不同错误类型并自行合并。\n"},
        {"H0300", "未知标识符 / 类型 / trait",
         "**何时出现**：名字不在作用域、拼写错误、未 import 对应文件，或类型名写错。\n\n"
         "**怎么修**：\n"
         "- 检查拼写与大小写（类型首字母大写）。\n"
         "- 跨文件使用需 `import \"相对路径.hydro\";`（import 会把该文件顶层声明并入当前程序）。\n"
         "- 先声明后使用（函数/类型顺序一般不限，但 import 必须能解析）。\n"
         "- 使用标准库模块时按示例相对路径 import，如 `import \"../stdlib/gfx/gfx.hydro\";`。\n"},
        {"H0301", "类型没有该字段 / 方法 / 关联项",
         "**何时出现**：访问不存在的字段或方法、遗漏关联类型/常量、`Box`/`Mutex` 等句柄没有目标方法。\n\n"
         "**怎么修**：查 `docs/SPEC.md`、`docs/STDLIB.md` 或生成的 `hydrogen doc`；\n"
         "字段名/方法名区分大小写；确认类型（`Box<Int>` 不能 `.push`）；结构体字面量要写全所有字段（`P { x: 1, y: 2 }`）。\n"},
        {"H0302", "重复定义",
         "**何时出现**：同名函数/类型/字段/方法重复，重复 `impl`，或同一 trait 对同一类型实现多次。\n\n"
         "**怎么修**：改名或合并定义；同一类型同一 trait 只保留一个 `impl`；同一 `struct` 不重复声明字段。\n"},
        {"H0303", "不可变绑定 / 需要 `var`",
         "**何时出现**：给 `let` 变量、函数参数、`self` 或模式绑定（`match`/`if let` 绑定）赋值；闭包内修改被捕获变量；在 `for` 循环体内修改被迭代的数组根变量。\n\n"
         "**怎么修**：\n"
         "- 需要重新赋值的局部变量用 `var x = ...`（`let` 只读）。\n"
         "- `match`/`if let` 的模式绑定是只读快照；需要修改请绑定到 `var` 局部副本（`var v = bound`）。\n"
         "- 闭包按值捕获外层变量且只读：把可变状态放在闭包内部的局部 `var`，或通过参数/返回值传递。\n"
         "- 遍历时不能修改被迭代的根数组：先复制 `let copy = arr.slice(0, arr.len())` 再遍历/修改原数组。\n"},
        {"H0304", "保留名 / 位置不合法的语句",
         "**何时出现**：使用保留类型名（如 `Map`/`Set`/`String` 不能当作用户类型名）、在函数外写 `return`、非法 `self` 用法等。\n\n"
         "**怎么修**：换一个名字；`return`/`?` 只能出现在函数体内；`self` 只能用于 impl 方法首参。\n"},
        {"H0400", "match 未穷尽（non-exhaustive match）",
         "**何时出现**：`match` 没有覆盖 scrutinee 类型的所有可能值/变体。\n\n"
         "**怎么修**：补齐缺失的枚举变体/模式，或加兜底分支 `_ => { ... }`；`Bool` 可用 `true`/`false`；\n"
         "`Array` 模式可加 `..` 覆盖剩余元素（如 `[first, ..]`）。\n"},
        {"H0401", "不可达的模式分支",
         "**何时出现**：某个分支之前的模式已经覆盖了它，或重复模式。\n\n"
         "**怎么修**：删除多余分支，把更具体的模式移到宽泛模式（如 `_`、`..`）之前，去掉重复的 arm。\n"},
        {"H0402", "模式类型 / 绑定错误",
         "**何时出现**：模式与值的类型不匹配（如整数用数组模式、字符串值用范围模式）、结构体模式缺字段或字段名错、重复绑定同名变量、\n"
         "range 模式边界不是整数字面量或范围反了、在 or-pattern 各分支绑定变量（暂不支持）。\n\n"
         "**怎么修**：模式与类型对应；结构体模式写全字段或 `..`；每个名字只绑定一次；范围写 `lo..hi`/`lo..=hi` 且 `lo <= hi`；\n"
         "or-pattern 需要绑定时改写成多个 arm 或先匹配再在分支内取字段。\n"},
        {"H0403", "for / range 用法错误",
         "**何时出现**：`for` 迭代了不支持的值（只能是 `Array`、`String`、整数范围或实现迭代协议的值）；或把 range 表达式用在 `for` 之外。\n\n"
         "**怎么修**：`for x in 0..10 { ... }` / `for x in arr { ... }` / `for x in arr.iter() { ... }`；\n"
         "需要普通循环时用 `while` 或 `loop`；索引遍历用 `var i = 0; while i < n { ...; i += 1 }`。\n"},
        {"H0500", "trait 实现 / 约束错误",
         "**何时出现**：类型未实现所需 trait（如 `Show`/`Eq`）、impl 缺少方法或关联类型、方法签名与 trait 声明不一致、trait 方法首参不是 `self`。\n\n"
         "**怎么修**：按 trait 声明补全 `impl Trait for Type { ... }`；方法名/参数/返回类型逐字对齐；\n"
         "trait 方法要能对接收者分派，首参需为 `self`（`&self` 语法不存在，H 统一 `self`）。\n"},
        {"H0501", "trait 不是对象安全的（不能用于 dyn Trait）",
         "**何时出现**：trait 含泛型方法、返回 `Self`、带 `Self` 参数、或声明关联类型时，不能写成 `dyn Trait`。\n\n"
         "**怎么修**：需要动态分派时把 trait 改为对象安全（去掉泛型方法/关联类型，用具体类型替代 `Self` 返回值），\n"
         "或改用泛型 `fn f<T: Trait>(x: T)` 静态分派；关联类型可用具体类型参数替代。\n"},
        {"H0502", "递归值类型",
         "**何时出现**：结构体/枚举通过字段直接或间接包含自身（无限大小），或递归类型别名。\n\n"
         "**怎么修**：用 `Box<T>` 在堆上断环：\n"
         "```hydro\nstruct Node { value: Int, next: Option<Box<Node>> }\n```\n"},
        {"H0503", "泛型 / 类型参数错误",
         "**何时出现**：类型实参个数不对、类型参数缺少对应 trait 约束里的关联类型、对泛型 trait/泛型类型别名（暂不支持）、\n"
         "把保留名当类型名/类型参数名。\n\n"
         "**怎么修**：按声明补齐 `<...>` 实参（如 `Map<String, Int>`、`Mutex<Int>`、`AtomicU32` 无泛型）；\n"
         "在泛型参数上声明所需约束（`fn f<T: Show>(x: T)`）；给别名/类型换一个非保留名。\n"},
        {"H0600", "extern / FFI 错误",
         "**何时出现**：`extern` 声明写法或 ABI 不受支持、给 extern 函数写了函数体、`#[link_name]` 用错位置、\n"
         "或当前目标不支持该 ABI/声明。\n\n"
         "**怎么修**：\n"
         "- 一般 C 函数：`extern \"C\" fn puts(s: String) -> Int;`（ABI 常用 `\"C\"`；Linux x86-64 也接受 `\"sysv\"`，AArch64 接受 `\"aapcs64\"`）。\n"
         "- 给 C 符号改 H 名：`#[link_name = \"symbol\"] extern \"C\" fn alias(...)`。\n"
         "- 编译时提供头文件与库：`--include <header>` / `--link <lib>`（或写入 `hydrogen.toml` 的 `[ffi]`）。\n"
         "- FFI 只支持标量/字符串/Unit 参数与返回（无结构体按值、无回调）；详见 `docs/SPEC.md` §6 与 `docs/FFI_DESIGN.md`。\n"},
        {"H0601", "属性 / 全局钩子错误",
         "**何时出现**：属性写法/位置不支持或重复；`#[panic_handler]` 签名不对；`#[global_allocator]` 工厂不合法。\n\n"
         "**怎么修**：\n"
         "- `#[panic_handler]` 必须是顶层函数 `fn on_panic(msg: String) -> Never` 且全局只能一个。\n"
         "- `#[global_allocator]` 必须标记在**无参数**的顶层工厂函数上，返回一个实现内建 `Allocator` trait 的具体类型（实现 `alloc(self, size: Int) -> *mut Bool` 与 `dealloc(self, ptr: *mut Bool, size: Int)`）；\n"
         "  工厂里不能分配 H 堆值（详见 SPEC §14.7）。\n"
         "- `#[repr(C)]`/`#[repr(packed)]`/`#[repr(align(N))]` 只用于结构体/枚举定义；`#[link_name]` 只用于顶层 `extern` 声明。\n"},
        {"H0700", "unsafe / 裸指针错误",
         "**何时出现**：在安全代码中解引用裸指针、做指针运算、调用 `read_volatile`/`write_volatile`、`raw_alloc`/`raw_free`，或缺少 `unsafe` 块/`unsafe fn`。\n\n"
         "**怎么修**：把相关操作放进 `unsafe { ... }` 或标为 `unsafe fn`；裸指针是 `*const T` / `*mut T`，\n"
         "读写用 `p.read()`/`p.write(v)` 或 `.read_volatile()`/`.write_volatile(v)`，偏移用 `p.add(n)`；\n"
         "指针只保证不悬垂由你自己保证：不要解引用空指针/未初始化内存，注意对齐与边界。\n"
         "参考 `docs/SPEC.md` §14 与 `examples/`、`tests/run/systems_*.hydro`。\n"},
        {"H0800", "常量求值错误",
         "**何时出现**：`const` 初始化依赖自身/形成循环、数组长度/模式边界不是编译期常量、编译期求值失败。\n\n"
         "**怎么修**：常量用字面量或可常量求值的表达式；循环依赖拆开命名；\n"
         "需要运行时计算的值不要放入 `const`。\n"},
        {"H0801", "超出编译器限制",
         "**何时出现**：源码嵌套、语义递归、import 深度、泛型实例化数量/深度超过稳定边界。\n\n"
         "**怎么修**：拆分过深表达式与函数；减少不必要的嵌套泛型；把大文件拆成多个 import。\n"
         "上限见 `docs/STABILITY.md` / SPEC §16（嵌套 256、语义递归 512、import 256、实例化 8192）。\n"},
        {"H0802", "当前目标不支持的特性",
         "**何时出现**：使用了该后端/目标尚未实现的能力，或当前平台不可用。\n\n"
         "**怎么修**：查看 `docs/SPEC.md` 平台矩阵与 `docs/X64_BACKEND.md` / `docs/WINDOWS_BACKEND.md`；\n"
         "x86_64-windows 原生目标目前对系统钩子/同步原语/原子/Set/数组模式等有明确拒绝项；可改用 `--target=x86_64-linux` 或已有支持的组合。\n"},
        {"H0900", "内部错误 / 未分类错误",
         "**何时出现**：编译器内部不变量被打破，或未被分类的错误。\n\n"
         "**怎么修**：把完整命令、源码最小复现与 stderr 记录下来反馈；先尝试 `hydrogen check` 与 `--message-format=json` 获取结构化诊断。\n"},
        {"H0901", "宿主 / 子进程运行错误",
         "**何时出现**：本机无法运行目标二进制（例如在 ARM64 Linux 上 `hydrogen run --target=x86_64-linux` 却没有设置 `HYDROGEN_QEMU`；\n"
         "或 `hydrogen run --target=x86_64-windows` 在非 Windows 主机上）；或子进程启动失败。\n\n"
         "**怎么修**：只构建不运行用 `hydrogen build`；x86-64 Linux 在 ARM64 主机上运行需 `export HYDROGEN_QEMU=/path/qemu-x86_64-static`；\n"
         "Windows PE 请复制到 Windows 上运行；用 `hydrogen doctor` 检查当前环境。\n"},
    };
    return entries;
}

inline const ExplainCodeEntry* findExplainCode(const std::string& codeIn) {
    std::string up;
    for (char c : codeIn) up.push_back((char)std::toupper((unsigned char)c));
    for (const auto& e : explainCodeEntries()) {
        if (up == e.code) return &e;
    }
    return nullptr;
}

inline const std::vector<ExplainTopicEntry>& explainTopicEntries() {
    static const std::vector<ExplainTopicEntry> entries = {
        {"mutability",
         "# 可变性与 let/var\n\n"
         "- `let x = ...` 只读；需要重新赋值用 `var x = ...`。\n"
         "- 函数参数、`self`、`match`/`if let` 的模式绑定都是只读的；先复制到 `var` 再改。\n"
         "- 闭包按值捕获外层变量且只读；闭包内自己的 `var` 可以修改。\n"
         "- `for x in arr` 循环体内不能修改 `arr` 根变量；需要修改请复制：`let copy = arr.slice(0, arr.len())`，遍历 `copy` 修改 `arr`。\n"},
        {"value-semantics",
         "# 值语义与拷贝（重要）\n\n"
         "- 所有 H 值（Array/Map/Set/String/struct/enum/Box…）都是值语义：`let b = a`、传参、返回、存入容器会**深拷贝**，\n"
         "  修改 b 不影响 a。\n"
         "- 因此大数组/大字符串放心传递（参数只读时编译器可按引用传递优化），但循环里频繁复制大容器会产生很多分配。\n"
         "- 需要共享可变状态时用内置句柄类型：`Mutex<T>`、`RwLock<T>`、`Atomic*`、`Channel<T>`、`JoinHandle<T>`。\n"
         "- 没有引用/借用语法；`*const T`/`*mut T` 只存在于 unsafe 边界，不参与值语义深拷贝。\n"},
        {"strings",
         "# 字符串（UTF-8 字节）\n\n"
         "- `String` 是 UTF-8 字节序列；`s[i]` 返回单字节 `String`，`s.len()` 是**字节数**不是字符数。\n"
         "- 索引越界 panic；切片/`split` 也按字节，切在多字节字符中间会得到无效片段；ASCII 文本可放心按字节处理。\n"
         "- 拼接用 `+` 或 `format`/`println(\"{} {}\", a, b)；`str(x)` 把数字/布尔转字符串；`\"...{}\", x` 格式化。\n"
         "- 字面量格式串的 `{}` 数量在编译期检查；变量格式串在运行期检查。\n"
         "- 常用方法：`len`, `trim`, `contains`, `starts_with`, `ends_with`, `replace`, `to_upper`, `to_lower`, `split`, `slice`, `parse_int`, `parse_float`, `repeat`。\n"},
        {"memory",
         "# 内存模型\n\n"
         "- 没有 tracing GC/引用计数；原生运行时目前使用 bump allocator（mmap/VirtualAlloc 区域），分配的内存默认**不回收**。\n"
         "- 长运行程序（服务主循环、GUI 每帧循环）必须避免每帧做堆分配：复用常驻容器/Canvas，用裸指针或原地修改（参见 examples/gui_demo.hydro）。\n"
         "- `Box<T>`/`dyn Trait` 对象/闭包/迭代器/线程栈/Channel 节点也都由堆分配且不回收。\n"
         "- 可安装自定义全局分配器（`#[global_allocator]` + `Allocator` trait，支持 ARM64 与 x86-64 Linux；Windows 目标暂不支持）。\n"
         "- 详细规则见 SPEC §11 与 §14.7；GC/分配器改进见 1.2 计划。\n"},
        {"closures",
         "# 闭包\n\n"
         "- 语法：`let add = |a: Int, b: Int| -> Int { a + b };`，简写 `|x| x + 1`、无参 `|| 42`。\n"
         "- 按值捕获外层变量，捕获后只读；闭包内部可以声明并修改自己的 `var`。\n"
         "- 闭包本身是值：复制/传参/返回会深克隆其捕获的变量状态；不存在共享的可变捕获。\n"},
        {"match",
         "# match 与模式匹配\n\n"
         "- `match x { 模式 => { ... } ... }`，分支体是块；必须穷尽，可加 `_ => { ... }`。\n"
         "- 支持字面量、变量绑定、`_`、枚举变体/负载、结构体字段、数组模式（`[a, b, ..]`）、整数范围模式（`0..=9`）、or-pattern（`1 | 2`）与 guard。\n"
         "- 绑定是只读副本；模式不修改被匹配值。\n"
         "- `if let 模式 = expr { ... }` / `while let 模式 = expr { ... }` 是单分支简写。\n"},
        {"option-result",
         "# Option / Result 与 `?`\n\n"
         "- `Option<T>`：`Some(v)` / `None`；`Result<T, E>`：`Ok(v)` / `Err(e)`。\n"
         "- `?`：`Result<T,E>` 在 `Err` 时提前返回错误，要求当前函数返回同错误类型（否则用 `match`）。\n"
         "- 常用：`unwrap()`（失败 panic）、`unwrap_or(default)`、`get()`、`is_some()`/`is_none()`、`match`/`if let` 解包。\n"
         "- 打印/格式化 `Result` 与 `Option` 时需 `Debug`/`Display` 支持或先解包。\n"},
        {"testing",
         "# 测试\n\n"
         "- 在任意 `.hydro` 文件写 `test \"名称\" { assert(条件); ... }`。\n"
         "- `hydrogen test [文件或目录]`：把 test 块编译成测试运行器，每个测试在 worker 线程运行，失败/panic 捕获为 `FAILED` 并继续。\n"
         "- 无参数时：项目根自动找 `tests/`；非项目目录收集当前目录下 `.hydro`。\n"
         "- `assert(cond)` 失败会 panic；常用 `assert(a == b)`、`assert(x > 0)`。\n"},
        {"modules",
         "# 模块 / import / 项目\n\n"
         "- 没有 namespace/mod 块：`import \"path.hydro\";` 把该文件顶层声明并入当前程序（所有导入共享一个平面命名空间）。\n"
         "- 相对路径相对于**当前文件所在目录**；不存在隐式 stdlib 搜索路径，标准库用相对路径导入（如 `import \"../stdlib/gfx/gfx.hydro\";`）。\n"
         "- 项目用 `hydrogen.toml`：`[package]`（name/version/entry）、`[dependencies]`（path/git/version）、`[ffi]`（includes/libs/abi）、`[compiler]`（lang/color/default-target/message-format）。\n"
         "- `hydrogen new <name>` 创建新项目；`hydrogen init` 在当前目录初始化；`hydrogen run/check/test/build` 可省略入口文件自动读 `hydrogen.toml`。\n"},
        {"settings",
         "# 编译器设置\n\n"
         "- 用 `hydrogen config list|get KEY|set KEY VALUE|unset KEY|path` 管理用户全局配置；项目覆盖写 `hydrogen.toml` 的 `[compiler]`。\n"
         "- 支持：`lang`（en/zh-CN）、`color`（auto/always/never）、`default-target`（auto/aarch64-linux/x86_64-linux/x86_64-windows）、`message-format`（human/json）。\n"
         "- 优先级：命令行（`--lang`/`--color`/`--default-target`/`--message-format`）> 环境变量（`HYDROGEN_LANG` 等）> 项目 `[compiler]` > 全局配置 > 默认值。\n"
         "- 中文诊断覆盖标签/help 与常见错误消息；未翻译消息回退英文。详见 docs/SETTINGS.md。\n"},
        {"ffi",
         "# FFI（C 互操作）\n\n"
         "- 声明：`extern \"C\" fn puts(s: String) -> Int;`；可选 `#[link_name = \"c_symbol\"]` 改符号名。\n"
         "- 头文件用 `--include <header>` 或 `[ffi] includes`；库用 `--link <lib>` 或 `[ffi] libs`；ABI 返回覆盖 `--ffi-abi name=kind`。\n"
         "- 支持标量（Int/Float/Bool）与 String/Unit 参数与返回；无结构体按值/回调/函数指针；内存/生命周期需自己保证。\n"
         "- 详见 docs/FFI_DESIGN.md、docs/WINDOWS_BACKEND.md 与 SPEC §6。\n"},
        {"gui",
         "# 图形界面 / 游戏（stdlib/gfx）\n\n"
         "- 纯 H 实现：`stdlib/gfx/gfx.hydro`（Canvas/GfxCmd 光栅化/PNG 截图/字体）+ `stdlib/gfx/backend.hydro`（X11+ALSA Linux / User32+GDI32+WinMM Windows 窗口）。\n"
         "- 窗口循环：`gfx_window_open` → `gfx_window_poll` → `gfx_input_*` → `gfx_window_present`；无窗口用 `gfx_render(...).save_png(...)` 做确定性像素测试。\n"
         "- 完整示例见 `examples/gui_demo.hydro` 与 `examples/games/*`；长运行必须避免每帧分配（bump allocator 不回收）。\n"
         "- 更多见 docs/GAME_DEV.md、docs/STDLIB.md。\n"},
        {"agent",
         "# Agent / 自动化使用\n\n"
         "- 先读仓库根 `AGENTS.md` 与 `docs/llm/cheatsheet.md`；错误快速对照见 `docs/llm/errors.md`。\n"
         "- 机器可读诊断：`hydrogen check file.hydro --message-format=json`（每条错误一行 JSON，含 code/file/line/column/message/help）。\n"
         "- 离线解释：`hydrogen explain H0200` / `hydrogen explain mutability`；文档生成：`hydrogen doc --format=json`。\n"
         "- 评测任务集：`tests/agent_eval/run_agent_eval.py --reference`。\n"},
    };
    return entries;
}

inline const ExplainTopicEntry* findExplainTopic(const std::string& nameIn) {
    std::string low;
    for (char c : nameIn) low.push_back((char)std::tolower((unsigned char)c));
    for (const auto& e : explainTopicEntries()) {
        if (low == e.name) return &e;
    }
    return nullptr;
}
