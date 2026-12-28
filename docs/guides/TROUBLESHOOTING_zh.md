# 常见问题与排障

*[English](TROUBLESHOOTING.md) | 中文 | [日本語](TROUBLESHOOTING_ja.md)*

## 删除失败或中断后，文件留在暂存目录

如果文件系统既不支持无覆盖重命名，也不支持硬链接，PixelTerm 无法保证自动恢复时不覆盖同名文件。此时会报告删除失败，并显示暂存文件的路径，供手工恢复。

在媒体目录中显示隐藏文件，查找 `.pixelterm-delete-*` 目录。PixelTerm 删除前会先把文件以原名移入该目录，再核对身份。确认执行删除的 PixelTerm 实例已退出后，可将暂存文件移回媒体目录。若原名已被占用，请用其他文件名恢复。重启 PixelTerm 不会改动暂存文件。

## 看不到图片或视频输出

- 先尝试显式指定协议：

```bash
pixelterm --protocol kitty /path/to/media
pixelterm --protocol iterm2 /path/to/media
pixelterm --protocol sixel /path/to/media
pixelterm --protocol text /path/to/media
```

- `auto` 一次发送 Kitty 图形、终端身份和设备属性查询。本地和直连 SSH 均根据共享等待窗口内收到的回复，按 `kitty` → `iterm2` → `sixel` → `text` 选择协议。
- 为兼容 Warp（`TERM_PROGRAM=WarpTerminal`），即使探测未能确认 Kitty 支持，`auto` 也会直接选用 Kitty，不再尝试 iTerm2、Sixel 或文本模式。
- Sixel 检查 DA 能力，Kitty 发送不显示图片的图形查询，iTerm2 依赖完整的 iTerm2 身份响应。SSH 延迟较高或响应被屏蔽时，有限时探测仍可能失败；不包含 tmux/screen 透传封装。
- 如果你已经知道正确协议，或者远程/透传环境让 `auto` 一直停留在文本输出，就用显式 `--protocol` 值或终端专用 `config.ini` 覆盖。
- 如果视频已经打开，可以按 `p` 或 `P` 切换视频输出模式，顺序如下：`text -> sixel -> iterm2 -> kitty -> text`。
- 终端相关说明见 [TERMINAL_PROTOCOL_SUPPORT_zh.md](TERMINAL_PROTOCOL_SUPPORT_zh.md)。

## Warp 或其他终端里显示异常

- 先尝试 `--alt-screen false`。
- 如果还不够，再尝试 `--clear-workaround`。
- 如果某个设置在你的终端里明显更稳定，建议写进 `config.ini` 的终端专用分组。
- `config.example.ini` 里已经给出了 `WezTerm` 和 `WarpTerminal` 的示例。

## macOS 下载的二进制无法启动

macOS 可能会给下载的二进制附加 quarantine 元数据。移除后再试：

```bash
xattr -dr com.apple.quarantine /usr/local/bin/pixelterm
```

## 电子书打不开

- PDF、EPUB、CBZ 只在包含 MuPDF 支持的构建里可用。
- 如果你是从源码构建，请先安装 MuPDF 再执行 `make`。
- 当前构建如果没有电子书支持，图片和视频功能仍然可以正常使用。
- 目录路径不是有效的电子书文件。目录会以文件管理器模式打开，而把目录当成电子书打开会像缺失或无效的电子书路径一样被拒绝。

## 配置文件看起来没有生效

- 默认配置路径：`$XDG_CONFIG_HOME/pixelterm/config.ini`；如果 `XDG_CONFIG_HOME` 未设置或为空，则回退到 `$HOME/.config/pixelterm/config.ini`。
- 自定义配置路径：`pixelterm --config /path/to/config.ini ...`
- 默认配置文件不存在时会被忽略；但显式传入 `--config` 且文件不存在时，会直接报错。
- 配置加载顺序是：
  - `[default]`
  - 按 `TERM_PROGRAM`、`LC_TERMINAL`、`TERMINAL_NAME`、`TERM` 顺序取第一个匹配分组
- CLI 参数会覆盖配置文件里的值，因为命令行参数是在配置加载之后解析的。
- 对于 `--preload`、`--alt-screen` 这类 CLI 布尔参数，可用值包括 `true/false`、`yes/no`、`on/off`、`1/0`。

## 视频播放没有声音

v1.9.6 预编译程序播放本机音频需要 SDL 3.2+ 运行库。源码构建要启用本机音频，则需提供 SDL 3.2+ 开发文件。

从源码构建时，本机播放需要视频带有音轨、编译时检测到 SDL 3.2 及以上版本，并且系统有可用的音频输出设备。如果编译后才安装 SDL3，请依次运行 `make clean` 和 `make`，然后直接运行 `bin/pixelterm`，或执行 `sudo make install` 重新安装后再调用系统中的 `pixelterm`。

`SSH_CONNECTION`、`SSH_CLIENT` 或 `SSH_TTY` 中任一变量非空时，PixelTerm 不会使用服务器音频设备。客户端需响应 [BEL2](https://github.com/visionik/bel2) 探测并支持直接传输 48 kHz 双声道 `s16le`，否则继续静音播放。

进度栏显示 `No BEL2` 表示本次探测已完成，但未检测到兼容的音频输出。探测超时可能只是暂时的，此时支持状态未知，即使显示音量也可能无声。Kitty 图形支持和音频支持相互独立。若本地已安装 `bel2-run`，可用 `bel2-run ssh arch` 连接（将 `arch` 换成你的主机名），并在 tmux/screen 外播放。仅音频就需要约 2 Mbit/s。

通过 SSH 直连 Kitty 播放时，默认会根据写入速度调整传输分辨率，窗口内的显示尺寸不变。链路慢时画面会变模糊。两次申请均未获得有效图像 ID 且没有终端 I/O 错误时，播放会退回字符画。发生终端 I/O 错误时，播放会停止并返回 `ERROR_OUTPUT_IO`。

## 路径行为和预期不一致

- 如果路径不存在或无法访问，PixelTerm-C 会直接报错退出。
- 如果路径本身以 `-` 开头，先用 `--` 停止选项解析，例如：`pixelterm -- --config=gallery.txt`
- 如果传入的是目录，程序会加载该目录，并以文件管理器模式启动。
- 如果启动路径既不是目录，也不是有效的电子书文件或有效的媒体文件，程序会退回到该路径的规范化父目录，并在该目录打开文件管理器模式。
- 如果直接执行 `pixelterm` 不带路径，程序会在当前目录进入文件管理器模式。

## 文件管理器或预览网格的选中状态看起来不对

- 如果在切换隐藏文件或调整预览网格缩放后选中了错误的项目，先退出并在同一目录重新打开 PixelTerm-C，重置当前视图。
- 如果重新打开后仍会复现，反馈时请记录目录路径、当时是否显示隐藏文件，以及最后按下的几个按键。
