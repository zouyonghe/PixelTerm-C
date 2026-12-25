# PixelTerm-C Technical Architecture

## Historical Motivation

### Why C Implementation?

The Python version of PixelTerm suffers from several performance bottlenecks:

1. **Subprocess Overhead**: Each image rendering requires spawning a chafa process
2. **Python Interpretation**: High-level language overhead for tight loops
3. **Memory Copying**: Multiple data transfers between processes
4. **GIL Limitations**: Global Interpreter Lock limits true parallelism

### Expected Benefits

- Lower startup and redraw overhead by avoiding subprocess-based rendering.
- Tighter control over allocations, cache lifetime, and terminal I/O.
- Better use of background preloading without Python interpreter overhead.
- More predictable low-level integration with terminal capability probing.

## Core Data Structures

### Mode Transition Control

- `src/app_mode.c` provides `app_transition_mode(PixelTermApp*, AppMode)` as the unified mode switch entry.
- Current guardrail stage uses a table-driven transition mask (currently all valid transitions allowed) and per-mode enter/exit hooks for side effects (transient input state cleanup and media stop when entering non-single modes).
- Failed book and media opens restore a `ModeSnapshot` (mode, input, overlays) without replaying hooks. Preview and book callers also restore it on file manager entry failure. Direct entry from single view can still show an empty directory on error.
- Core app state/navigation APIs have been split into `src/app_core.c` (`app_load_*`, `app_*image` navigation, current-file accessors, book open/close, and delete flow).
- File manager mode implementation has been split into:
  - `src/app_file_manager.c` for directory refresh/navigation and selection state logic.
  - `src/app_file_manager_render.c` for viewport/hit-test and terminal rendering logic.
- Single-image render/refresh flow has been split into `src/app_single_render.c`.
- Preview grid interaction/state logic has been split into `src/app_preview_grid.c`, with render-only helpers in `src/app_preview_render.c`.
- Shared preview/book-preview grid helpers now live in `src/app_preview_shared.c`.
- Book-preview interaction/render logic now lives in `src/app_preview_book.c`.
- Book TOC interaction/render logic has been split into `src/app_book_toc.c`.
- Book page render logic has been split into `src/app_book_page_render.c`.
- Shared terminal UI helper logic has been centralized in `src/ui_render_utils.c` (sync-update wrappers, centered help rendering, clear-area helpers, and kitty image cleanup), reducing duplicated rendering glue across modes.
- Runtime config application now uses `include/app_config_runtime.h` / `src/app_config_runtime.c`, so `src/main.c` no longer hand-copies `AppConfig` fields into `PixelTermApp` before startup.
- Input dispatch now uses split helpers:
  - `src/input_dispatch_delete.c` for delete prompt layout, prompt rendering, and delete confirmation/delete-refresh flow,
  - `src/input_dispatch_media.c` for media checks (single-mode video/animated detection),
  - `src/input_dispatch_key_modes.c` for preview-mode key flows,
  - `src/input_dispatch_key_book.c` for book/book-preview key flows and book jump state handling,
  - `src/input_dispatch_key_single.c` for single-mode key flows and video key actions,
  - `src/input_dispatch_key_file_manager.c` for file-manager key flows,
  - `src/input_dispatch_mouse_modes.c` for mode mouse handlers and single-image zoom interactions,
  - `src/input_dispatch_pending_clicks.c` for delayed single-click timeout handling across single/book, preview/book-preview, and file-manager modes.
  This keeps `src/input_dispatch_core.c` focused on routing and shared flow control.
- Preview mode now splits state/navigation from render-only helpers:
  - `src/app_preview_grid.c` owns layout, selection movement, page movement, zoom, and preview hit-testing.
  - `src/app_preview_render.c` owns preview grid cell rendering, selection border repaint helpers, selected filename redraw, and preview info/status output.
- Media and directory collections use owning `GPtrArray` instances with direct O(1) index lookups:
  - `PixelTermApp.image_files` (elements freed via `g_free`)
  - `FileManagerState.entries` (elements freed via `file_manager_entry_free`)
  - `FileBrowser.image_files` (elements freed via `g_free`)
  This replaces linked-list cursor hints with constant-time indexing across render, preview, preloader, and input hot paths.
- Video playback internals now use focused internal seams:
  - `src/video_player_queue.c` owns decoded and rendered frame queues, capacity waits, generation checks and frame destruction. The player still schedules ticks, taking the state mutex while the queue mutex is held when advancing a deadline.
  - `src/internal/video_player_clock_internal.h` / `src/video_player_clock.c` for current-position snapshots, fallback PTS tracking, and timing reset/paused-position restoration.
  - `src/internal/video_player_seek_internal.h` / `src/video_player_seek.c` for calculating a seek target from a supplied position, seek-preview decode/render flow, and preview-related test hooks. The player coordinates the seek using one position snapshot for both the target and direction.
  - `src/internal/video_player_debug_internal.h` / `src/video_player_debug.c` for debug-log filtering/output, stream lifecycle, queue-wait test hooks, and seek test hooks.

### Main Application Structure

State and mode definitions are isolated in `include/app_state.h`.
Public app APIs are split into `include/app_core.h`, `include/app_file_manager.h`,
`include/app_preview.h`, `include/app_book_mode.h`, `include/app_render.h`, and
`include/app_runtime.h`; `include/app.h` remains the umbrella compatibility header.

```c
typedef struct {
    // Rendering + terminal integration
    ChafaCanvas *canvas;
    ChafaCanvasConfig *canvas_config;
    ChafaTermInfo *term_info;

    // Media list + navigation
    GPtrArray *image_files;
    gchar *current_directory;
    gint current_index;
    gint total_images;

    // Mode/state buckets (see include/app_state.h for full details)
    FileManagerState file_manager;
    PreviewState preview;
    BookState book;
    InputState input;
    AsyncState async;
} PixelTermApp;
```

`InputState` uses three `ClickTracker` instances (`single_click`, `preview_click`, `file_manager_click`) to keep click timeout handling consistent across modes.

These seams are intentionally incremental: broader `PixelTermApp` state-structure redesign and terminal protocol/probe redesign remain later work after the current maintainability boundaries settle.

### Memory Management Strategy

#### Cache Implementation
- **Directory summaries**: The file manager caches three presence flags per child directory: `has_images`, `has_media` (images or videos), and `has_books`. If opening a directory fails, the next render retries. A successful listing refresh clears cached flags; a failed refresh preserves them.
- **Media changes**: File manager opens retain the old list, selection and preloader until the first render succeeds. Preview filtering removes invalid links only after entry succeeds.
- **Cache ownership**: `src/preloader_cache.c` owns signatures, keys, rendered data and eviction. `src/preloader.c` owns the worker and task queue.
- **Preload cache**: Retains up to 50 entries and 64 MiB of allocated render buffers in LRU order. This excludes metadata, temporary renders and caller copies.
- **Thread Safety**: Mutex protection for shared cache



## Threading Architecture

The detailed VideoPlayer execution-context, field ownership, atomic access, and
lock-order contract is documented in
[`VIDEO_PLAYER_THREADING.md`](VIDEO_PLAYER_THREADING.md).

### Main Thread Responsibilities
- User input handling
- UI updates and display
- File system operations

### Preload Thread Responsibilities
- Background image rendering
- Cache management
- Memory optimization

### Thread Communication
- **Mutex-protected queues** for task handoff
- **Condition variables** for pause/resume and work notification

## Rendering Pipeline

### Image Processing Flow
1. **Load Image**: Read file into memory
2. **Decode**: Convert to raw pixel data
3. **Render**: Apply Chafa transformation
4. **Cache**: Store result for future use
5. **Display**: Output to terminal

### Optimization Techniques
- **Predictive Caching**: Preload adjacent images
- **Selective Redraws**: Avoid re-rendering when selection doesn't change

## Terminal Integration

### Terminal Capability Detection
- Use Chafa's terminal database to select the best canvas and pixel mode.
- Query terminal size (cells and pixels) to derive cell geometry and aspect ratio.

### Adaptive Rendering
- **Fallback Modes**: Graceful degradation for limited terminals
- **Optimal Formats**: Choose best output format per terminal
- **Dynamic Sizing**: Adjust output based on terminal size

## File System Integration

### Supported Formats
- **Images**: JPG/JPEG, PNG/APNG, GIF, WebP, BMP, TIFF/TIF
- **Animated images**: GIF, APNG, animated WebP, and multi-page TIFF candidates
- **Video**: MP4, MKV, AVI, MOV, WebM, MPEG/MPG, and M4V via FFmpeg-backed decoding
- **Books**: PDF, EPUB, and CBZ when MuPDF support is enabled at build time

### Directory Scanning
- **Single-Threaded Scan**: Directory traversal happens on the main thread.
- **Filtering**: Media lists rely on `is_valid_media_file`, with format validation delegated to the underlying image/video/book checks.
- **Sorting**: File manager groups directories before files and sorts entries in AaBb order; image lists reuse the same AaBb ordering for consistency.

## Error Handling Strategy

### Error Categories
1. **System Errors**: File I/O, memory allocation
2. **Format Errors**: Unsupported or corrupted images
3. **Terminal Errors**: Display limitations
4. **User Errors**: Invalid inputs

### Recovery Mechanisms
- **Graceful Degradation**: Fallback to simpler modes
- **Error Reporting**: Clear, actionable error messages
- **State Preservation**: Maintain application stability

## Performance Monitoring

### Metrics Collection
- **Timing**: Frame rendering time, input latency
- **Memory**: Peak usage, allocation patterns
- **Cache**: Hit rates, eviction statistics
- **I/O**: File access times, throughput

### Areas to Watch
- Startup latency for common directory sizes
- Image and video navigation latency after cache warmup
- Memory footprint during preloading and playback
- CPU usage during redraw-heavy and video-heavy workloads

## Defensive Behaviors

### Input and Output Handling
- **Path validation**: Startup validates whether paths exist and are accessible before entering the main loop.
- **Format validation**: Media detection combines extension checks with magic-number validation for supported image formats.
- **Terminal-safe text**: Filenames and titles are sanitized before rendering into terminal UI regions.
- **Config/CLI validation**: Protocol names, booleans, gamma, and work-factor values are range-checked before use.

### Resource Limits
- **Memory**: The renderer/preloader path uses bounded caches and explicit cleanup points.
- **Work queue**: Preloading uses a fixed-size queue and explicit pause/clear/reset flow.
- **Threads**: Background work is limited to the preloader and media worker paths already present in the codebase.

## Cross-Platform Compatibility

### Platform Support
- **Linux**: Primary target for source builds and release binaries.
- **macOS**: Supported source-build and release-binary target, with behavior still dependent on terminal protocol support.
- **Other environments**: The codebase recognizes additional terminal families in protocol hints, but the repository does not currently document or test them as first-class build targets.

### Build System
- **Makefile**: Uses pkg-config for Chafa/GLib/GDK-Pixbuf/GIO/FFmpeg, enables MuPDF support when available, builds `bin/pixelterm`, and installs `$(PREFIX)/bin/pixelterm` via `make install`.
- **Cross-Compile**: `ARCH=aarch64` switches pkg-config paths for ARM64 builds.

## Current Engineering Themes

- Terminal-specific presets and safer default overrides.
- Better profiling around video, protocol switching, and redraw-heavy flows.
- Packaging and distribution polish for the supported release targets.
- Incremental compatibility improvements for remote sessions and edge-case terminals.

## Implementation Notes

### Critical Paths
1. **Image Loading**: Must be fast and memory-efficient
2. **Rendering**: Direct Chafa integration is key
3. **Input Handling**: Low-latency keyboard processing
4. **Cache Management**: Intelligent preloading strategy

### Performance Focus
- Keep startup responsive on typical local media directories.
- Keep cached navigation and mode switching visibly smooth.
- Avoid unnecessary terminal clears and duplicate render work.
- Bound memory growth during preloading, preview grids, and video playback.

### Testing Strategy
- **Unit Tests**: Component isolation
- **Integration Tests**: End-to-end scenarios
- **Performance Tests**: Benchmarking suite
- **Compatibility Tests**: Multiple terminals/platforms

This architecture provides a solid foundation for achieving the performance goals while maintaining code quality and maintainability.
