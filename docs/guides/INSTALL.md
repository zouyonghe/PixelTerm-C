# Installation guide

**English** · [简体中文](INSTALL_zh.md) · [日本語](INSTALL_ja.md)

[← PixelTerm-C](../../README.md) · [Releases](https://github.com/zouyonghe/PixelTerm-C/releases)

## Before installing

The installer downloads a prebuilt binary. Install compatible shared libraries separately, including Chafa, GLib, GDK Pixbuf, FFmpeg and, for book-enabled builds, MuPDF. If your system has different library paths or versions, follow the source build instructions in the README.

| Platform | Release build | What to check |
| --- | --- | --- |
| macOS · Apple Silicon | Homebrew | Libraries under `/opt/homebrew` |
| macOS · Intel | MacPorts | Libraries under `/opt/local/lib` |
| Linux · amd64 | Arch Linux | Check library versions on other distributions. |
| Linux · arm64 | Arch Linux ARM | The v1.9.0 binary omits MuPDF. Video playback is available. |

### Intel Macs and Homebrew

The Intel release pipeline switched to MacPorts after a Python 3.15 link conflict on the Homebrew runner. It builds Chafa from source under `/opt/local`. Homebrew libraries under `/usr/local` do not satisfy those paths. This change affects prebuilt binaries. You can still try a local Homebrew build if the dependencies are available.

- **v1.8.15** · The Intel binary uses Homebrew under `/usr/local`.
- **v1.8.16 / v1.8.17** · The published Intel assets use `/opt/local/lib`. The original v1.8.17 Intel binary lacks book support. Installing MuPDF alone cannot enable it. Build from source with MuPDF to read PDF, EPUB or CBZ files.
- **v1.9.0+** · The published Intel assets use `/opt/local/lib` and include MuPDF book support.

[Homebrew support tiers](https://docs.brew.sh/Support-Tiers) · [Build log](https://github.com/zouyonghe/PixelTerm-C/actions/runs/50630702888)

## Install with the script

Preview the download and destination first. The installer verifies `SHA256SUMS` entries and uses `sudo` only if the destination requires it.

```bash
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --dry-run
```

Choose one of the following commands.

```bash
# Latest release
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash

# Specific release (example)
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --version v1.9.0

# Custom destination
curl -fsSL https://raw.githubusercontent.com/zouyonghe/PixelTerm-C/main/scripts/install.sh | bash -s -- --bin-dir "$HOME/.local/bin"
```

## Manual download and verification

In an empty directory, choose the asset for your platform and run the block below. Download the binary and checksum file from the same release.

| | amd64 | arm64 |
| --- | --- | --- |
| macOS | `pixelterm-amd64-macos` | `pixelterm-arm64-macos` |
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

## Verify the installation

```bash
pixelterm --version
pixelterm --help
```

On macOS, run `otool -L "$(command -v pixelterm)"` to check the paths required by the binary. If macOS blocks the app, verify its source and checksum before allowing it in System Settings → Privacy & Security. For other issues, see the [troubleshooting guide](TROUBLESHOOTING.md).

## Cross-compilation

Experimental: install the target toolchain and matching target libraries on the build host first.

```bash
make CC=aarch64-linux-gnu-gcc ARCH=aarch64
```
