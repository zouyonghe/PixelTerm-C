# 安装指南

[English](INSTALL.md) · **简体中文** · [日本語](INSTALL_ja.md)

[← PixelTerm-C](../i18n/README_zh.md) · [发布版本](https://github.com/zouyonghe/PixelTerm-C/releases)

## 安装前准备

v1.9.6 预编译程序使用 SDL 3.2+ 运行库播放本机视频音频。源码构建只有在提供 SDL 3.2+ 开发文件时才会启用本机音频。

安装脚本只下载预编译程序。本机视频音频需要 SDL 3.2+ 运行库；还需单独安装匹配的 Chafa、GLib、GDK Pixbuf 和 FFmpeg 动态库。支持电子书的版本还需要 MuPDF。如果本机库的路径或版本不匹配，请按 README 中的步骤从源码构建。

| 平台 | 发布包构建环境 | 注意事项 |
| --- | --- | --- |
| macOS · Apple Silicon | Homebrew | 库路径为 `/opt/homebrew` |
| macOS · Intel | 仅支持源码构建 | 自 v1.9.0 起不再提供预编译二进制 |
| Linux · amd64 | Arch Linux | 其他发行版请核对库版本。 |
| Linux · arm64 | Arch Linux ARM | Linux arm64 预编译版未启用 MuPDF，仍支持视频播放。 |

### Intel Mac 说明

自 **v1.9.0** 起，PixelTerm-C 不再通过 CI 发布 Intel（`amd64`）macOS 预编译二进制。Homebrew 已将 Intel macOS 降级为 Tier 3 且不再为核心依赖提供预编译 bottle，MacPorts 的 Intel 预编译归档也经常滞后于端口更新。Intel Mac 用户请在本地准备好依赖后从源码构建。

历史预编译版本说明：

- **v1.8.15** · Intel 版使用 `/usr/local` 下的 Homebrew 库。
- **v1.8.16 / v1.8.17** · 已发布的 Intel 版使用 `/opt/local/lib` 下的 MacPorts 库。v1.8.17 最初发布的 Intel 版未编入阅读功能，单独安装 MuPDF 无法启用。要阅读 PDF、EPUB 或 CBZ，请安装 MuPDF 并从源码构建。

[Homebrew 支持政策](https://docs.brew.sh/Support-Tiers)

## 使用脚本安装

先预览下载地址和安装位置。脚本会根据 `SHA256SUMS` 校验文件，仅在目标目录需要提权时使用 `sudo`。

```bash
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --dry-run
```

按需选择以下一条命令。

```bash
# 最新版
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash

# 指定版本（示例）
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --version v1.9.6

# 自定义目录
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --bin-dir "$HOME/.local/bin"
```

## 手动下载与校验

在空目录中，将 `asset` 改为对应平台的文件名，再运行下方命令。二进制文件和校验文件必须来自同一版本。

| | amd64 | arm64 |
| --- | --- | --- |
| macOS | —（请从源码构建） | `pixelterm-arm64-macos` |
| Linux | `pixelterm-amd64-linux` | `pixelterm-arm64-linux` |

```bash
(
  set -eu
  asset=pixelterm-amd64-linux
  url=https://github.com/zouyonghe/PixelTerm-C/releases/latest/download
  curl -fLO "$url/SHA256SUMS"
  curl -fLO "$url/$asset"
  grep "  $asset$" SHA256SUMS > selected.sha256
  case "$asset" in
    *-macos) shasum -a 256 -c selected.sha256 ;;
    *-linux) sha256sum -c selected.sha256 ;;
    *) exit 1 ;;
  esac
  sudo install -m 755 "$asset" /usr/local/bin/pixelterm
)
```

## 验证安装

```bash
pixelterm --version
pixelterm --help
```

在 macOS 上，运行 `otool -L "$(command -v pixelterm)"` 查看程序需要的动态库路径。如系统阻止运行，请先核对来源和校验和，再到“系统设置 → 隐私与安全性”中允许打开。其他问题见[故障排查](TROUBLESHOOTING_zh.md)。

## 交叉编译

此功能为实验性功能。请先在构建机上准备目标平台的工具链和对应依赖库。

```bash
make CC=aarch64-linux-gnu-gcc ARCH=aarch64
```
