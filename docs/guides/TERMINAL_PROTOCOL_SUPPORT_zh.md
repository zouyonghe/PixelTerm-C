# 终端与图形协议支持说明

*[English](TERMINAL_PROTOCOL_SUPPORT.md) | 中文 | [日本語](TERMINAL_PROTOCOL_SUPPORT_ja.md)*

本页整理了 PixelTerm-C 当前有据可查的终端与图形协议支持情况，目的是帮助你理解 `auto` 自动探测逻辑以及手动覆盖方式，并非终端优劣排名。

## 阅读说明

- **已有完整说明**：表内已给出明确起点，可优先按对应协议或配置示例尝试。
- **已有参考说明**：PixelTerm-C 内置了较可能的协议提示，但若 `auto` 仍回退到文本模式，你可能需要手动测试 `--protocol`。
- **仅识别终端**：PixelTerm-C 能识别该终端家族，但在本地手动验证前，不要默认其支持图形输出。
- 任何非 `auto` 的 `--protocol` 参数，或 `config.ini` 中非 `auto` 的 `protocol = ...` 配置，都会直接跳过自动探测并使用指定协议。
- 在 `auto` 模式下，程序会先根据 `TERM`、`TERM_PROGRAM` 或终端专属环境变量匹配提示，并仅对该提示对应的候选协议按 `sixel` -> `iterm2` -> `kitty` 顺序探测。
- 若提示内协议返回肯定信号，则直接采用；否则（除下文 Warp 例外）会继续按同样的 `sixel` -> `iterm2` -> `kitty` 顺序执行通用探测——即使在直连 SSH 下只有 `TERM=xterm-256color` 也会探测。
- 各类协议的确认条件：Sixel 需要完整的主设备属性（DA1）响应包含能力 `4`；Kitty 会发送一条不显示、不存储图片的查询并等待匹配的 `OK` 回复（同时保留完整的 kitty/Ghostty/libghostty 身份回复作为兼容依据）；iTerm2 依赖完整的 iTerm2 身份回复而非普通状态响应（属于兼容信号，不是通用的图形能力查询）。
- 探测无结论时回退到文本模式。唯一例外是 Warp 专用 Kitty 回退：当 `TERM_PROGRAM=WarpTerminal` 且提示探测无结论时，无论本地还是直连 SSH，都会在通用探测前直接选用 Kitty，并跳过 Sixel 与 iTerm2 通用探测。其他终端的环境变量提示本身不会直接启用图形输出。
- 如果你已经明确目标协议，或远程/透传环境导致 `auto` 停留在文本模式，建议使用 `--protocol` 或在 `config.ini` 中配置终端专属覆盖。

## 已有协议说明的终端

| 终端 | 协议说明 | 状态 | 备注 |
|------|----------|------|------|
| WezTerm | kitty、sixel、可选的 iTerm2 覆盖 | 已有完整说明 | `config.example.ini` 提供 `[WezTerm] protocol = iterm2` 示例。 |
| kitty | kitty | 已有完整说明 | 可用 `--protocol kitty` 强制指定；在常规窗口尺寸下，原生 kitty 的直传与共享内存差异通常较小。 |
| iTerm2 | iTerm2、sixel | 已有完整说明 | 可用 `--protocol iterm2` 强制指定。 |
| Ghostty | kitty | 已有参考说明 | 若 `auto` 停留在文本模式，可尝试 `--protocol kitty`。 |
| Rio | sixel | 已有参考说明 | 若 `auto` 停留在文本模式，可尝试 `--protocol sixel`。 |
| Warp | kitty | 已有参考说明 | `config.example.ini` 提供带兼容性参数的 `[WarpTerminal]` 示例；若共享内存视频导致 Warp 界面卡顿，建议改用 `kitty_transfer = direct`。 |
| Contour | sixel | 已有参考说明 | 若 `auto` 停留在文本模式，可尝试 `--protocol sixel`。 |
| Konsole | kitty | 已有参考说明 | 若 `auto` 停留在文本模式，可尝试 `--protocol kitty`。 |
| EAT | sixel | 已有参考说明 | 若 `auto` 停留在文本模式，可尝试 `--protocol sixel`。 |
| foot | sixel | 已有参考说明 | 若 `auto` 停留在文本模式，可尝试 `--protocol sixel`。 |
| mintty | iTerm2、sixel | 已有参考说明 | 若 `auto` 停留在文本模式，可测试 `--protocol iterm2` 与 `--protocol sixel`。 |
| mlterm | iTerm2、sixel | 已有参考说明 | 若 `auto` 停留在文本模式，可测试 `--protocol iterm2` 与 `--protocol sixel`。 |
| yaft | sixel | 已有参考说明 | 若 `auto` 停留在文本模式，可尝试 `--protocol sixel`。 |

## 已识别但无图形输出建议的终端

| 终端家族 | 状态 | 备注 |
|----------|------|------|
| Alacritty | 仅识别终端 | 暂无图形输出建议；除非已在本地验证手动覆盖，否则按文本模式预期。 |
| Apple Terminal | 仅识别终端 | 暂无图形输出建议；除非已在本地验证手动覆盖，否则按文本模式预期。 |
| ctx | 仅识别终端 | 暂无图形输出建议；除非已在本地验证手动覆盖，否则按文本模式预期。 |
| fbterm | 仅识别终端 | 暂无图形输出建议；除非已在本地验证手动覆盖，否则按文本模式预期。 |
| hurd / linux console / vt220 | 仅识别终端 | 默认按纯文本终端处理，除非你在自己的环境中验证过其他结果。 |
| rxvt / st / xterm | 仅识别终端 | 暂无图形输出建议；除非已在本地验证手动覆盖，否则按文本模式预期。 |
| VTE / Windows console | 仅识别终端 | 暂无图形输出建议；除非已在本地验证手动覆盖，否则按文本模式预期。 |

## 手动覆盖方式

```bash
# 本次运行强制指定协议
pixelterm --protocol kitty /path/to/image.jpg

# 保持文本模式，但优先使用四分块符号提升细节
pixelterm --protocol text --text-symbols quarter /path/to/image.jpg

# 所有可选协议值
pixelterm --protocol auto|text|sixel|kitty|iterm2 /path/to/image.jpg

# 对比 Kitty 视频传输方式
pixelterm --protocol kitty --kitty-transfer direct /path/to/video.mp4
pixelterm --protocol kitty --kitty-transfer shm /path/to/video.mp4
```

也可以在 `config.ini` 中配置 `protocol = auto|text|sixel|kitty|iterm2`。播放 Kitty 视频时，`kitty_transfer = auto|direct|shm` 控制走常规内联路径还是共享内存快速路径；文本渲染时，`text_symbols = auto|half|quarter` 控制使用终端安全默认符号集，还是切换为更偏重半块/四分块的手动符号集。终端专属分组按 `TERM_PROGRAM`、`LC_TERMINAL`、`TERMINAL_NAME`、`TERM` 顺序取第一个匹配项。完整参数与配置语法请见 [config.example.ini](../../config.example.ini) 和 [USAGE_zh.md](USAGE_zh.md)。

## Kitty 传输模式说明

- **`auto`（默认）**：保守检测 Kitty 视频是否适合走共享内存。未启用共享内存时，符合条件的帧会走与 `direct` 相同的内联 RGB24 路径；若启用了共享内存但在某帧失败，则直接回退到 Chafa 内联输出，不会预留无用的 RGB24 图像 ID。
- **`direct`**：跳过共享内存，将符合条件的不透明视频帧按终端区域和 8 MiB 像素数据上限做双线性等比缩放后，以内联 RGB24 发送。拉伸模式（关闭宽高比保护）、带透明通道、非默认伽马、开启色彩增强、处于 tmux/screen 环境或转换失败时，仍保留 Chafa 内联输出。RGB24 不保证与 Chafa 缩放逐像素一致；该模式用于规避特定终端的共享内存问题，而非强制走 Chafa 的对照模式。
- **`shm`**：强制对视频帧使用 Kitty 共享内存路径；若某帧共享内存初始化失败，会回退到 Chafa 内联输出，而不会转走 RGB24 路径。
- `PIXELTERM_KITTY_SHM=1` 仍保留作为 `auto` 下的调试开关，日常使用建议通过 `config.ini` 或 `--kitty-transfer` 配置。
- RGB24 优化要求在工作线程启动前先通过终端分配一个有效的图像 ID：程序会发送不可见的 1×1 像素并限时等待回复（本地 120 ms，SSH 500 ms），缺失或格式无效时回退到 Chafa 输出。未拿到确认的图像 ID 时，PixelTerm-C 不会按图像编号删除（因为编号在客户端之间共享），未确认的占位图可能会保留到终端回收或重置。暂停时保留已确认的 ID；停止播放、离开 Kitty 或切换到非 Kitty 渲染器时会释放。若删除命令的送达结果不明确，程序不会重放破坏性删除，仅重试 ST 帧结束序列，以免误删其他客户端复用的 ID（图像可能保留到终端回收/重置）；终端永久断开后亦无法保证清理完成。如果播放请求因清理旧预留失败而被阻断，会明确上报终端输出错误而非返回成功。
- 如果某个兼容 Kitty 的终端在 PixelTerm-C 之外也出现卡顿（例如鼠标持续转圈、切换标签页发卡），建议改用 `kitty_transfer = direct`——这通常说明终端自身的共享内存图形消费端已经过载。

在尚未尝试写入前就失败的已知 ID 释放命令，会继续保留在主线程清理队列中等待重试；只有已尝试写入且送达结果不明确的释放，才会降级为仅重试 ST 结束符。当前采取保守策略：即使文件描述符未报告任何写入进度，失败的 write 系统调用也视为送达不明确，宁可残留一张图也不重放破坏性删除；写入前的预检失败则会保留原命令供后续重试。

## 适用范围说明

- 本页用于日常排障与选型参考，不是完整的终端认证矩阵。
- 实际显示效果仍取决于终端版本、本地配置、远程会话链路以及运行时探测结果。
- 协议探测设有超时上限，高延迟 SSH 或屏蔽回复的环境仍可能回退到文本模式，此时建议为已知可用协议配置显式覆盖。暂不支持 tmux/screen 透传封装。
- 直连 SSH 下每种协议最多等待 500 ms（本地为 120 ms）。完全无回复时，3 轮探测合计约 1.5 秒（另加各自有界的查询前排空耗时）。该窗口覆盖了实测 147–178 ms 的 Rio/iTerm2 响应延迟且不改变优先级：iTerm2 同时宣告支持 Sixel，因此 `auto` 下可能优先选中 Sixel，如需指定 iTerm2 输出请显式使用 `--protocol iterm2`。
- 终端回复与按键消歧同样有时间上限：Escape 最多等待 250 ms 识别引导字节，未完成的回复状态在空闲 250 ms 或总计 2 秒后超时失效。由于终端回复与 Alt 组合键共用字节序列，极端延迟下无法做到百分百区分；超时后优先保障键盘恢复，慢速链路建议直接指定协议以跳过探测。
- 每次探测前都会建立有界且不清空缓冲的输入边界：此前已排队的回复或早于查询开始的半截回复不会用于确认当前查询，而普通按键会被完整保留。DA/XTVERSION 回复本身不含请求 ID，因此无法绝对区分在新查询发出后才开始到达的旧回复。
- 如果某个终端显式指定协议比 `auto` 更稳定，建议为该终端写入本地配置覆盖。
- Kitty 共享内存传输按设计仅适用于本机环境，请勿在 SSH、tmux 或 screen 中强行启用（除非你在专门测试支持该机制的环境）。

### 直连 SSH 下的动图播放

在原生 Kitty 终端中，符合条件的 GIF 与动画 WebP 在直连 SSH 下会采用内联 RGBA 帧上传而非共享内存：PixelTerm-C 会将各帧缩放到显示区域，上传期间保持静止，待完整循环提交后再交由终端侧播放。大体积上传会分批让出主循环，并在终端背压时保留部分写入进度；暂停与恢复已上传的循环不会重新发送帧数据，调整窗口大小也会保留当前的暂停状态。

该路径要求识别为原生 Kitty 并使用 Kitty 输出、未修改伽马与色彩增强、已知帧数在 2–512 帧之间、单帧缩放后不超过 8 MiB 且整段循环缩放后的 RGBA 总量不超过 256 MiB。超出条件时沿用既有的逐帧渲染路径；不支持 tmux/screen 透传。首次上传耗时仍取决于网络带宽，上传完成后播放时序由终端接管。

原生暂停与重绘快照使用独立的已显示播放时钟，而非预加载迭代器；恢复上传后会保留完整循环并切回已保存的帧位置。帧位置按命令提交时间估算，受实际终端与 SSH 延迟影响可能存在轻微偏移（不声称具备精确呈现确认）。在分块发送挂起期间，只要写入仍有正向推进就会刷新空闲超时，按 Escape 可立即取消且不会丢失先前排队的输入事件。
