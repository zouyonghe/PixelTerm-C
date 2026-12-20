# PixelTerm-C

![Version](https://img.shields.io/badge/Version-v1.8.17-blue)
![License](https://img.shields.io/badge/License-LGPL--3.0-orange)

*English | [中文](docs/i18n/README_zh.md) | [日本語](docs/i18n/README_ja.md)*

PixelTerm-C is a terminal-native browser for images, video, and books. It helps you open local media, move through folders, and stay in a keyboard-and-mouse workflow without leaving the terminal.

## Why PixelTerm-C

- Browse images, animated GIFs, videos, and books in one tool.
- Switch between single-view, grid preview, book reader, and file manager modes.
- Use keyboard or mouse navigation across image, video, and book workflows.
- Adjust rendering with preload, dithering, gamma, and config-based terminal overrides.
- Optionally boost muted colors with a lightweight vivid color-enhancement mode.
- Build from source on Linux and macOS, or install a release binary for amd64 and arm64.

## Screenshot

This is a real PixelTerm-C session:

<img src="screenshots/2.png" alt="PixelTerm-C screenshot">

Screenshot from a real PixelTerm-C session.

## Install

macOS and Linux:

```bash
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash
```

The installer auto-detects `macOS/Linux + amd64/arm64`, downloads the latest GitHub Release binary, and installs `pixelterm` to `/usr/local/bin/pixelterm`. It only uses `sudo` when that directory is not writable.
The installer downloads `SHA256SUMS` from the release and verifies the binary before installing it. Use `--dry-run` to inspect the resolved asset and destination without changing your system.

**macOS:** The installer downloads the binary only. Runtime dependencies include Chafa, GLib, GDK Pixbuf, FFmpeg and, for book support, MuPDF. Apple Silicon builds use Homebrew (`/opt/homebrew`). Intel builds use `/opt/local/lib` starting with v1.8.16; earlier Intel builds such as v1.8.15 use Homebrew (`/usr/local`). Build from source if your libraries differ or you need book support on Intel with v1.8.17, whose Intel binary lacks it.

Need a custom install directory instead of `/usr/local/bin`?

```bash
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --bin-dir "$HOME/.local/bin"
```

Need a reproducible install? Pin a release tag:

```bash
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --version v1.8.0
```

If you prefer a package manager or manual install, use one of these paths:

```bash
# Arch Linux (AUR)
paru -S pixelterm-c
# or
yay -S pixelterm-c

# Download this once alongside the platform-specific binary below
wget https://github.com/zouyonghe/PixelTerm-C/releases/latest/download/SHA256SUMS

# Linux amd64
wget https://github.com/zouyonghe/PixelTerm-C/releases/latest/download/pixelterm-amd64-linux
grep ' pixelterm-amd64-linux$' SHA256SUMS | sha256sum -c - && \
  chmod +x pixelterm-amd64-linux && sudo mv pixelterm-amd64-linux /usr/local/bin/pixelterm

# Linux arm64
wget https://github.com/zouyonghe/PixelTerm-C/releases/latest/download/pixelterm-arm64-linux
grep ' pixelterm-arm64-linux$' SHA256SUMS | sha256sum -c - && \
  chmod +x pixelterm-arm64-linux && sudo mv pixelterm-arm64-linux /usr/local/bin/pixelterm

# macOS amd64
wget https://github.com/zouyonghe/PixelTerm-C/releases/latest/download/pixelterm-amd64-macos
grep ' pixelterm-amd64-macos$' SHA256SUMS | shasum -a 256 -c - && \
  chmod +x pixelterm-amd64-macos && sudo mv pixelterm-amd64-macos /usr/local/bin/pixelterm

# macOS arm64 (Apple Silicon)
wget https://github.com/zouyonghe/PixelTerm-C/releases/latest/download/pixelterm-arm64-macos
grep ' pixelterm-arm64-macos$' SHA256SUMS | shasum -a 256 -c - && \
  chmod +x pixelterm-arm64-macos && sudo mv pixelterm-arm64-macos /usr/local/bin/pixelterm
```

If macOS blocks the installed binary, remove quarantine and try again:

```bash
xattr -dr com.apple.quarantine /usr/local/bin/pixelterm
```

## Quick Start

Use `pixelterm` with a file or directory path:

```bash
# Open a single image
pixelterm /path/to/image.jpg

# Play a video (video only; no audio)
pixelterm /path/to/video.mp4

# Read a book
pixelterm /path/to/book.pdf

# Browse a folder
pixelterm /path/to/directory

# Show CLI help
pixelterm --help
```

Press `?` for in-app help, `Esc` to exit, or `Ctrl+C` to force quit.

Notes:

- If the path you want to open starts with `-`, use `--` first so PixelTerm-C treats it as a path: `pixelterm -- --config=gallery.txt`
- If you point PixelTerm-C at an unsupported regular file, it exits with an unsupported file type error.

For more usage examples and options, see [USAGE.md](docs/guides/USAGE.md).

## Formats and Compatibility

- Images: JPG, PNG, GIF, BMP, WebP, TIFF, and other common image formats.
- Video: MP4, MKV, AVI, MOV, WebM, MPEG/MPG, and M4V (video only; no audio).
- Books: PDF, EPUB, and CBZ when built with MuPDF support.
- PixelTerm-C can auto-detect an output protocol, and you can override it with `--protocol` when needed.
- Terminal and protocol notes: [TERMINAL_PROTOCOL_SUPPORT.md](docs/guides/TERMINAL_PROTOCOL_SUPPORT.md).

## Configuration

PixelTerm-C reads `$XDG_CONFIG_HOME/pixelterm/config.ini`, falling back to `$HOME/.config/pixelterm/config.ini` when `XDG_CONFIG_HOME` is unset or empty, and you can pass a custom file with `--config`. Start from [`config.example.ini`](config.example.ini), use `[default]` for shared settings, then add terminal-specific sections that match `TERM_PROGRAM`, `LC_TERMINAL`, `TERMINAL_NAME`, or `TERM`. CLI flags are parsed after config loading, so explicit command-line options override config values.

When you are using text output, `--text-symbols auto|half|quarter` or `text_symbols = auto|half|quarter` lets you keep Chafa's terminal-safe defaults or switch to stronger half-block-heavy / quad-heavy manual symbol sets.

Quick setup:

```bash
mkdir -p ~/.config/pixelterm
cp config.example.ini ~/.config/pixelterm/config.ini
```

## Documentation

- Documentation index: [README.md](docs/README.md)
- Usage and CLI options: [USAGE.md](docs/guides/USAGE.md)
- Keyboard and mouse controls: [CONTROLS.md](docs/guides/CONTROLS.md)
- Troubleshooting: [TROUBLESHOOTING.md](docs/guides/TROUBLESHOOTING.md)
- Release history: [CHANGELOG.md](CHANGELOG.md)
- Terminal and protocol notes: [TERMINAL_PROTOCOL_SUPPORT.md](docs/guides/TERMINAL_PROTOCOL_SUPPORT.md)

## Build from Source

Install the build dependencies first:

```bash
# Ubuntu/Debian
sudo apt-get install libchafa-dev libglib2.0-dev libgdk-pixbuf2.0-dev libavformat-dev libavcodec-dev libswscale-dev libavutil-dev pkg-config build-essential
# Optional: book support
sudo apt-get install libmupdf-dev

# Arch Linux
sudo pacman -S chafa glib2 gdk-pixbuf2 ffmpeg pkgconf base-devel
# Optional: book support
sudo pacman -S mupdf

# macOS (Homebrew)
brew install chafa glib gdk-pixbuf ffmpeg pkg-config
# Optional: book support
brew install mupdf
```

Then build:

```bash
git clone https://github.com/zouyonghe/PixelTerm-C.git
cd PixelTerm-C
make

# Binary output
bin/pixelterm

# Optional system install
sudo make install

# Cross-compilation to aarch64
make CC=aarch64-linux-gnu-gcc ARCH=aarch64
```

If MuPDF is available, book support is built in automatically. Cross-compilation is experimental and depends on matching target libraries on the host system.

## Verification Baseline

- `make test` builds and runs `bin/pixelterm-tests`, `bin/pixelterm-file-manager-tests`, `bin/pixelterm-preview-grid-tests`, and `bin/pixelterm-book-preview-tests`, then runs the installer, release-note, and version-sync Python test suites.
- The main test binary directly covers browser, renderer, GIF/text/common utilities, terminal probe/protocol resolver helpers, CLI/startup behavior, book core helpers, and the paused video-seek target-restore path.
- File-manager, preview-grid, and book-preview flows still use dedicated binaries so those mode-specific suites can link only the code they exercise.
- Linux CI validates MuPDF `pkg-config` metadata, then runs warning-clean build/tests, AddressSanitizer tests, separate ThreadSanitizer and UndefinedBehaviorSanitizer jobs, and publishes a gcovr source coverage report.
- Linux release binaries retain the existing native Arch Linux/Arch Linux ARM build environments for compatibility with the current release and AUR packaging flow. Uploaded artifacts are downloaded again into matching Arch environments and smoke-tested with `ldd`, `--version`, and `--help` before a release can be created.
- Pull request macOS CI runs the same `make EXTRA_CFLAGS=-Werror`, `make EXTRA_CFLAGS=-Werror test`, and `make EXTRA_CFLAGS=-Werror debug` path.
- The current shipped baseline includes the layered auto-protocol resolver, non-overlapping preview/book last-page paging, and paused video seek target restoration after seek-preview redraw; broader terminal presets and remote-session heuristics remain roadmap work.

## License

LGPL-3.0-or-later. See [`LICENSE`](LICENSE) for details.

PixelTerm-C uses the same license family as [Chafa](https://github.com/hpjansson/chafa) (LGPLv3+).
