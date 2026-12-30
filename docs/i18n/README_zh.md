<div align="center">

<img src="../../assets/logo.png" alt="PixelTerm-C Logo" width="128" height="128" />

# PixelTerm-C

**在终端里浏览图片、播放视频、阅读电子书。**

![Version](https://img.shields.io/badge/Version-v1.9.9-blue)
[![CI](https://github.com/zouyonghe/PixelTerm-C/actions/workflows/static-analysis.yml/badge.svg?branch=main)](https://github.com/zouyonghe/PixelTerm-C/actions/workflows/static-analysis.yml)
[![许可证](https://img.shields.io/badge/License-LGPL--3.0%2B-orange)](../../LICENSE)
[![Discord](https://img.shields.io/badge/Discord-%E5%8A%A0%E5%85%A5%E6%9C%8D%E5%8A%A1%E5%99%A8-5865F2?logo=discord&logoColor=white)](https://discord.gg/KqdXy8MQV)
![QQ](https://img.shields.io/badge/QQ-1259085392-12B7F5?logo=tencentqq&logoColor=white)

[English](../../README.md) · **简体中文** · [日本語](README_ja.md)

[下载](https://github.com/zouyonghe/PixelTerm-C/releases/latest) · [安装指南](../guides/INSTALL_zh.md) · [操作指南](../guides/CONTROLS_zh.md) · [更新日志](../../CHANGELOG.md)

</div>

![PixelTerm-C 在终端中显示以烟花为背景的人像照片](../../screenshots/2.png)

## 主要功能

- **浏览目录。** 用键盘或鼠标在文件管理器、缩略图网格和单图视图之间切换。
- **查看细节。** 在静态图片上滚动滚轮缩放，中键恢复原始大小，双击返回网格预览。
- **播放与阅读。** 可在终端中播放 GIF 动画和视频，使用本机音频或兼容 SSH 客户端的 BEL2 音频，跳转播放进度或翻阅电子书。
- **调整显示效果。** 为不同终端分别设置预加载、抖动、伽马、色彩增强和视频目标帧率。

## 安装

**macOS** `arm64` · **Linux** `amd64` / `arm64`

```bash
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash
```

安装脚本会识别系统和架构，使用 `SHA256SUMS` 校验下载文件，并将最新版安装到 `/usr/local/bin/pixelterm`。

脚本只安装程序本身。请查看[运行库要求和平台说明](../guides/INSTALL_zh.md)。

<details>
<summary>Arch Linux · AUR</summary>

```bash
paru -S pixelterm-c
# 或
yay -S pixelterm-c
```

</details>

<details>
<summary>安装到用户目录</summary>

```bash
mkdir -p "$HOME/.local/bin"
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --bin-dir "$HOME/.local/bin"
```

</details>

## 快速开始

```bash
pixelterm .
pixelterm photo.jpg
pixelterm movie.mp4
pixelterm book.pdf
pixelterm --help
```

按 <kbd>?</kbd> 查看快捷键，按 <kbd>Esc</kbd> 退出，按 <kbd>Ctrl</kbd> + <kbd>C</kbd> 强制退出。

路径以 `-` 开头时，在路径前加上 `--`： `pixelterm -- -photo.jpg`

## 格式与兼容性

| 媒体 | 常见格式 | 说明 |
| --- | --- | --- |
| 图片 | JPEG, PNG, GIF, BMP, WebP, TIFF | 支持 GIF 动画 |
| 视频 | MP4, MKV, AVI, MOV, WebM, MPEG, MPG, M4V | 本机视频音频需要 SDL 3.2+。SSH 音频需要客户端支持 BEL2。 |
| 电子书 | PDF, EPUB, CBZ | 需在构建时启用 MuPDF |

PixelTerm-C 会自动选择图形协议。如需使用文本渲染，可运行 `pixelterm --protocol text photo.jpg`。

## 配置

在仓库根目录执行以下命令，复制[配置示例](../../config.example.ini)，保留已有配置：

```bash
config_dir="${XDG_CONFIG_HOME:-$HOME/.config}/pixelterm"
mkdir -p "$config_dir"
cp -n config.example.ini "$config_dir/config.ini"
```

用 `[default]` 设置通用选项，再按终端名称添加专属配置。可用 `--config` 指定其他文件，命令行选项优先。

## 源码构建

展开对应平台安装依赖。构建时检测到 MuPDF 会自动启用电子书支持。

<details>
<summary>Ubuntu / Debian</summary>

```bash
# 需要 FFmpeg 5.1+（Ubuntu 24.04+ / Debian 12+；Ubuntu 22.04 需使用更新版本的 FFmpeg）
sudo apt-get install libchafa-dev libglib2.0-dev libgdk-pixbuf-2.0-dev libavformat-dev libavcodec-dev libswscale-dev libavutil-dev libswresample-dev pkg-config build-essential
# 可选：本机视频音频
sudo apt-get install libsdl3-dev  # SDL >= 3.2 (Ubuntu 26.04+ / Debian 13+)
# 可选：电子书支持
sudo apt-get install libmupdf-dev
```

</details>

<details>
<summary>Arch Linux</summary>

```bash
sudo pacman -S chafa glib2 gdk-pixbuf2 ffmpeg pkgconf base-devel
# 可选：本机视频音频
sudo pacman -S sdl3
# 可选：电子书支持
sudo pacman -S mupdf
```

</details>

<details>
<summary>macOS · Homebrew</summary>

```bash
brew install chafa glib gdk-pixbuf ffmpeg pkg-config
# 可选：本机视频音频
brew install sdl3
# 可选：电子书支持
brew install mupdf
```

</details>

```bash
git clone https://github.com/zouyonghe/PixelTerm-C.git
cd PixelTerm-C
make
./bin/pixelterm --help
```

运行 `make test` 验证构建。需要全局安装时，运行 `sudo make install`。

## 文档

| 指南 | 内容 |
| --- | --- |
| [安装指南](../guides/INSTALL_zh.md) | 运行库、指定版本和手动校验 |
| [使用指南](../guides/USAGE_zh.md) | 命令行选项与示例 |
| [操作指南](../guides/CONTROLS_zh.md) | 各模式下的键盘与鼠标操作 |
| [终端支持](../guides/TERMINAL_PROTOCOL_SUPPORT_zh.md) | 图形协议与回退机制 |
| [故障排查](../guides/TROUBLESHOOTING_zh.md) | 显示与播放问题 |

[文档索引](../README.md) · [开发指南（英文）](../development/DEVELOPMENT.md)

## 社区与联系

- **Discord**：[加入 Discord 服务器](https://discord.gg/KqdXy8MQV)
- **QQ**：`1259085392`

## 许可证

[LGPL-3.0-or-later](../../LICENSE)
