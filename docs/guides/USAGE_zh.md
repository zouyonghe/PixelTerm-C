# 使用指南

*[English](USAGE.md) | 中文 | [日本語](USAGE_ja.md)*

```bash
# 查看单张图片（直接进入单图视图）
pixelterm /path/to/image.jpg

# 播放视频（音频可用时自动播放）
pixelterm /path/to/video.mp4

# 阅读电子书（PDF/EPUB/CBZ）
pixelterm /path/to/book.pdf

# 浏览目录（进入文件管理器）
pixelterm /path/to/directory

# 浏览当前目录（进入文件管理器）
pixelterm

# 查看版本号
pixelterm --version

# 查看帮助信息
pixelterm --help

# 关闭后台预加载
pixelterm --preload false /path/to/images

# 关闭备用屏幕缓冲区
pixelterm --alt-screen false /path/to/images
# 说明：主要用于 Warp 终端的兼容，一般无需手动关闭。

# 启用清屏兼容模式（可能略微影响性能）
pixelterm --clear-workaround /path/to/images
# 说明：主要用于 Warp 终端的显示兼容，一般无需开启。

# 开启抖动（Dithering）
pixelterm -D /path/to/image.jpg
# 或
pixelterm --dither /path/to/image.jpg

# 调整渲染质量系数 work factor（1–9，越高画质越细、耗时越长）
pixelterm --work-factor 7 /path/to/image.jpg

# 指定输出协议（auto、text、sixel、kitty、iterm2）
pixelterm --protocol kitty /path/to/image.jpg

# 指定 Kitty 视频传输方式（auto、direct、shm）
pixelterm --protocol kitty --kitty-transfer shm /path/to/video.mp4

# 设定视频目标帧率且不改变播放速度；设为 0 可取消配置中的帧率上限
pixelterm --fps 24 /path/to/video.mp4

# 调整文本模式符号集（auto、half、quarter）
pixelterm --protocol text --text-symbols quarter /path/to/image.jpg

# 调整图片渲染伽马值（默认 1.0）
pixelterm --gamma 0.8 /path/to/image.jpg

# 渲染前轻微增强色彩区分度（off、vivid）
pixelterm --color-enhance vivid /path/to/image.jpg

# 指定配置文件（默认读取 $XDG_CONFIG_HOME/pixelterm/config.ini；
# 若 XDG_CONFIG_HOME 未设置或为空，则回退到 $HOME/.config/pixelterm/config.ini）
pixelterm --config ~/.config/pixelterm/config.ini /path/to/image.jpg

# 用 `--` 终止选项解析，打开以 `-` 开头或形似参数的文件名
pixelterm -- --config=gallery.txt

# 配置文件格式：[default] 为通用默认值，另可按终端名建立分组
# （按 TERM_PROGRAM/LC_TERMINAL/TERMINAL_NAME/TERM 匹配）进行覆盖。
# 完整示例见 config.example.ini
```

## 补充说明

- 不传 `PATH` 直接运行 `pixelterm` 时，会在当前目录启动文件管理器。
- 遇到 `--` 后将停止解析命令行选项，并将紧随其后的单个参数作为 `PATH`；多余参数会直接报错。
- 程序会先加载配置文件再解析命令行参数，因此显式传入的 CLI 参数优先级更高。
- `--preload` 和 `--alt-screen` 支持 `true/false`、`yes/no`、`on/off`、`1/0` 等布尔写法。
- `--text-symbols` 仅作用于文本渲染，无论是显式指定 `--protocol text`，还是 `auto` 自动回退到文本模式都会生效。
- `--kitty-transfer` 仅影响通过 Kitty 协议播放的视频帧：
  - `auto` 为默认模式，会保守地检测共享内存是否可用。符合条件的 YUV420P 和 YUVJ420P 视频帧会按终端尺寸和 8 MiB 共享内存上限等比缩放。共享内存不可用时，`auto` 可改用 `direct`，强制指定 `shm` 则回退到 Chafa。
  - `direct` 会将符合条件的不透明视频帧按终端区域和 8 MiB 像素数据上限等比缩放后，以双线性采样（bilinear）输出内联 RGB24。若遇到缺失图像 ID 回复、带透明通道、非默认伽马、开启色彩增强、处于 tmux/screen 环境或转换失败，则回退到 Chafa 内联输出。由于采样算法不同，RGB24 的像素结果不必与 Chafa 完全一致。
  - `shm` 强制走 Kitty 共享内存路径；初始化失败时同样回退到 Chafa 内联输出。
- `--color-enhance vivid` 默认关闭，在渲染前对像素做轻度色彩分离增强，能以很小的 CPU 开销让偏灰的图片在文本终端里层次更清楚。
- 默认配置文件不存在时会被静默忽略；但通过 `--config` 显式指定的文件若不存在，则会直接报错退出。
- 配置分组的应用顺序为：先加载 `[default]`，再按 `TERM_PROGRAM`、`LC_TERMINAL`、`TERMINAL_NAME`、`TERM` 的顺序取第一个匹配的终端专属分组。
- 如果传入的 `PATH` 是不支持的普通文件，PixelTerm-C 会自动回退到该文件所在的规范父目录并打开文件管理器。
- 目录不会被当作电子书文件打开，一律进入文件管理器。
- 如果终端渲染异常，建议先显式指定 `--protocol` 排查，或查阅 [TROUBLESHOOTING_zh.md](TROUBLESHOOTING_zh.md)。
- 如需长期固定 Kitty 视频传输策略，建议在 `config.ini` 中配置 `kitty_transfer = auto|direct|shm`，`--kitty-transfer` 更适合临时对比测试。
- 视频默认不限帧（`0`）。可在 `config.ini` 的 `[default]` 或 `[WarpTerminal]` 等终端分组中设置 `fps = 24`，`--fps` 优先级最高。1–240 FPS 目标会在跳过多余帧的同时保留首尾帧，不对低帧率视频插帧，也不改变播放速度或 GIF 时序。
- RGB24 路径会先向终端申请一个不可见的 1×1 占位图像以获取终端分配的图像 ID。若终端不支持分配回复、回复无效或等待超时（本地 120 ms，SSH 500 ms），视频会改用 Chafa 输出；暂停播放时保留该预留 ID，停止播放或离开 Kitty 时释放。因此指定 `direct` 并不保证每一帧都走 RGB24 路径。
