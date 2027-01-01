# 第 6 章：用纯 H 写 GUI 与游戏

> 目标：理解 `stdlib/gfx` 的两层绘图模型（`Canvas` 与 `GfxCmd`+`gfx_render`），会用无头渲染做确定性像素测试，能按 `examples/gui_demo.hydro` 与 `examples/games/*` 的模式组织帧循环，并知道运行时 GC 与无回收缓冲区下长运行程序的内存注意事项。
> 预计时间：45–60 分钟。前置：[第 2 章](02-collections-and-strings.md)、[第 5 章](05-systems-unsafe-ffi.md)。

`stdlib/gfx/` 是用纯 H 写的 2D 图形库，没有编译器魔法，也没有第三方依赖（只有可选的 X11/ALSA/Win32 后端用 FFI）。它“无头优先”：先在没有窗口的情况下确定性地渲染、哈希、对比像素，再决定是否打开窗口。完整参考见 [docs/GAME_DEV.md](../GAME_DEV.md)，标准库模块见 [docs/STDLIB.md](../STDLIB.md)。

## 6.1 库的层次与导入

- **纯模块**（不需要 FFI 参数）：`gfx.hydro` 是伞形导入，包含 `color`、`bytes`、`font`、`image`、`zlib`、`png`、`bmp`、`wav`、`canvas`、`input`、`headless`、`assets`、`audio`。
- **窗口/音频后端**（需要 FFI）：`x11.hydro`（Linux X11）、`alsa.hydro`（Linux ALSA）、`win32.hydro`/`winmm.hydro`（Windows）；`backend.hydro` 提供便携的 `gfx_window_*`/`gfx_audio_*` API，并导入上述后端。
- 导入路径相对于**当前文件**：`examples/games/*.hydro` 和 `examples/learn/*.hydro` 里写 `import "../../stdlib/gfx/gfx.hydro"`。
- 像素：`Int` 值 `0xAARRGGBB`（RGBA8888，直通 alpha）；帧缓冲行主序、左上角原点：`pixels[y * w + x]`。`gfx_rgb`/`gfx_rgba`/`gfx_blend_over` 等颜色辅助在 `color.hydro`。
- 尺寸上限：画布/图像每边最多 4096 像素、总像素最多 4,194,304；超过时 `Canvas::new` 等 panic（`panic: image exceeds size limits`），解码器则返回 `Err`。

## 6.2 无头渲染：`GfxCmd` + `gfx_render`

```hydrogen
import "../../stdlib/gfx/gfx.hydro"

fn scene(frame: Int) -> Array<GfxCmd> {
    var cmds: Array<GfxCmd> = []
    cmds.push(gfx_fill_rect(0, 0, 64, 48, 0xFF16202C))
    cmds.push(gfx_draw_rect(0, 0, 64, 48, 0xFF8FB6D9))
    cmds.push(gfx_fill_rect(8 + frame * 8, 20, 8, 8, 0xFFFFE040))
    cmds.push(gfx_text(4, 4, "frame " + str(frame), 0xFFFFFFFF, 1))
    cmds
}

fn main() -> Int {
    let noimg: Array<Image> = []
    for f in 0..3 {
        let canvas = gfx_render(64, 48, 0xFF101418, scene(f), noimg)
        let cap = gfx_capture_frame(canvas, f, "", "demo").unwrap()
        println("{}", gfx_capture_line(cap))
    }
    0
}
```

上面的 64×48 程序可直接保存运行；仓库里的配套示例 `examples/learn/13_headless_gfx.hydro` 是 96×64 的版本，运行它（不需要任何编译参数，也不需要 `DISPLAY`）：

```bash
./build/hydrogen run examples/learn/13_headless_gfx.hydro
# frame=0 size=96x64 hash=5cd1490597d1fecb
# frame=1 size=96x64 hash=420d63e854e150ea
# frame=2 size=96x64 hash=3de1fcff3c662d4c
```

- **两层绘图模型**：`Canvas` 是不可变帧缓冲（`w`、`h`、`pixels` 等字段），每个操作（`fill_rect`、`draw_rect`、`draw_line`、`draw_pixel`、`blit`、`blit_scaled`、`draw_text`、`set_clip` 等）返回**新** `Canvas`，适合工具、小图、截图和资源生成（每次调用会复制帧缓冲）。
- **`GfxCmd` 保留命令**：`gfx_clear`/`gfx_fill_rect`/`gfx_draw_rect`/`gfx_draw_line`/`gfx_draw_pixel`/`gfx_blit`/`gfx_blit_scaled`/`gfx_text`/`gfx_set_clip`/`gfx_reset_clip` 返回命令值，放进 `Array<GfxCmd>`。`gfx_render(w, h, bg, cmds, images)` 分配一次帧缓冲并原地光栅化所有命令；`gfx_render_hash(...)` 直接返回哈希。`images: Array<Image>` 是 `Blit`/`BlitScaled` 的图元表（命令只存下标，启动时构建一次并保持不变）。
- 内建 8x8 位图字体只覆盖可打印 ASCII 32..126；非 ASCII 的 UTF-8 序列渲染为一个占位字形。文字宽度可用 `gfx_text_width(text, scale)`。
- `Canvas::hash()` 是 `(w, h, pixels)` 的确定性 FNV-1a 64 位哈希；`gfx_capture_frame(canvas, frame, png_dir, prefix)` 计算哈希，并在 `png_dir` 非空时保存 PNG；`gfx_capture_line(cap)` 输出固定格式 `frame=N size=WxH hash=<16 hex>[ png=<path>]`。

## 6.3 以 `gui_demo` 与 `examples/games/*` 为案例

`examples/gui_demo.hydro` 是一个 720×480 的纯 H 动画窗口（氢原子 + 遥测面板）。它导入 `backend.hydro`，因此**即使只做无头渲染也要带 X11/ALSA 的 FFI 参数**；程序参数必须放在 `--` 之后：

```bash
# 无头渲染 2 帧并保存 PNG 到已存在的目录（不创建窗口，不需要 DISPLAY）
./build/hydrogen run examples/gui_demo.hydro \
    --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h \
    --link X11 --link asound -- --headless --frames 2 --out /tmp
# 输出：
# saved /tmp/gui-demo-0002.png
# headless frames=2 size=720x480 theme=0 hash=751b61435811749a
```

- `gui_demo` 参数：`--headless`（默认 120 帧）、`--frames N`、`--out DIR`（写 `DIR/gui-demo-<frame 补零 4 位>.png`，目录不存在会报 `gui_demo: save_png: cannot open file for writing: ...` 并以 1 退出）、`--fps N`（窗口模式，1..240，默认 60）、`--bench N`（无窗口重复渲染并报告 µs/帧与 fps 上限，输出含耗时，**不适合做 golden**）、`--help`。窗口模式按 SPACE 暂停、R 重置、鼠标左键切主题、ESC 关闭。窗口模式在无 `DISPLAY` 时打印 `gui_demo: x11: cannot open display (is DISPLAY set and an X server running?)` 并退出 1。
- `examples/games/{snake,tetris,pong}.hydro` 共享 `game_common.hydro`，同样导入 `backend.hydro`，因此要带相同 flags。无头运行要求帧数覆盖检查点，或显式传 `--checkpoints`：

```bash
./build/hydrogen run examples/games/snake.hydro \
    --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h \
    --link X11 --link asound -- --headless --frames 30 --checkpoints 0,15,29
# frame=0 size=288x208 hash=5d08fac8603b298b
# frame=15 size=288x208 hash=0c5e3436c9b23c0b
# frame=29 size=288x208 hash=49a8e765a6ff408b
# final frame=29 score=0 alive=true eaten=0 gameovers=0
```

- 游戏通用参数：`--headless`、`--interactive`、`--frames N`、`--checkpoints SPEC`（`all`/`none`/`0,15,30`）、`--out DIR`、`--script PATH`、`--seed N`、`--fps N`、`--audio`、`--audio-device NAME`（`null` 是无设备测试 sink）、`--help`。默认不开音频设备；不加 `--audio` 时所有输出与像素哈希不变。窗口模式下 `R` 重开、`Esc` 退出，蛇/俄罗斯方块支持方向键或 WASD，Pong 支持 Up/Down 或 W/S。
- 完整确定性检查：`python3 tests/games/run_game_tests.py`（资源/编解码/字体/PNG/BMP/WAV/三示例无头像素哈希/X11 合成事件/无 DISPLAY 错误路径等；当前实测 `38 passed, 0 failed`，约 10 秒；加 `--windows-host` 可包含真实 Windows 主机检查）。
- 纯 `gfx` 测试（`tests/run/game_*.hydro`）**不需要**任何 FFI 参数；它们导入 `../../stdlib/gfx/gfx.hydro`，直接 `gfx_render` 并打印检查点。`examples/learn/13_headless_gfx.hydro` 是本章的最小可运行示例。
- `--headless` 不会打开窗口或音频设备，所以没有 `DISPLAY`/声卡也能跑；`--interactive` / 窗口模式才需要桌面（Linux 的 X11 或 XWayland，Windows 桌面）。Windows 交叉构建用 `--target=x86_64-windows` 与 `--include stdlib/gfx/win32_min.h --link kernel32 --link user32 --link gdi32 --link winmm`（**不要**传 X11/ALSA flags），详见 [GAME_DEV §14](../GAME_DEV.md)。

## 6.4 窗口与帧循环：`gfx_window_*`

```hydrogen
// 仅编译检查（hydrogen check 通过）；真正运行需要 DISPLAY（Linux）或 Windows 桌面，
// 并按 6.3 带 X11/ALSA 或 Win32/WinMM 的 flags。
import "../../stdlib/gfx/gfx.hydro"
import "../../stdlib/gfx/backend.hydro"

fn scene(x: Int) -> Array<GfxCmd> {
    var cmds: Array<GfxCmd> = []
    cmds.push(gfx_fill_rect(0, 0, 160, 120, 0xFF101418))
    cmds.push(gfx_fill_rect(x, 50, 8, 8, 0xFFFFE040))
    cmds
}

fn main() -> Int {
    match gfx_window_open("Dot", 160, 120) {
        Result::Ok(win) => {
            var input = gfx_input_state_new()
            var x = 8
            let noimg: Array<Image> = []
            var running = true
            while running {
                input = gfx_input_begin_frame(input)
                input = gfx_input_apply(input, gfx_window_poll(win))
                if input.quit || gfx_key_down(input, GFX_KEY_ESC) {
                    running = false
                } else {
                    if gfx_key_down(input, GFX_KEY_RIGHT) {
                        x += 2
                    }
                    if gfx_key_down(input, GFX_KEY_LEFT) {
                        x -= 2
                    }
                    gfx_window_present(win, 0xFF101418, scene(x), noimg)
                    sleep_ms(16)
                }
            }
            gfx_window_close(win)
            0
        }
        Result::Err(e) => {
            println("cannot open window: {}", e)
            1
        }
    }
}
```

- `gfx_window_open(title, w, h) -> Result<GfxWindow, String>`、`gfx_window_poll(win) -> Array<InputEvent>`、`gfx_window_present(win, bg, cmds, images)`、`gfx_window_close(win)`、`gfx_window_set_title(win, title)` 定义在 `backend.hydro`（按目标选择 X11 或 Win32）。只导入 `gfx.hydro` 的程序不能用这些函数。
- 输入：`gfx_input_state_new()` 创建状态；每帧 `gfx_input_begin_frame(input)` 再 `gfx_input_apply(input, events)`；用 `gfx_key_down(input, GFX_KEY_*)`（按住）、`gfx_key_pressed(...)`（本帧按下）、`gfx_mouse_pressed(...)`、`input.quit`、`input.mouse_x/y` 等读取。逻辑键常量在 `input.hydro`（`GFX_KEY_LEFT/RIGHT/UP/DOWN/SPACE/ESC/...`）。
- 呈现：`gfx_window_present` 在 X11 上把命令列表直接重放为 Xlib 请求（不分配 H 帧缓冲）；在 Win32 上会先 `gfx_render` 再 `BitBlt` 到窗口。需要逐像素自行光栅化时用 6.5 的常驻 `Canvas` 方案。
- 时序：示例用 `sleep_ms(1000 / fps)` 做简单节拍（无 vsync）；`gui_demo` 用截止时间混合睡眠/自旋；`--fps` 只是目标值。帧率、耗时不要写进 golden。
- 无头优先：把游戏逻辑写成 `step(state, input) -> state` 和 `scene(state) -> Array<GfxCmd>`，无头测试用脚本输入（`gfx_input_script_parse`/`gfx_input_apply_script`）驱动同一套逻辑；窗口循环只是另一个驱动源。

## 6.5 帧循环与零分配模式

H 的原生运行时在 1.2 阶段一起使用 **保守标记-清除 GC + 大小类空闲链表**（不再是只增不减的 bump allocator）：不可达的 `Array`、`Canvas`、`String`、闭包、`Box`、迭代器状态、Channel 节点等堆块会被回收复用。但 GC 有初始 8 MiB 阈值，且线程栈（1 MiB mmap）/区域映射不回收、worker 存活期间不触发、保守扫描可能保留形似指针的垃圾，所以**每帧分配**的交互程序仍会出现高 RSS 高水位、GC 扫描开销甚至 OOM。`docs/GAME_DEV.md` §11 记录：`Canvas` 每次值操作约分配两个帧缓冲；`gfx_render` 在 320×240 上每帧约分配 1.2 MB（帧缓冲 + 最终切片）；旧版 `gui_demo` 帧循环每帧新建命令列表并渲染 720×480 的 `Canvas`，约 870 帧即 OOM（GC 前基线）。

`examples/gui_demo.hydro` 的应对（见文件里的 “Zero-allocation frame renderer” 注释与 `demo_fb_scene`）：

1. **启动时一次性分配**：`Canvas::new(W, H, BG)` 只分配一个 720×480 的常驻画布；`demo_labels_build()` 把所有标签预先转成 `Array<Int>` 字形索引（`demo_glyphs`），避免每帧生成 `String`/格式化。
2. **裸指针原地绘制**：`let base = addr_of_mut(canvas.pixels[0]) as Int`，之后 `demo_fb_scene(base, ...)` 用 `*mut Int` 直接写像素，规则与 `gfx` 光栅器一致（`FillRect`/`DrawRect`/`DrawLine`/`Text`）。帧循环不再创建 `GfxCmd`/`Canvas`/字符串，所以只有启动时的小缓冲常驻，可长期运行。
3. **复用同一渲染函数**：Windows 窗口循环 `demo_windowed_win32` 每帧 `demo_fb_scene(pixels, ...)` 后把像素拷进 DIB（`demo_present_win`，两次像素合并成一次 8 字节写）再 `BitBlt`；`--headless` 与 `--bench` 也调用 `demo_fb_scene` 写同一个常驻画布，只是最后哈希/保存 PNG 或计时。
4. **注意范围**：`gui_demo` 的便携 X11 窗口路径（`demo_windowed_portable`）仍然每帧调用 `demo_scene(...)` 生成 `GfxCmd` 列表再 `gfx_window_present`；X11 播放命令列表不分配帧缓冲，但**命令列表和其中的字符串仍是 H 堆分配**，所以 Linux X11 窗口模式下并非严格零分配。真正零分配的 `demo_fb_scene` 路径用于 Windows 窗口、`--headless` 和 `--bench`。长时间运行 X11 会话时，请把该模式迁移到自己的常驻帧缓冲（或在内存预算内控制每帧分配；GC 会回收不可达的每帧命令列表，但无法消除帧间分配开销与高水位）。

下面是一个最小化的“常驻画布 + 裸指针”无头演示（可直接运行；注意 `println` 本身会分配字符串，所以只在循环外打印一次）：

```hydrogen
import "../../stdlib/gfx/gfx.hydro"

fn main() -> Int {
    // 只分配一次画布；帧循环通过裸指针原地改像素，不再分配 Canvas/命令列表。
    var canvas = Canvas::new(64, 48, 0xFF101418)
    let base = addr_of_mut(canvas.pixels[0]) as Int
    var last_hash = 0
    var f = 0
    while f < 4 {
        unsafe {
            let p = base as *mut Int
            // 清空整个画布为背景色，再画当前方块（全程无堆分配）
            var i = 0
            while i < 64 * 48 {
                p.add(i).write(0xFF101418)
                i += 1
            }
            let x = 8 + f * 8
            var y = 0
            while y < 8 {
                var xoff = 0
                while xoff < 8 {
                    p.add((24 + y) * 64 + x + xoff).write(0xFFFFE040)
                    xoff += 1
                }
                y += 1
            }
        }
        last_hash = canvas.hash()
        f += 1
    }
    println("final_hash={}", gfx_hex64(last_hash))
    0
}
```

运行结果：`final_hash=1c766a0eab66f26b`（1.2.0 与 1.4.26 实测一致，确定性）。

- 该模式要求 `var canvas`（`addr_of_mut` 需要可写位置），并在 `unsafe` 中做指针写；越界写是未定义行为（编译器不做边界检查），请自己保证下标在 `0..w*h` 内、像素格式正确。
- 不要对 `Array<Bool>` 元素取地址（按位打包，见第 5 章）；`Canvas.pixels` 是 `Array<Int>`，每个元素 8 字节，可以按 `y * w + x` 索引。
- 游戏示例（snake/tetris/pong）采用较轻的模式：每帧只分配小状态和命令列表（每帧几 KB），X11 用 `x11_present` 重放命令，不分配帧缓冲；只在检查点/无头模式下调用 `gfx_render`。`docs/GAME_DEV.md` §11 的估算：小画布下 20 个 `Canvas` 值操作约 32 ms/帧并泄漏约 24 MB，远大于命令列表方案。需要长跑时优先选“常驻帧缓冲 + 裸指针”或“命令列表 + `x11_present` + 控制每帧分配”。
- 其它内存热点：每帧保存 PNG（PNG 编码使用 stored DEFLATE，288×208 约 25–35 ms、输出约 240 KB，字符串构造还有额外临时分配）；`Array.join` 是二次复杂度拼接；`--audio` 每帧渲染/复制约 50 KB（30 fps 约 1.5 MB/s，默认关闭）；`AudioClip`/`AudioVoice` 的值复制会深克隆 PCM 数组。

## 6.6 无头像素测试

- 用固定帧数、固定输入脚本/种子、整数运算的确定性模拟；检查点由 `gfx_parse_checkpoints("0,15,29", total)` 给出；每个检查点渲染后打印 `gfx_capture_line`（只含帧号、尺寸、哈希，可选 `png=` 路径）。
- 输出只包含确定性内容：不要打印 `now_ms`/`monotonic_ms`/耗时/fps（`--bench`、窗口模式统计都不适合 golden），不要打印绝对路径（`--out` 的 `png=` 路径取决于目录）；测试时通常不传 `--out`，或只在本地生成截图。
- 金标对比：`tests/run/game_*.hydro` 用 `.out` 做逐字节对比；`examples/learn/13_headless_gfx.out` 是本章示例的期望输出。`Canvas.hash()`/`gfx_render_hash` 的哈希是 FNV-1a 64 位、非负，`gfx_hex64` 输出 16 位小写十六进制。
- 需要看像素时：`gfx_capture_frame(canvas, frame, dir, prefix)`（`dir` 非空时写 PNG）、`Canvas::save_png/save_bmp/save_ppm`、`Canvas.pixel(x, y)` 或直接检查 `pixels[y * w + x]`；PNG 解码器/编码器/哈希都有独立测试。像素断言可直接 `assert(canvas.pixel(3, 4) == 0xFF...)`。
- 常用命令：`./build/hydrogen run tests/run/game_headless.hydro`（纯 gfx，无需 flags）；`python3 tests/games/run_game_tests.py`（完整游戏/资源/编解码/示例校验，38 项）；`python3 tests/learn/check_learn_examples.py`（本教程示例，含 `13_headless_gfx`）。
- 出现不一致时先确认：是否用了确定性输入/种子、是否把时间/路径写进输出、是否混用了 X11 重放与软件光栅化的不同路径、是否误用了旧 golden（编译器和库版本变化可能改变哈希，仓库用 `--target`/金标审计管理）。

## 常见错误与坑

- **`--headless` 写在 `--` 前面**：`./build/hydrogen run examples/gui_demo.hydro --headless` 会报 `hydrogen: unknown run option '--headless'`。程序参数必须在 `--` 之后。
- **忘了 FFI flags**：`gui_demo` 和 `examples/games/*` 导入 `backend.hydro`（含 X11/ALSA），即使 `--headless` 也要 `--include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h --link X11 --link asound`；纯 `gfx.hydro` 程序（如 `13_headless_gfx`、`tests/run/game_*.hydro`）不需要。`--include` 路径相对于当前工作目录，请从仓库根目录运行。
- **`--out` 目录不存在**：`gui_demo` 打印 `gui_demo: save_png: cannot open file for writing: ...` 并以 1 退出；先 `mkdir -p`。
- **无显示器时开窗口**：窗口模式打印 `x11: cannot open display ...` 并退出 1；用 `--headless` 做自动检查，交互验证留到桌面环境。
- **每帧 `gfx_render`/`Canvas` 值操作**：在长运行循环里会持续产生分配（GC 会回收不可达块，但仍有高水位与扫描开销）；窗口模式用命令列表 + `x11_present`，或常驻 `Canvas` + 裸指针；`gfx_render` 留给检查点/无头帧。Linux X11 的 `gui_demo` 路径仍有命令列表分配，见 6.5。
- **在热循环里格式化字符串/打印**：`println`、`str(...)`、字符串拼接都会分配；把日志移到循环外或采样输出。
- **文字与图像限制**：内建字体只画 ASCII（非 ASCII 是一个占位字形）；X11 的 `Blit` 回退为逐像素矩形，大图 blit 很慢（XImage 路径待做）；`Array.join`/PNG 编码在大数据量下开销明显。
- **窗口模式 flags 用错平台**：Windows 目标用 `--include stdlib/gfx/win32_min.h --link kernel32 --link user32 --link gdi32 --link winmm`，不要用 X11/ALSA flags；Windows 交互桌面未在本文档实测，详见 [GAME_DEV §14](../GAME_DEV.md)。
- **把 `--bench` 输出当 golden**：它包含 `total_ms`/`us_per_frame`/`max_fps` 等运行相关数字，只用于性能观测。

## 练习

### 练习 1：第一张无头画布

写一个程序：创建 `80x40` 画布，背景 `0xFF101820`；画一个白色 1 像素边框、一个位于 `(8, 8)` 的 `8x8` 红色方块、以及 `(40, 8)` 处的文字 `"H"`（scale 1）；用 `gfx_capture_frame` + `gfx_capture_line` 打印检查点行（不保存 PNG）。

<details>
<summary>参考答案</summary>

```hydrogen
import "../../stdlib/gfx/gfx.hydro"

fn main() -> Int {
    var cmds: Array<GfxCmd> = []
    cmds.push(gfx_draw_rect(0, 0, 80, 40, 0xFFFFFFFF))
    cmds.push(gfx_fill_rect(8, 8, 8, 8, 0xFFFF4040))
    cmds.push(gfx_text(40, 8, "H", 0xFFFFFFFF, 1))
    let noimg: Array<Image> = []
    let canvas = gfx_render(80, 40, 0xFF101820, cmds, noimg)
    let cap = gfx_capture_frame(canvas, 0, "", "exercise").unwrap()
    println("{}", gfx_capture_line(cap))
    0
}
```

（在仓库根的 `examples/learn/` 下运行时，导入路径 `../../stdlib/gfx/gfx.hydro` 正确。）

</details>

### 练习 2：无头跑 `gui_demo` 并保存第 10 帧

写出在仓库根目录用 `hydrogen run` 无头运行 `examples/gui_demo.hydro`、渲染 10 帧并把最终帧保存到已存在目录 `/tmp/out` 的命令；说明为什么必须包含 X11/ALSA 参数以及 `--`。

<details>
<summary>参考答案</summary>

```bash
mkdir -p /tmp/out
./build/hydrogen run examples/gui_demo.hydro \
    --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h \
    --link X11 --link asound -- --headless --frames 10 --out /tmp/out
```

`gui_demo` 导入 `backend.hydro`，后者导入 `x11.hydro`/`alsa.hydro`，其中有 `extern "C"` 声明，所以编译时要提供头文件（`--include`）和要链接的库（`--link`）；`--headless`、`--frames`、`--out` 是程序自己的参数，按约定放在 `--` 之后。输出应包含 `saved /tmp/out/gui-demo-0010.png` 和 `headless frames=10 size=720x480 theme=0 hash=...`（哈希以实际运行为准；无 `DISPLAY` 也能运行）。

</details>

## 延伸阅读

- [docs/GAME_DEV.md](../GAME_DEV.md)：设计概览、Canvas/GfxCmd/字体/图像编解码/输入/无头流程/X11 后端/音频/性能（§11）/故障排查（§13）/Windows（§14）。
- [docs/STDLIB.md](../STDLIB.md)：纯 H 标准库模块（regex/datetime/log/httpc）的背景与使用约定。
- [README](../../README.md) §1「图形界面示例（纯 H，gfx）」、§4.20「示例」、§8 已知限制。
- 源码与案例：[examples/gui_demo.hydro](../../examples/gui_demo.hydro)、[examples/games/snake.hydro](../../examples/games/snake.hydro)、[examples/games/tetris.hydro](../../examples/games/tetris.hydro)、[examples/games/pong.hydro](../../examples/games/pong.hydro)、[stdlib/gfx/](../../stdlib/gfx/)。
- 测试：[tests/run/game_headless.hydro](../../tests/run/game_headless.hydro)、[tests/games/run_game_tests.py](../../tests/games/run_game_tests.py)、[examples/learn/13_headless_gfx.hydro](../../examples/learn/13_headless_gfx.hydro) 及其 `.out`。
- 回到[学习路径索引](README.md)。
