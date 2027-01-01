# 第 5 章：模块、unsafe、FFI 与并发

> 目标：理解 `import` 与项目结构；能在 `unsafe` 中安全地使用裸指针、volatile、布局查询和 `raw_alloc`；会写 `extern "C"` FFI；能用 `spawn`/`Channel`/`Mutex` 做基础并发。
> 预计时间：60–75 分钟。前置：[第 3 章](03-errors-and-testing.md)、[第 4 章](04-generics-traits-and-iterators.md)。

本章触及“底层”能力。记住一条主线：**safe 代码保持安全默认；原始内存访问必须写在显式 `unsafe` 边界内，其正确性由你负责。**

## 5.1 模块与 `import`

```hydrogen
import "../../tests/learn/math_utils.hydro"

fn main() {
    println("{}: {} + {} = {}", MATH_TAG, 2, 3, add_ints(2, 3))
    println("{}^2 = {}", 7, square_int(7))
}
```

（`tests/learn/math_utils.hydro` 是配合本章的示例模块，导出 `MATH_TAG`、`add_ints`、`square_int`。）

- 写法：`import "相对路径.hydro"` 或 `import 标识符`（自动补 `.hydro`）。路径**相对于当前文件所在目录**解析；找不到时会回退到当前工作目录和项目 `src/`。
- 所有导入文件的顶层声明进入同一个**扁平命名空间**：没有命名空间、别名、选择性导入或可见性修饰符。导入后直接用 `add_ints(...)`；不同文件同名声明冲突会在语义分析阶段报错。
- 重复导入自动去重；循环导入不会无限递归；无法解析的导入是编译错误。
- 平台门控：文件名以 `.linux.hydro`/`.windows.hydro` 结尾的模块只在对应目标被自动选用（`stdlib/gfx` 的 X11/Win32 后端用这个约定）。
- `hydrogen new` 生成的项目在 `src/` 下组织源码；项目模式下 `import` 也会搜索项目 `src/` 和项目根。普通单文件程序也可以用相对路径导入仓库里的 `stdlib/`。

## 5.2 项目与 `hydrogen.toml`

```bash
./build/hydrogen new myapp     # 生成 myapp/hydrogen.toml、src/main.hydro、tests/test_blocks/basic.hydro
cd myapp
../build/hydrogen run          # 使用最近的 hydrogen.toml，入口默认 src/main.hydro
../build/hydrogen test         # 默认运行 tests/test_blocks（或 tests）
../build/hydrogen build        # 默认输出 target/<package name>
../build/hydrogen fmt --check
```

```toml
[package]
name = "app"
version = "0.1.0"
entry = "src/main.hydro"

[dependencies]
util = { path = "../util", version = "^0.3.0" }

[ffi]
includes = ["string.h", "math.h"]
libs = ["m"]

[ffi.abi]
atoi = "s32"
```

- 不带输入文件时，`run`/`build`/`check`/`test` 会向上查找最近的 `hydrogen.toml`；`build` 默认输出 `target/<name>`；`check`/`fmt` 与目标无关。
- `[dependencies]` 支持路径依赖与 git 依赖（`git` + `rev`/`version`），git 依赖需要系统 `git`；`hydrogen.lock` 记录 source/version/rev/commit。版本约束支持精确版本、`^x.y.z`、`~x.y.z`、`*`；不满足时构建失败。当前没有 registry/发布/离线 vendor。
- `[ffi] includes`/`libs` 等价于命令行的 `--include`/`--link`；`[ffi.abi]` 等价于 `--ffi-abi`（见 5.5）。
- 常用命令：`run`（编译并执行）、`check`（只做前端检查，不生成机器码）、`build`（生成 ELF/PE）、`test`（测试块）、`fmt`（格式化）、`lsp`（语言服务器）。`--release` 当前是兼容参数（无操作）；`-g/--debug` 为 `aarch64-linux` 静态 ELF 生成 DWARF 调试信息。程序自己的参数写在 `--` 之后（如 `run src/main.hydro -- --verbose`），程序内用 `args()` 读取；`run`/`build` 的 `--target` 选择目标，默认是宿主架构。

## 5.3 `unsafe`、裸指针、volatile 与内存布局

```hydrogen
#[repr(C)]
struct Header {
    kind: Int,
    flags: Bool,
    size: Int,
}

unsafe fn bump(p: *mut Int, delta: Int) {
    *p = *p + delta
}

fn main() -> Int {
    println("layout size={} align={} offset_size={}", size_of::<Header>(), align_of::<Header>(), offset_of::<Header>("size"))

    var value = 40
    unsafe {
        let p: *mut Int = addr_of_mut(value)
        let q: *const Int = addr_of(value)
        bump(p, 2)
        println("value={} via_q={}", *p, *q)
        let next = p.add(1) // 按 size_of::<Int>() 前进
        println("step_bytes={}", (next as Int) - (p as Int))
        p.write(50)
        println("read={} volatile={}", p.read(), q.read_volatile())
        p.write_volatile(60)
        println("after_volatile={}", *q)
    }
    println("final={}", value)

    unsafe {
        let raw = raw_alloc(16)
        if !raw.is_null() {
            let words = raw as *mut Int
            words.write_volatile(7)
            println("raw={} zero_next={}", words.read_volatile(), *(words.byte_add(8)))
            raw_free(raw, 16)
        }
    }
    0
}
```

- `unsafe { ... }` 是块表达式；`unsafe fn` 的函数体整个是 unsafe 上下文。解引用裸指针 `*p`、指针算术、`read`/`write`/`read_volatile`/`write_volatile`、调用 `unsafe fn`、调用 `raw_alloc`/`raw_free` 都只能在 unsafe 上下文中出现（闭包会继承外层的 unsafe 上下文）。
- 指针类型：`*const T`（只读）与 `*mut T`（可写）；`*mut T` 可隐式转为 `*const T`，反向或跨类型需要 `as`。`addr_of(place)`/`addr_of_mut(place)` 取地址（`place` 必须是变量、字段、数组元素或 `*p`；`addr_of_mut` 要求可写位置）。
- 操作：`*p` 读写、`p.read()`/`p.write(v)`、`p.add(n)`/`p.sub(n)`/`p.offset(n)`（按元素大小缩放）、`p.byte_add(n)`/`p.byte_sub(n)`（按字节）、`p.is_null()`；`0 as *const T` 是空指针。指针可以与 `Int` 互转（`p as Int`、`addr as *mut T`）。
- **契约**：编译器不做空指针/对齐/边界/生命周期/别名检查。解引用空指针或无效地址、越界算术、释放后使用、冲突的 `*mut` 别名都是未定义行为。`*p` 读聚合类型返回深克隆；指针比较只支持同类型 `==`/`!=`；指针不能格式化、排序或作 `Map` 键。
- `read_volatile`/`write_volatile` 保证每次都实际发射一次内存访问（Bool 1 字节，其余 8 字节），编译器不会删除或合并；它们不提供硬件屏障/原子性。需要跨线程顺序时用原子操作/`fence` 或 `Mutex`/`Channel`（见 5.6）。
- 布局：默认结构体字段各占 8 字节槽（`size = n*8`）；`#[repr(C)]` 按 C 规则布局（`Bool` 1 字节、填充对齐）；`#[repr(packed)]` 紧凑排列（字段可能非对齐）；`#[repr(align(N))]` 提升对齐（N 为 1..4096 的 2 的幂）。`#[repr(C, align(16))]` 可组合，`C` 与 `packed` 不能组合。
- `size_of::<T>()`、`align_of::<T>()`、`offset_of::<T>("field")` 是编译期常量；`offset_of` 的字段名必须是字符串字面量、`T` 必须是结构体；类型必须完全具体（不能含未实例化类型参数）。
- 限制：没有 `&T`/`&mut T`、生命周期、借用检查或 `Drop`；不能对 `Array<Bool>` 元素、字符串元素、常量或闭包按值捕获的变量取地址；结构体局部变量的地址指向保存结构体句柄的槽，要访问字段请用 `addr_of_mut(s.field)` 或 `byte_add(offset_of::<S>("field"))`。

## 5.4 `raw_alloc` / `raw_free` 与系统钩子

`raw_alloc`/`raw_free` 是直接 `mmap`/`munmap` 的 raw 内存内建（不是 H 堆）：

```hydrogen
fn main() {
    unsafe {
        let p = raw_alloc(64)
        if p.is_null() {
            panic("raw_alloc failed")
        }
        println("aligned16={}", (p as Int) % 16 == 0)
        let words = p as *mut Int
        *words = 0x1122334455667788
        println("word={} zero_next={}", *words, *(words.byte_add(8)))
        raw_free(p, 64)
        raw_free(0 as *mut Bool, 0) // null 是 no-op
    }
}
```

- `raw_alloc(size: Int) -> *mut Bool`：`size` 为字节数；返回 16 字节对齐、零初始化、页取整的匿名内存；`size <= 0` 或映射失败返回空指针（不 panic）。**完全不经过 H 堆和全局分配器**，因此可以安全地在分配器钩子中使用。
- `raw_free(ptr, size)`：释放 `raw_alloc` 返回的块；`ptr` 为空是 no-op；`size` 应与分配时一致（运行时主要用隐藏块头，但仍按契约传对）。`*mut Bool` 是 H 的 1 字节指针视图：`*p` 是 1 字节读，`p as *mut Int` 才是 8 字节视图。
- 两者都是 unsafe 操作、不能重定义/作为函数值；没有 `realloc`/部分释放/可执行内存/固定地址映射。`raw_alloc`/`raw_free` 本身线程安全；首次使用 `raw_alloc` 会使本进程的保守 GC 永久禁用（`raw` 块不在 GC 管理堆内）。
- 相关系统钩子（本教程不展开代码，详见 [SPEC §14.7](../SPEC.md) 和 `tests/run/systems_*.hydro`）：`#[panic_handler]` 接管所有 panic（签名 `fn(String) -> Never`）；`#[global_allocator]` 工厂返回实现内建 `Allocator` trait 的类型；之后运行时堆增长走你的分配器。它们是 hosted 运行时上的钩子，**不是** freestanding/no_std 目标；钩子内不要分配 H 堆值。支持 `aarch64-linux` 与 `x86_64-linux`；`x86_64-windows` 目标整体拒绝。

## 5.5 C FFI（`extern "C"`）

```hydrogen
extern "C" fn strlen(s: String) -> Int;
extern "C" fn abs(x: Int) -> Int;
extern "C" fn sin(x: Float) -> Float;

fn main() {
    println("strlen={}", strlen("hydrogen"))
    println("abs={}", abs(-7))
    println("sin(0.0)={}", sin(0.0))
}
```

把上面的代码保存为 `ffi_demo_local.hydro` 后，在仓库根目录运行：

```bash
./build/hydrogen run ffi_demo_local.hydro \
    --include string.h --include stdlib.h --include math.h
```

- 声明：`extern "C" fn 名称(参数) -> 返回;`。参数支持 `Int`/`Float`/`Bool`/`String`，返回另外支持 `Unit`；H 的 `String` 传给 C 的 `const char*`（C 返回 `const char*` 时 H 侧声明为 `String`，NULL 转为空串）。
- **必须有头文件原型**：用 `--include <header>`（可重复）或项目 `hydrogen.toml` 的 `[ffi] includes`。头文件由编译器轻量扫描（支持 `extern "C"` 块、属性噪声、多行声明、嵌套引号 include；跳过宏/模板/复杂 typedef），不是完整 C 预处理器。缺失头文件时报：`extern function 'strlen' requires at least one header (use --include <header> or [ffi] includes in hydrogen.toml)`。
- 库：`--link <lib>` 或 `[ffi] libs`；`libc`/`libm` 默认加入（所以 `strlen`/`sin` 不必显式 `--link`）；其它库用 `--link X11 --link asound` 或 `.so` 名/路径；`.a` 和找不到的 `-l` 会报错。若原型与头文件不兼容（参数个数/类型/返回）会在编译期报带位置的诊断。
- 含 `extern` 的程序生成**动态链接 ELF**（`PT_INTERP`/PLT/GOT/`DT_NEEDED`）；无 `extern` 的程序是静态自包含 ELF。H 编译器不调用 gcc/ld，但运行时需要系统里存在对应 C 库与头文件；没有 C 头文件/库的环境可跳过本节；`examples/learn` 的 13 个示例都不依赖 FFI，`tests/run/ffi_demo.hydro` 是可选的 FFI 夹具。
- ABI：`"C"` 是目标平台的 C ABI（`aarch64-linux` 为 AAPCS64，`x86_64-linux` 为 SysV）；`"aapcs64"`/`"sysv"` 是对应平台上的显式别名；跨 ABI 与 `"win64"` 当前明确拒绝。`#[link_name = "c_symbol"]` 可把 H 名称映射到不同的 C 符号名。
- ABI 优先级：`--ffi-abi name=kind` > `[ffi.abi]` > 头文件原型 > 内置表 > 默认（Int raw 64、Float f64、Bool bool、String cstr、Unit void）。C `float`、结构体/枚举按值、回调/函数指针、数据符号、变参（除命名前缀参数）、C ABI >8 参数不支持；FFI 仅保证主线程安全。C++ 库请用 `extern "C"` 包装（参数/返回用 `int64_t`/`double`/`bool`/`const char*`）。
- FFI 是可选能力；不需要 FFI 的程序完全静态、无外部依赖。图形示例通过 `--include stdlib/gfx/x11_min.h --link X11` 等参数使用它（第 6 章）。

## 5.6 并发基础：`spawn`、`Channel`、`Mutex`

```hydrogen
fn main() -> Int {
    // 无界 channel：4 个 worker 各发 3 个数，主线程汇总
    let ch: Channel<Int> = channel()
    var handles: Array<JoinHandle> = []
    for p in 0..4 {
        let id = p
        handles.push(spawn(|| {
            for i in 0..3 {
                ch.send(id * 10 + i)
            }
        }))
    }
    var total = 0
    for _ in 0..12 {
        total += ch.recv()
    }
    for h in handles {
        h.join()
    }
    println("total={}", total)

    // 共享计数器：Mutex 句柄复制后仍指向同一把锁
    let counter = Mutex::new(0)
    var workers: Array<JoinHandle> = []
    for _ in 0..4 {
        workers.push(spawn(|| {
            for _ in 0..100 {
                let _old = counter.with(|v| v + 1)
            }
        }))
    }
    for w in workers {
        w.join()
    }
    println("counter={}", counter.with(|v| v))
    0
}
```

- `spawn(fn() -> Unit) -> JoinHandle`：启动系统线程；`h.join()` 等待结束。worker 内未捕获的 panic 会被记下，并在 `join()` 时重新抛出（主线程未捕获则退出码 101）。线程栈为 1 MiB，不回收。
- `Channel<T>`：`let ch: Channel<Int> = channel()`（无界）或 `channel(capacity)`（有界，`capacity > 0`，否则 panic）。类型上下文必须有（上面用变量标注）。`send(x)`、`recv() -> T` 阻塞；`try_send(x) -> Bool`、`try_recv() -> Option<T>` 非阻塞；`close()`（幂等，唤醒等待者，已排队值仍可收）、`is_closed()`、`is_empty()`、`len()`。关闭后 `send`/空队列 `recv` 会 panic；多生产者/多消费者安全，FIFO。队列节点由运行时堆分配，不可达后可被 GC 回收（但 worker 存活期间 GC 不触发）。
- `Mutex<T>`：`Mutex::new(v)`；`m.lock() -> MutexGuard<T>`、`m.try_lock() -> Option<MutexGuard<T>>`、`m.with(|v| ...) -> T`（加锁、传入负载副本、写回返回值、解锁）。守卫 `g.get()` 返回深克隆、`g.set(v)` 要求 `var g`、`g.unlock()` 释放。`Mutex`/守卫是共享句柄（复制句柄共享同一把锁）；**没有 `Drop`，必须显式 `unlock()`**（或优先用 `with`）。没有 poisoning：worker 持锁时 panic 会直接退出该线程，锁保持锁定；同线程重锁会 panic `cannot lock a Mutex already held by this thread`。
- 另有 `RwLock<T>`（读/写守卫）、`Condvar`、`Once`、`AtomicBool`/`AtomicU8/U16/U32/U64/Usize` 与 `Ordering`/`fence`（详见 [SPEC §8](../SPEC.md) 与 §14.5）。原子类型是安全操作，不需要 `unsafe`；同步原语与原子在 `aarch64-linux` 和 `x86_64-linux` 可用，`x86_64-windows` 目标明确拒绝。
- 闭包按值捕获：线程闭包捕获 `ch`/`counter` 等共享句柄或只读值；要更新共享状态请用 `Mutex`/`Channel`/原子，而不是修改捕获变量（编译错误）。H 没有静态可变全局变量。
- `async/await`（1.5.0 基础集）：`async fn f(...) -> R` 调用返回 `Task<R>` 并立即在后台线程开始；async 函数体内用 `.await` 等待（结果 `R`，子任务失败/取消会 panic 并向上传播）；同步代码用 `block_on(task)`。`Task<T>` 还支持 `cancel()`（协作取消，在入口与 `.await` 检查点生效）、`timeout(ms) -> Option<T>`；`join_all(tasks)` 返回 `Array<Result<T,String>>`，`select(tasks)` 返回 `Option<TaskResult<T>>`（`index` + `result`，消费首个完成任务）。首版实现为 worker+watcher 两个 OS 线程/任务 + 1 ms 轮询，仅支持自由 async 函数（async 方法/块/闭包不支持），结果通道单消费者；未使用 async 的程序不发射 prelude 函数。示例：
  ```hydro
  async fn add(a: Int, b: Int) -> Int { a + b }
  async fn twice(x: Int) -> Int {
      let t = add(x, x)
      t.await
  }
  fn main() {
      println("{}", block_on(twice(3)))  // 6
  }
  ```
- 限制：async 任务不是无栈状态机/没有异步 IO adapter（任务里的 `Channel.recv` 仍阻塞 worker 线程）；没有 `Drop`/RAII；线程栈由运行时 mmap 分配且不回收；Channel 节点等堆块由运行时堆分配，可被 GC 回收（但 worker 存活期间 GC 不触发）；`JoinHandle` 未 `join` 时线程仍会运行。长时间运行的程序要控制每轮分配（第 6 章）。

## 限制与平台速查

| 能力 | `aarch64-linux` | `x86_64-linux` | `x86_64-windows` |
|---|---|---|---|
| 核心语言、集合（`Set` 除外）、泛型、FFI | 支持 | 支持 | 支持（细节见 README §8） |
| `Set<T>`、数组模式 | 支持 | 支持 | 拒绝（`not supported by the x86_64-windows target yet`） |
| `unsafe`/裸指针/volatile/布局/`repr` | 支持 | 支持 | 支持（W5 起；能力集会随版本变化） |
| `raw_alloc`/`raw_free`、panic handler、全局分配器 | 支持 | 支持 | 拒绝 |
| 原子类型、`Mutex`/`RwLock`/`Condvar`/`Once` | 支持 | 支持 | 拒绝 |
| `async`/`await`、`Task<T>`、`block_on`/`join_all`/`select`/`cancel`/`timeout` | 支持 | 支持 | 支持（Win32 x64 云端实测 `async_basic` 输出与 ARM64 一致） |
| X11/ALSA 窗口与音频 | 支持（需 FFI flags） | 支持（需 FFI flags） | 用 Win32/WinMM（不同 flags） |

其它限制：运行时堆带保守标记-清除 GC + 空闲链表（1.2 起；不可达堆块回收；线程栈/区域映射不回收；`raw_alloc` 程序与自定义 `#[global_allocator]` 程序禁用 GC；保守扫描可能保留假阳性）；没有生命周期/别名/空指针运行时检查；没有全局变量；无宏、内联汇编、`no_std` freestanding；async 仅为最小线程化实现（见上）。准确细节以 [README](../../README.md) §8 与 [SPEC](../SPEC.md) 为准；本文档与编译器实测冲突时以 `./build/hydrogen` 为准。

## 常见错误与坑

- **忘记 `--include`**：`extern "C"` 函数没有头文件会报 `extern function '...' requires at least one header`。命令示例：`./build/hydrogen run 文件.hydro --include string.h`。项目模式下写进 `[ffi] includes`。
- **忘记 `unsafe`**：解引用/指针算术/volatile/`raw_alloc` 都会报 `... is unsafe and requires an unsafe block or unsafe fn`。不要为了消除报错而把大段安全代码塞进 `unsafe`，只包住真正的原始内存操作。
- **`addr_of` 的参数不是位置**：`addr_of(1 + 2)`、`addr_of_mut("abc")`、对 `Array<Bool>` 元素或闭包捕获变量取地址都会被拒绝。`addr_of_mut` 还要求变量/字段根是可变的。
- **把指针当普通值**：指针不能打印、排序、作 Map 键；`==` 只比较同类型指针的地址。解引用前自己保证非空、有效、对齐（`raw_alloc` 的返回值用 `is_null()` 检查）。
- **`raw_alloc` 失败不 panic**：`size <= 0` 或映射失败返回 null；先检查 `is_null()` 再使用。`raw_free(null, 0)` 是 no-op。
- **`--` 忘记写**：`./build/hydrogen run gui_demo.hydro --headless` 会报 `unknown run option '--headless'`；程序参数要放在 `--` 后面（第 6 章）。
- **`import` 路径写错**：路径相对于**当前文件**，不是相对于仓库根或当前目录；`import "lib/util.hydro"` 会在当前文件目录下找 `lib/util.hydro`。找不到时报 `cannot resolve import`。
- **扁平命名空间冲突**：两个被导入模块都定义 `parse` 会冲突；用不同名字或重命名自己的函数（没有别名导入）。
- **`channel()` 没有类型上下文**：`let ch = channel()` 无法推断 `T`；写 `let ch: Channel<Int> = channel()`。
- **忘记 `unlock`**：`let g = m.lock()` 后必须 `g.unlock()`，或改用 `m.with(|v| ...)`；H 没有析构自动释放。worker 在持锁时 panic 会让锁永远不释放。
- **`--target` 与平台能力**：在 x86_64-windows 目标上编译 `Set`/数组模式/原子/同步原语/`raw_alloc` 会被拒绝；交叉构建时请先看上面的速查表和 `hydrogen check` 的诊断。

## 练习

### 练习 1：导入并使用模块

导入 `tests/learn/math_utils.hydro`，在 `main` 中打印 `add_ints(10, 20)` 和 `square_int(9)`。

<details>
<summary>参考答案</summary>

```hydrogen
import "../../tests/learn/math_utils.hydro"

fn main() {
    println("{}", add_ints(10, 20))
    println("{}", square_int(9))
}
```

相对路径相对于你的文件所在目录解析：在仓库的 `examples/learn/` 目录中引用 `tests/learn/` 时写 `../../tests/learn/math_utils.hydro`。

</details>

### 练习 2：用裸指针交换两个整数

写 `unsafe fn swap(a: *mut Int, b: *mut Int)`，在 `main` 中用 `addr_of_mut` 取得 `x`/`y` 的指针，交换后打印结果。

<details>
<summary>参考答案</summary>

```hydrogen
unsafe fn swap(a: *mut Int, b: *mut Int) {
    let tmp = *a
    *a = *b
    *b = tmp
}

fn main() {
    var x = 1
    var y = 2
    unsafe {
        swap(addr_of_mut(x), addr_of_mut(y))
    }
    println("x={} y={}", x, y)
}
```

</details>

## 延伸阅读

- [语言规范](../SPEC.md) §4.8 导入、§4.9 `extern` 与调用约定、§14 系统编程（§14.1–§14.4 unsafe/裸指针/volatile/布局，§14.5 原子，§14.7 系统钩子）、§8 同步原语、§9 并发内建。
- [README](../../README.md) §4.9、§4.17 FFI、§4.18 并发、§5 命令行与 `hydrogen.toml`、§8 已知限制。
- 示例：[examples/learn/10_unsafe_pointers.hydro](../../examples/learn/10_unsafe_pointers.hydro)、[11_threads_channels_mutex.hydro](../../examples/learn/11_threads_channels_mutex.hydro)、[12_imports.hydro](../../examples/learn/12_imports.hydro)；[tests/run/systems_raw_ptr_basic.hydro](../../tests/run/systems_raw_ptr_basic.hydro)、[tests/run/systems_raw_alloc.hydro](../../tests/run/systems_raw_alloc.hydro)、[tests/run/threads.hydro](../../tests/run/threads.hydro)、[tests/run/ffi_demo.hydro](../../tests/run/ffi_demo.hydro)。
- 文档：[FFI_DESIGN.md](../FFI_DESIGN.md)、[DEBUG.md](../DEBUG.md)、[X64_BACKEND.md](../X64_BACKEND.md)。
- 下一章：[第 6 章：用纯 H 写 GUI 与游戏](06-gui-and-games.md)。
