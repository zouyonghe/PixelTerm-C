# Usage

*English | [中文](USAGE_zh.md) | [日本語](USAGE_ja.md)*

```bash
# View single image (opens image viewer directly)
pixelterm /path/to/image.jpg

# Play a video with audio when available
pixelterm /path/to/video.mp4

# Read a book (PDF/EPUB/CBZ)
pixelterm /path/to/book.pdf

# Browse directory (launches file manager mode)
pixelterm /path/to/directory

# Run in current directory (launches file manager mode)
pixelterm

# Show version
pixelterm --version

# Show help
pixelterm --help

# Control preloading
pixelterm --preload false /path/to/images

# Control alternate screen buffer
pixelterm --alt-screen false /path/to/images
# Note: Mainly for Warp terminal; usually unnecessary.

# Improve UI appearance on some terminals (may reduce performance)
pixelterm --clear-workaround /path/to/images
# Note: Mainly for Warp terminal; usually unnecessary.

# Enable dithering
pixelterm -D /path/to/image.jpg
# Or
pixelterm --dither /path/to/image.jpg

# Adjust rendering work factor (1-9, higher is slower but higher quality)
pixelterm --work-factor 7 /path/to/image.jpg

# Force output protocol (auto, text, sixel, kitty, iterm2)
pixelterm --protocol kitty /path/to/image.jpg

# Select kitty video transfer mode (auto, direct, shm)
pixelterm --protocol kitty --kitty-transfer shm /path/to/video.mp4

# Target 24 FPS without changing playback speed. Use 0 to remove a configured limit.
pixelterm --fps 24 /path/to/video.mp4

# Tune text-mode symbol selection (auto, half, quarter)
pixelterm --protocol text --text-symbols quarter /path/to/image.jpg

# Gamma correction for image rendering
# Note: defaults to 1.0
pixelterm --gamma 0.8 /path/to/image.jpg

# Lightly boost color separation before rendering (off, vivid)
pixelterm --color-enhance vivid /path/to/image.jpg

# Load configuration file (default: $XDG_CONFIG_HOME/pixelterm/config.ini; falls back to $HOME/.config/pixelterm/config.ini when XDG_CONFIG_HOME is unset or empty)
pixelterm --config ~/.config/pixelterm/config.ini /path/to/image.jpg

# Treat a config-like filename, or any path starting with '-', as a path
pixelterm -- --config=gallery.txt

# Config file format: [default] for baseline settings, optional terminal-named
# sections matching TERM_PROGRAM/LC_TERMINAL/TERMINAL_NAME/TERM for overrides.
# See config.example.ini
```

## Notes

- `pixelterm` with no `PATH` starts in file manager mode for the current directory.
- `--` stops option parsing and treats the following argument as a single `PATH`; any extra argument is rejected as an error.
- CLI flags override config file values because config loading happens before argument parsing.
- `--preload` and `--alt-screen` accept `true/false`, `yes/no`, `on/off`, and `1/0`.
- `--text-symbols` only affects text rendering, whether selected explicitly with `--protocol text` or chosen by the automatic fallback.
- `--kitty-transfer` only affects video frames rendered through the kitty protocol. `auto` selects shared memory conservatively. Eligible YUV420P and YUVJ420P frames are scaled before conversion to fit the terminal and the 8 MiB shared memory limit. If shared memory fails, `auto` can use `direct`, while `shm` falls back to Chafa.
  - `direct` sends eligible opaque frames as inline RGB24, scaled proportionally to terminal bounds and an 8 MiB pixel-data budget. Missing image-ID replies, transparency, non-default gamma, color enhancement, tmux/screen, or conversion failure falls back to Chafa inline output. RGB24 uses bilinear scaling, so its output need not be pixel-identical to Chafa.
- `--color-enhance vivid` is a default-off pre-rendering color adjustment. It can make muted images look clearer in terminal text output, at a small CPU cost.
- A missing default config file is ignored, but a missing file passed with `--config` is treated as an error.
- Config groups are applied in this order: `[default]`, then the first matching terminal-specific group from `TERM_PROGRAM`, `LC_TERMINAL`, `TERMINAL_NAME`, or `TERM`.
- If `PATH` is an unsupported regular file, PixelTerm-C falls back to that file's canonical parent directory and opens file manager mode there.
- A directory path is never treated as a valid book file; directories open in file manager mode instead.
- If rendering looks wrong, try an explicit `--protocol` value or see [TROUBLESHOOTING.md](TROUBLESHOOTING.md).
- For repeatable kitty video tuning, prefer `kitty_transfer = auto|direct|shm` in `config.ini`; use `--kitty-transfer` for one-off A/B tests.
- Set `fps = 24` in `[default]` or a terminal section such as `[WarpTerminal]`. `--fps` overrides both. Video playback is uncapped by default (`0`). Targets of 1–240 FPS skip frames while preserving the first and last frames. Slower sources are never upsampled. GIF timing is unchanged.
- The RGB24 path first reserves an invisible 1×1 image using a terminal-assigned ID. If allocation replies are unsupported, invalid, or time out (120 ms locally, 500 ms over SSH), video uses Chafa instead. Pause retains the reservation; stop or leaving Kitty releases it. `direct` therefore does not guarantee that every frame takes the RGB24 optimization.
