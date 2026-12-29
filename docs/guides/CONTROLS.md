# 🎮 Controls

*English | [中文](CONTROLS_zh.md) | [日本語](CONTROLS_ja.md)*

### Global Controls

| Key | Function |
|-----|----------|
| ESC | Exit application |
| Ctrl+C | Force exit |
| ? | Show full shortcut help; press any key or mouse button to close it |

### Mouse Controls

Mouse actions work alongside keyboard shortcuts across all modes.

| Control | Function | Applicable Modes | Notes |
|---------|----------|------------------|-------|
| Left Click | Advance to next image | Image View (Single Image Mode) | In Video View, click the progress bar to seek or click elsewhere to toggle play/pause. |
| Right Click | Go to previous image | Image View (Single Image Mode) | Also switches to the previous media item in Video View. |
| Middle Click | Reset zoom to original size | Image View (Single Image Mode) | Resets zoom to 1.0 and pan offsets to 0.0 for still images; ignored for video/animated images. |
| Double Left Click | Switch to Grid Preview | Image View (Single Image Mode) | |
| Mouse Scroll Up/Down | Zoom in/out (cursor over image) | Image View (Single Image Mode) | Seeks backward/forward in Video View; ignored for animated images or outside the media area. |
| Left Click | Select image | Grid Preview | Selects the image under the cursor. |
| Double Left Click | Open selected image in Image View | Grid Preview | Opens the image at the cursor position. |
| Mouse Scroll Up/Down | Page Up/Down | Grid Preview | Scroll through pages of images. |
| Left Click | Select page | Book Preview | Selects the page under the cursor. |
| Double Left Click | Open selected page in Book Reader | Book Preview | Opens the page at the cursor position. |
| Mouse Scroll Up/Down | Page Up/Down | Book Preview | Scroll through pages. |
| Left Click | Next page | Book Reader | Advances by 1 or 2 pages depending on layout. |
| Right Click | Previous page | Book Reader | Goes back by 1 or 2 pages depending on layout. |
| Double Left Click | Switch to Book Preview | Book Reader | |
| Mouse Scroll Up/Down | Previous/Next page | Book Reader | |
| Left Click | Select entry | File Manager Mode | Selects the file or directory under the cursor. |
| Double Left Click | Open selected entry (directory/file) | File Manager Mode | Navigates into a directory or opens a media file. |
| Mouse Scroll Up/Down | Navigate entries up/down | File Manager Mode | Scroll through the list of files and directories. |

### Image View (Single Image Mode)

This is the default mode when viewing a single image.

| Key | Function |
|-----|----------|
| ←/→ | Previous/next image |
| ↑/↓ | Previous/next image |
| h/k | Vim-style navigation (previous image) |
| l/j | Vim-style navigation (next image) |
| Enter | Switch to Grid Preview |
| TAB | Cycle between Image View / Grid Preview / File Manager |
| i | Toggle image information overlay |
| `~` / `` ` `` | Toggle Zen mode (hide/show all UI text) |
| r | Request deletion; press y within 5 seconds to confirm, or Esc to cancel |
| d/D | Toggle dithering on/off |

### Video Playback

These shortcuts apply when the current item in Image View is a video.

| Key / Control | Function |
|---------------|----------|
| Left Click on progress bar | Seek to that position and keep playing or stay paused |
| Left Click elsewhere | Toggle play/pause |
| Right Click | Switch to previous media item |
| Mouse Scroll Up/Down | Seek backward/forward 5 seconds (cursor over video) |
| Space | Toggle play/pause |
| ←/→ | Seek backward/forward 5 seconds |
| Page Up / Page Down | Raise/lower video volume by 5 percentage points (0–100%) |
| M | Mute or restore the previous volume. Adjusting volume also unmutes. |
| ↑/↓ | Switch to previous/next media item |
| F | Toggle FPS overlay |
| + / - | Adjust video scale (`+` to increase, `-` to decrease) |
| p / P | Switch video protocol: `text -> sixel -> iterm2 -> kitty -> text` |

### Grid Preview (Thumbnail Mode)

Displays multiple media thumbnails in a grid.

| Key | Function |
|-----|----------|
| ←/→ | Move selection left/right |
| ↑/↓ | Move selection up/down |
| h/j/k/l | Vim-style navigation (left/down/up/right) |
| PgUp/PgDn | Page up/down through the grid |
| Enter | Open selected item in Image View |
| TAB | Cycle between Image View / Grid Preview / File Manager |
| `~` / `` ` `` | Toggle Zen mode (hide/show all UI text) |
| r | Request deletion; press y within 5 seconds to confirm, or Esc to cancel |
| d/D | Toggle dithering on/off |
| +/= | Zoom in |
| - | Zoom out |

### Book Reader (Reader Mode)

| Key | Function |
|-----|----------|
| ←/→ | Previous/Next page |
| ↑/↓ | Previous/Next page (single page: 1; double page: 2) |
| h/j/k/l | Vim-style navigation (left/down/up/right) |
| PgUp/PgDn | Jump backward/forward 10 page turns (single page: 10; double page: 20) |
| P | Jump to page (type digits, Enter to jump, P/ESC to cancel) |
| T | Toggle table of contents |
| Enter | Switch to Book Preview |
| TAB | Return to File Manager |
| `~` / `` ` `` | Toggle Zen mode (hide/show all UI text) |

Note: Book Reader automatically switches between single-page and double-page layout based on terminal aspect ratio.

### Book Preview (Page Grid)

| Key | Function |
|-----|----------|
| ←/→ | Move selection left/right |
| ↑/↓ | Move selection up/down |
| h/j/k/l | Vim-style navigation (left/down/up/right) |
| PgUp/PgDn | Page up/down through the grid |
| P | Jump to page (type digits, Enter to jump, P/ESC to cancel) |
| T | Toggle table of contents |
| Enter | Open selected page in Book Reader |
| TAB | Switch to Book Reader for the selected page |
| +/= | Zoom in |
| - | Zoom out |

### File Manager Mode

Browse directories and files. Press any English letter key to jump to the next entry starting with that letter.

| Key | Function |
|-----|----------|
| ←/→ | Go to parent directory / Open selected directory or file |
| ↑/↓ | Move selection up/down |
| Enter | Open selected directory or file |
| TAB | Open Grid Preview / Book Preview, or return |
| Backspace | Show/hide hidden files |
| Any Letter (a-z/A-Z) | Jump to next entry starting with that letter |
