<div align="center">

<img src="assets/logo.png" alt="PixelTerm-C Logo" width="128" height="128" />

# PixelTerm-C

**Browse images, play videos and read books in your terminal.**

![Version](https://img.shields.io/badge/Version-v1.9.9-blue)
[![CI](https://github.com/zouyonghe/PixelTerm-C/actions/workflows/static-analysis.yml/badge.svg?branch=main)](https://github.com/zouyonghe/PixelTerm-C/actions/workflows/static-analysis.yml)
[![License](https://img.shields.io/badge/License-LGPL--3.0%2B-orange)](LICENSE)
[![Discord](https://img.shields.io/badge/Discord-Join-5865F2?logo=discord&logoColor=white)](https://discord.gg/KqdXy8MQV)
![QQ](https://img.shields.io/badge/QQ-1259085392-12B7F5?logo=tencentqq&logoColor=white)

**English** · [简体中文](docs/i18n/README_zh.md) · [日本語](docs/i18n/README_ja.md)

[Releases](https://github.com/zouyonghe/PixelTerm-C/releases/latest) · [Installation guide](docs/guides/INSTALL.md) · [Controls](docs/guides/CONTROLS.md) · [Changelog](CHANGELOG.md)

</div>

![PixelTerm-C showing a portrait against fireworks in a terminal](screenshots/2.png)

## Features

- **Browse folders.** Switch between the file manager, thumbnail grid and single-image view with the keyboard or mouse.
- **Inspect images.** Scroll over a still image to zoom, middle-click to reset, or double-click to return to the grid.
- **Play and read.** Play animated GIFs, watch videos with local or compatible SSH audio, seek through playback, and turn pages in a book without leaving the terminal.
- **Tune rendering.** Set preloading, dithering, gamma, color enhancement and video target FPS per terminal.

## Installation

**macOS** `arm64` · **Linux** `amd64` / `arm64`

```bash
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash
```

The installer detects your platform, verifies the download against `SHA256SUMS` and installs the latest release to `/usr/local/bin/pixelterm`.

The installer only installs the binary. Check the [runtime dependencies and platform notes](docs/guides/INSTALL.md) before installing.

<details>
<summary>Arch Linux · AUR</summary>

```bash
paru -S pixelterm-c
# or
yay -S pixelterm-c
```

</details>

<details>
<summary>Install without sudo</summary>

```bash
mkdir -p "$HOME/.local/bin"
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --bin-dir "$HOME/.local/bin"
```

</details>

## Quick start

```bash
pixelterm .
pixelterm photo.jpg
pixelterm movie.mp4
pixelterm book.pdf
pixelterm --help
```

Press <kbd>?</kbd> for shortcuts, <kbd>Esc</kbd> to exit or <kbd>Ctrl</kbd> + <kbd>C</kbd> to force quit.

For paths starting with `-`, use `--` before the path: `pixelterm -- -photo.jpg`

## Formats and compatibility

| Media | Common formats | Notes |
| --- | --- | --- |
| Images | JPEG, PNG, GIF, BMP, WebP, TIFF | Includes animated GIFs |
| Video | MP4, MKV, AVI, MOV, WebM, MPEG, MPG, M4V | Local playback needs SDL 3.2+ for audio. Compatible SSH clients can use BEL2. |
| Books | PDF, EPUB, CBZ | Requires a build with MuPDF |

PixelTerm-C selects a graphics protocol automatically. To try text rendering, run `pixelterm --protocol text photo.jpg`.

## Configuration

From the repository root, copy the [example configuration](config.example.ini) without overwriting an existing file:

```bash
config_dir="${XDG_CONFIG_HOME:-$HOME/.config}/pixelterm"
mkdir -p "$config_dir"
cp -n config.example.ini "$config_dir/config.ini"
```

Use `[default]` for shared settings and a named section for each terminal. Pass `--config` to load another file. Explicit CLI options take precedence.

## Build from source

Install the dependencies for your system. The build enables book support when it detects MuPDF.

<details>
<summary>Ubuntu / Debian</summary>

```bash
# Requires FFmpeg 5.1+ (Ubuntu 24.04+ / Debian 12+; Ubuntu 22.04 needs a newer FFmpeg)
sudo apt-get install libchafa-dev libglib2.0-dev libgdk-pixbuf-2.0-dev libavformat-dev libavcodec-dev libswscale-dev libavutil-dev libswresample-dev pkg-config build-essential
# Optional: local video audio
sudo apt-get install libsdl3-dev  # SDL >= 3.2 (Ubuntu 26.04+ / Debian 13+)
# Optional: book support
sudo apt-get install libmupdf-dev
```

</details>

<details>
<summary>Arch Linux</summary>

```bash
sudo pacman -S chafa glib2 gdk-pixbuf2 ffmpeg pkgconf base-devel
# Optional: local video audio
sudo pacman -S sdl3
# Optional: book support
sudo pacman -S mupdf
```

</details>

<details>
<summary>macOS · Homebrew</summary>

```bash
brew install chafa glib gdk-pixbuf ffmpeg pkg-config
# Optional: local video audio
brew install sdl3
# Optional: book support
brew install mupdf
```

</details>

```bash
git clone https://github.com/zouyonghe/PixelTerm-C.git
cd PixelTerm-C
make
./bin/pixelterm --help
```

Run `make test` to check the build. To install system-wide, run `sudo make install`.

## Documentation

| Guide | Topics |
| --- | --- |
| [Installation](docs/guides/INSTALL.md) | Runtime libraries, pinned releases and manual verification |
| [Usage](docs/guides/USAGE.md) | CLI options and examples |
| [Controls](docs/guides/CONTROLS.md) | Keyboard and mouse controls by mode |
| [Terminal support](docs/guides/TERMINAL_PROTOCOL_SUPPORT.md) | Graphics protocols and fallbacks |
| [Troubleshooting](docs/guides/TROUBLESHOOTING.md) | Display and playback problems |

[All documentation](docs/README.md) · [Development](docs/development/DEVELOPMENT.md)

## Community

- **Discord**: [Join our Discord server](https://discord.gg/KqdXy8MQV)
- **QQ**: `1259085392`

## License

[LGPL-3.0-or-later](LICENSE)
