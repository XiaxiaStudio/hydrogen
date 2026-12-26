# 任务：无头 gfx——渲染命令、哈希、检查点与捕获行（gfx-headless）

## 目标
使用仓库自带纯 H 2D 库 `stdlib/gfx/gfx.hydro`（评测工作目录已提供整个 `stdlib/gfx/`）在**无显示器/无头**模式下：构造图像、建立 `GfxCmd` 列表、渲染 64x48 画布、计算确定性哈希、解析检查点、生成捕获行。不需要也不允许打开窗口/ X11/音频。

## 约束
- 不读取 stdin/args/环境变量/文件；不写 PNG 文件（`gfx_capture_frame` 的 `png_dir` 传空串）。
- 把完整程序写入工作目录下的 `main.hydro`，并在开头 `import "stdlib/gfx/gfx.hydro"`（路径相对于 `main.hydro`）。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- 精确按下面的顺序与参数构建场景；哈希对像素/顺序敏感，任何偏差都会导致 `hash` 不匹配。

## 场景规格
1. 背景色 `bg = 0xFF101418`，画布宽高 `64 x 48`。
2. 图像（8x8）：`var img = gfx_image_new(8, 8, 0xFF202020)`；用两层 `for y in 0..8`、`for x in 0..8`，当 `(x + y) % 2 == 0` 时执行
   `img = gfx_image_with_pixel(img, x, y, 0xFF40C0FF)`。
   建立 `var images: Array<Image> = []` 并 `images.push(img)`（图像索引为 0）。
3. 命令列表 `var cmds: Array<GfxCmd> = []`，按**此顺序**压入：
   1. `gfx_clear(bg)`
   2. `gfx_fill_rect(8, 8, 16, 8, 0xFFFFE040)`
   3. `gfx_draw_rect(4, 4, 40, 24, 0xFFE04040)`
   4. `gfx_blit(0, 0, 0, 8, 8, 52, 4)`（图像索引 0；源区域 (0,0) 大小 8x8；目标左上角 (52,4)）
   5. `gfx_text(6, 34, "H1.5", 0xFFFFFFFF, 1)`

## 输出规格（按顺序）
1. `let hash = gfx_render_hash(64, 48, bg, cmds, images)`；打印 `hash=<gfx_hex64(hash)>`（16 位小写十六进制，带前导零）。
2. `let canvas = gfx_render(64, 48, bg, cmds, images)`；打印 `render_match=<canvas.hash() == hash>`（应为 true）。
3. `match gfx_parse_checkpoints("0,2,4", 5)`：
   - `Ok(cps)`：打印 `checkpoints=<cps>`；再打印 `in=<gfx_in_checkpoints(cps, 0)> <gfx_in_checkpoints(cps, 1)> <gfx_in_checkpoints(cps, 4)>`；
   - `Err(e)`：打印 `cp_err=<e>`。
4. `match gfx_capture_frame(canvas, 2, "", "demo")`：
   - `Ok(cap)`：打印 `capture=<gfx_capture_line(cap)>`（`png_dir` 为空时捕获行不含 `png=` 部分）；
   - `Err(e)`：打印 `cap_err=<e>`。
5. `match gfx_parse_checkpoints("0,9", 5)`（帧 9 超出 0..4）：`Ok(_)` 打印 `bad_cp=ok`，`Err(_)` 打印 `bad_cp=err`（应为 err）。
6. 返回 `0`。

## 提示
- 库 API 摘要（可查看 `stdlib/gfx/*.hydro`）：`gfx_image_new(w, h, fill)`、`gfx_image_with_pixel(img, x, y, color)`、`gfx_clear`/`gfx_fill_rect`/`gfx_draw_rect`/`gfx_blit`/`gfx_text` 返回 `GfxCmd` 值、`gfx_render(w, h, bg, cmds, images) -> Canvas`、`gfx_render_hash(...) -> Int`、`Canvas::hash() -> Int`、`gfx_hex64(v: Int) -> String`、`gfx_parse_checkpoints(spec, total) -> Result<Array<Int>, String>`、`gfx_in_checkpoints(cps, frame) -> Bool`、`gfx_capture_frame(canvas, frame, png_dir, prefix) -> Result<FrameCapture, String>`、`gfx_capture_line(cap) -> String`。
- `gfx_hex64` 固定输出 16 位十六进制（不足补零）。
- `gfx_capture_frame` 的 `png_dir` 为 `""` 时不会写文件，捕获行的 `hash=` 与场景渲染哈希一致。

## 自测
`hydrogen run main.hydro`（工作目录需有 `stdlib/gfx/`），或
`python3 tests/agent_eval/run_agent_eval.py --task gfx-headless --solution-dir <包含 main.hydro 的目录>`（运行器会自动放入 `stdlib/gfx/`）。
