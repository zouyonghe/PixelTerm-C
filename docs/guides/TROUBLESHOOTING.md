# Troubleshooting

*English | [中文](TROUBLESHOOTING_zh.md) | [日本語](TROUBLESHOOTING_ja.md)*

## A file was retained after deletion failed or was interrupted

If the filesystem supports neither no-overwrite rename nor hard links, PixelTerm cannot automatically move a staged file back without risking an overwrite. It reports the deletion failure and the retained file's path for manual recovery.

Show hidden files in the media folder and look for `.pixelterm-delete-*` directories. PixelTerm temporarily moves a file there under its original name before verifying and removing it. Once the PixelTerm instance that was deleting the file has exited, move the retained file back to the media folder. If its original name is now taken, restore it under a different name. Restarting PixelTerm leaves retained files untouched.

## No image or video appears

- Try an explicit protocol override:

```bash
pixelterm --protocol kitty /path/to/media
pixelterm --protocol iterm2 /path/to/media
pixelterm --protocol sixel /path/to/media
pixelterm --protocol text /path/to/media
```

- `auto` sends the Kitty graphics, terminal identity and device attributes queries together. Locally and over direct SSH, replies received within the shared timeout are ranked `kitty` → `iterm2` → `sixel` → `text`, regardless of their arrival order.
- For compatibility with Warp (`TERM_PROGRAM=WarpTerminal`), `auto` selects Kitty even if the probe cannot confirm support. It does not fall back to iTerm2, Sixel or text.
- Sixel checks advertised DA capabilities; Kitty sends a non-displaying graphics query; iTerm2 relies on a complete iTerm2 identity reply. High latency or blocked replies can still defeat bounded probing. tmux/screen passthrough wrapping is not supported.
- If you already know the correct protocol, or if a remote/passthrough setup keeps `auto` in text, use an explicit `--protocol` value or a terminal-specific `config.ini` override.
- If a video is already open, press `p` or `P` to switch video output modes in this order: `text -> sixel -> iterm2 -> kitty -> text`.
- See [TERMINAL_PROTOCOL_SUPPORT.md](TERMINAL_PROTOCOL_SUPPORT.md) for terminal-specific notes.

## Output looks wrong in Warp or another terminal

- Try `--alt-screen false` first.
- If that is not enough, try `--clear-workaround`.
- If one setting consistently works better, move it into `config.ini` under a terminal-specific section.
- `config.example.ini` includes examples for `WezTerm` and `WarpTerminal`.

## The downloaded macOS binary will not start

macOS may attach quarantine metadata to downloaded binaries. Remove it and try again:

```bash
xattr -dr com.apple.quarantine /usr/local/bin/pixelterm
```

## Books do not open

- PDF, EPUB, and CBZ support only work in builds that include MuPDF support.
- When building from source, install MuPDF before running `make`.
- If book support is missing in your current build, images and videos can still work normally.
- A directory path is not a valid book file. Directories open in file manager mode, and attempts to open a directory as a book are rejected like a missing or invalid book path.

## A config file seems to be ignored

- Default config path: `$XDG_CONFIG_HOME/pixelterm/config.ini`, or `$HOME/.config/pixelterm/config.ini` when `XDG_CONFIG_HOME` is unset or empty.
- Custom config path: `pixelterm --config /path/to/config.ini ...`
- A missing default config file is ignored, but a missing file passed with `--config` is treated as an error.
- Config loading order is:
  - `[default]`
  - first matching terminal-specific group from `TERM_PROGRAM`, `LC_TERMINAL`, `TERMINAL_NAME`, or `TERM`
- CLI flags override config values because argument parsing happens after config loading.
- For CLI boolean flags such as `--preload` and `--alt-screen`, accepted values include `true/false`, `yes/no`, `on/off`, and `1/0`.

## There is no audio during video playback

The v1.9.6 release binary requires the SDL 3.2+ runtime for local audio. Source builds need SDL 3.2+ development files to enable local audio.

Local playback from source needs an audio track, a build with SDL 3.2+ and a working output device. If you installed SDL3 after building, run `make clean` and `make`, then run `bin/pixelterm` directly or reinstall (`sudo make install`) if you invoke an installed `pixelterm`.

When `SSH_CONNECTION`, `SSH_CLIENT` or `SSH_TTY` has a non-empty value, PixelTerm skips server audio. The client must answer the [BEL2](https://github.com/visionik/bel2) probe and support inline 48 kHz stereo `s16le`. Otherwise playback continues silently.

`No BEL2` means the probe completed without detecting compatible audio. A timeout leaves support unknown: playback can be silent even with the volume displayed. Kitty graphics and audio support are independent. If you have `bel2-run` installed locally, try `bel2-run ssh arch` (replace `arch` with your host) and play outside tmux/screen. Audio alone takes about 2 Mbit/s.

By default, direct Kitty playback over SSH adapts the transmitted resolution to write speed while keeping the display size fixed. Slow connections can look softer. Playback falls back to text if neither of two requests returns a usable image ID and no terminal I/O error occurs. A terminal I/O error stops playback with `ERROR_OUTPUT_IO`.

## The path behavior is not what I expected

- If the path does not exist or is inaccessible, PixelTerm-C exits with an error.
- If the path itself starts with `-`, use `--` to stop option parsing first, for example: `pixelterm -- --config=gallery.txt`
- If you pass a directory, PixelTerm-C loads that directory and starts in file manager mode.
- If the startup path is not a directory, not a valid book file, and not a valid media file, PixelTerm-C falls back to the file's canonical parent directory and opens file manager mode there.
- If you run `pixelterm` with no path, it starts in file manager mode for the current directory.

## File manager or preview grid selection seems off

- If the wrong item stays selected after toggling hidden files or changing preview-grid zoom, quit and reopen PixelTerm-C in the same directory to reset the view.
- If it happens again after reopening, note the directory, whether hidden files were shown, and the last few keys you pressed before reporting it.
