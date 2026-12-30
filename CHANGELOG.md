# Changelog

- v1.9.9: Add opt-in `--fps` and per-terminal video frame rate targets.
    - **Video Frame Rate Targets**: Video playback remains uncapped by default (`0`). Set `fps = 1..240` in `[default]` or a terminal section such as `[WarpTerminal]` in `config.ini`, or override from the CLI with `--fps N` (`--fps 0` clears any configured limit).
    - **Cadence & Frame Retention**: Skip unneeded frames before scaling and rendering using presentation-timestamp phase accumulation while retaining the first and last frames, preserving 1 ms rounding allowance across fractional-rate sources (59.94 / 29.97 / 23.976 FPS) without upsampling slower sources or changing playback speed or GIF timing.
    - **Docs**: Document `--fps` and per-terminal `fps` tuning across `config.example.ini` and the English, Chinese, and Japanese README, usage, and terminal protocol guides.

- v1.9.8: Seek videos by clicking the progress bar.
    - **Video Timeline Seeking**: Left-click anywhere on the video progress bar (including its brackets) to seek directly to that position while keeping playback playing or paused; clicking elsewhere continues to toggle play/pause.
    - **Endpoint Seek & EOF Handling**: Present the covering final frame before finalizing EOF when seeking to the end, clear EOF when seeking away from the end, and retry endpoint presentation cleanly across timeout, paused refresh, or resume.
    - **Docs**: Add project logo and community links to the README, and update English, Chinese, and Japanese control guides for progress-bar seeking.

- v1.9.7: Fix skipped video frames when the playback queue fills. Earlier frames waiting for space now enter the queue first.

- v1.9.6: Improve video audio, SSH playback, GIFs and progress reporting.
    - **Video audio**: Use SDL3 for local playback, retain BEL2 audio for compatible SSH clients, and support Page Up/Page Down volume and `M` mute controls.
    - **Animated GIFs**: Add indexed FFmpeg decoding with timing, transparency and disposal support, bounded input/frame sizes, and GdkPixbuf fallback.
    - **Video output**: Adapt direct Kitty frame size to SSH throughput, keep the previous frame visible during slow writes, and preserve frame color range in playback and seek previews.
    - **Progress and thumbnails**: Reach the end of the timeline at EOF and preserve full-range color in video thumbnails.

- v1.9.5: Play videos with sound and improve high-resolution playback in Kitty.
    - **Video Audio**: Play sound locally through SDL2 without opening another player. Playback starts at the system's current volume. Use `Page Up` and `Page Down` to adjust playback volume in 5% steps and `M` to toggle mute.
    - **SSH**: Send audio to compatible BEL2 clients. If the client does not advertise support, video plays silently and the remote host's speakers stay unused.
    - **Kitty Graphics**: Reduce black flashes and improve frame rates for large videos by keeping frames within the shared-memory transfer limit.
    - **Pause and Seek**: Preserve playback position across pauses, improve previews when seeking between keyframes, and keep paused videos open when a resize preview times out.

- v1.9.4: Prefer Kitty graphics in automatic mode and reduce memory use when zooming large photos.
    - **Terminal Detection**: Probe graphics support in one batch and prefer Kitty, then iTerm2, Sixel, and text. Terminals such as iTerm2 can now use Kitty even when they advertise Sixel first. Explicit protocol settings still take precedence.
    - **Image Zoom**: Scale oversized photos to fit the existing 4096-pixel zoom limit before caching them, preserving the aspect ratio and reducing memory held during zoom and pan.

- v1.9.3: Fix large photos failing to open in single-image view on high-resolution terminals.
    - **Image Rendering**: Scale oversized still images to fit the existing pixel limit while preserving their aspect ratio. This fixes the misleading `Invalid image format` error for photos that displayed correctly in the preview grid.

- v1.9.2: Broad rendering, video, book, GIF, and directory performance optimizations with lower memory usage.
    - **Video Playback & Seeking**: Scale opaque video frames during FFmpeg conversion, defer compressed `YUV420P` conversion to Kitty render workers to keep decode and scaling overlapped (for SHM, Direct Kitty, VIVID, and gamma), adjust worker-owned video pixels in place, and allocate paused seek-preview RGBA buffers lazily at display size.
    - **Image Rendering & Encoding**: Reuse the single-view still renderer, gamma lookup table, and adjustment buffer; downscale large non-JPEG images before gamma/VIVID adjustments; enable fixed-stride auto-vectorized RGB/RGBA VIVID rows; parallelize large zoomed/panned viewport scaling across two bands on multi-core hosts; and accelerate packed Direct Kitty Base64 encoding via `av_base64_encode`.
    - **Books & GIFs**: Add an LRU frame cache for book preview grids and reader pages with directional background prefetching (forward, backward, and horizontal spread turns, suppressing speculation on jumps), reuse GIF frame output and diff buffers without per-frame terminal re-probes, and share a single bounded read for GIF/WebP decoding and frame counting.
    - **Directory Browsing & Terminal**: Cache file manager listing metadata with lazy image validation, skip known non-media extensions during media scans, probe magic headers directly via `open`/`read`, share scanned file lists by reference, eliminate per-comparison basename allocations in AaBb sorting (with unsigned UTF-8 prefix ordering), and wrap stdio streams before toggling `O_NONBLOCK`.
    - **Benchmarks & CI**: Add a reproducible C/Python benchmark suite, cache-eviction RSS soak benchmark, and automated PR benchmark regression checks on Linux and macOS.

- v1.9.1: Faster opaque VIVID video playback with lower memory usage.
    - **Video Playback**: Scale opaque video frames to fit the render area during FFmpeg RGBA conversion before VIVID color adjustment runs, reusing a decoder-local scaler and checking spare frame capacity across layout changes. Full-resolution conversion is preserved for seek previews, default (`off`) color enhancement, potential transparency, Kitty SHM, small viewports, scaler failures, and rounding that would change terminal canvas dimensions.
    - **Color Changes**: Invalidate queued video frames immediately when toggling color enhancement, matching terminal resize behavior.

- v1.9.0: Asynchronous preview grids, faster rendering and playback, mouse navigation updates, and core architecture refactoring.
    - **Preview & Video Performance**: Render visible image and video grid thumbnails asynchronously in a bounded worker pool, drop stale queued previews on page, zoom, resize, or layout changes, scale video thumbnails directly during FFmpeg RGBA conversion, park idle video decoders, and reuse video frames and output buffers.
    - **Rendering & Event Loop**: Bound JPEG decoding to display size, fuse fixed-point gamma/vivid color passes, specialize RGBA alpha copies, share cached render buffers with O(1) LRU relinking, stream Kitty graphics payloads, reuse terminal metrics and file probes, and wake the idle event loop on events and deadlines instead of polling.
    - **Mouse Controls**: Navigate to the previous image or book page with right click (respecting single- and double-page spreads), reset single-image zoom and pan to original size with middle click, and zoom single images with the scroll wheel.
    - **Architecture & Reliability**: Consolidate rendering settings into `RenderProfile`, separate internal headers from public includes, index file collections with owning pointer arrays, unify preview layout and playback controls, route UI rendering through `TerminalSink` and mode behavior through `AppModeVTable`, propagate input dispatch errors directly to the event loop, use `sigaction` for signals, serialize MuPDF stderr suppression, and tighten compiler/formatting checks.
    - **Packaging & Docs**: Discontinue prebuilt Intel macOS (`amd64`) CI releases (Apple Silicon `arm64` macOS continues to ship with verified MuPDF book support; Linux ARM64 prebuilt binaries continue to omit MuPDF), and refresh localized English, Chinese, and Japanese README, control, usage, protocol, and installation guides.

- v1.8.17: Reduce repeated directory scans and keep the current view intact when navigation fails.
    - **File manager**: Reuse subdirectory media summaries between redraws. Refresh the listing to pick up external changes.
    - **Navigation**: Preserve selection and overlays when switching views fails, and avoid unnecessary image preloads when leaving the preview grid for the file manager.
    - **Memory**: Limit cached rendered image buffers to 64 MiB and 50 entries. Larger images can still be displayed.

- v1.8.16: Safer deletion, fresher image previews, and faster entry into large galleries.
    - **Deletion**: Press `r` to request deletion, `y` within five seconds to confirm, or `Esc` to cancel. PixelTerm checks the selected file's identity and reports deletion failures. Recovery messages replace Unicode bidirectional controls with visible placeholders.
    - **Rendering**: Refresh preloaded images when files change, recover from preload misses, and build large gallery preview lists in linear time.
    - **CLI and packaging**: Parse `--config` abbreviations consistently and include test dependencies in source archives.

- v1.8.15: Fix stale thumbnails in image and book previews when using Warp over SSH.
    - **Preview Grids**: Clear old Kitty thumbnails before redrawing image or book preview layouts so zooming and other layout changes do not leave thumbnails from the previous layout on screen.
    - **Linux ARM64**: PDF, EPUB, and CBZ support remains temporarily unavailable in the prebuilt binary.

- v1.8.14: Restore Linux ARM64 release builds. The Linux ARM64 binary temporarily omits PDF, EPUB, and CBZ support because the distribution's MuPDF package cannot link against the available cmark-gfm version.

- v1.8.13 (unpublished; included in v1.8.14): Video playback controls, safer deletion, and smoother directory navigation.
    - **Video Playback**: Show playback progress while playing or paused. Scroll over the displayed video to seek, and keep playback paused when toggling Zen mode. Reject incompatible decoded frames when generating a paused seek preview.
    - **Input**: Cancel pending deletion before mouse navigation can change the target. Use a monotonic clock for click and scroll timing.
    - **File Manager**: Skip the unused full-directory scan during layout and avoid opening the file manager twice at startup when a directory has no media.

- v1.8.12: More reliable video playback, terminal recovery, and directory browsing.
    - **Video Playback**: Reuse a timer source with deadlines based on frame timestamps. Discard frames from outdated layouts, finish playback after the final frame is submitted, and guard seek and scheduling calculations against extreme timestamps.
    - **Rendering**: Reuse compatible Chafa canvases across frames. Invalidate cached images when terminal dimensions, font geometry, or render settings change. No general frame-rate improvement is claimed.
    - **Terminal Recovery**: Retry cleanup on the original output endpoint after stdout redirection, without sending old graphics chunks to the new stream or blocking new sessions on old endpoint failures.
    - **Directory Browsing**: Preserve the previous listing and selection when a scan fails, and use the same case-aware AaBb ordering in the browser and file manager.

- v1.8.11: Buffered SSH animations and pause-preserving window resizing.
    - **SSH Animations**: Upload eligible native Kitty GIF/WebP loops through inline RGBA chunks and let the terminal own playback timing after buffering, without requiring local shared memory. Scale frames to the display area before checking the per-frame and loop memory budgets.
    - **Responsive Uploads**: Send bounded batches, retain exact partial-write progress under backpressure, and preserve recovery/control ordering. Refresh the outer idle timeout on actual progress and keep Escape cancellation responsive behind queued navigation input. Pause/resume reuses an uploaded loop instead of resending frames. tmux/screen and unsupported terminals retain the existing renderer.
    - **Resize Behavior**: Keep paused GIFs and videos paused across repeated window resizes while allowing previously playing media to continue. Refresh the paused frame without starting a playback timer. Keep preload and displayed playback positions separate so resizing/resuming does not show the last preloaded frame or restart at frame one.
    - **Verification**: Add chunk encoding/padding, slow-output continuation, scaled upload, paused-frame refresh, and repeated-resize regressions. Validate strict builds, complete C/Python tests, sanitizer suites, and cross-platform CI; terminal visual behavior remains environment-dependent.

- v1.8.10: Fix graphics output exiting during temporary SSH backpressure.
    - **SSH Graphics**: Allow two seconds without write progress instead of 100 milliseconds, resetting the idle deadline after each successful write. Fix `Terminal output failed` exits while displaying images in Warp over SSH, while retaining explicit protocol-probe deadlines and bounded failure for permanently blocked output.
    - **Verification**: Add byte-exact direct and stdio output regressions with repeated 250-millisecond stalls. Validate all 15 terminal-output tests on Arch Linux, the full 842 C and 74 Python tests on macOS, and image display in a Warp SSH session.

- v1.8.9: Lower Kitty video traffic and safer terminal/view recovery.
    - **Video Output**: Send eligible opaque Kitty direct video frames as RGB24, reducing pixel payload by 25% compared with RGBA32. Preserve Chafa fallback for transparency, non-default gamma, color enhancement, multiplexers, missing image-ID replies, and conversion failures. Discard already-late frames before pixel conversion and add playback timing diagnostics with a log-summary tool. Throughput improvements depend on output size and terminal bandwidth; no universal FPS increase is claimed.
    - **Terminal Recovery**: Centralize checked output, retained restoration controls, and retry backoff. Bound stalled writes and probe submissions, preserve input/termios restoration, and avoid replaying destructive image deletes after uncertain delivery. Report failed media output instead of counting it as a submitted frame.
    - **View Reliability**: Preserve source books, image lists, directories, navigation, and pending input until destination rendering succeeds. Isolate candidate players and preload work, restore failed overlay and TOC changes, and propagate rendering errors through keyboard/mouse handlers without treating ordinary media errors as terminal failures.
    - **Playback and Cleanup**: Keep paused video frames refreshed after protocol changes, retain native GIF pause intent, and preserve old or partially delivered frame coverage for later clearing. Check stop/cleanup results before protocol or renderer changes and arm deletion only after its confirmation prompt is delivered.
    - **Verification**: Expand real-PTY, full-pipe, partial-write, probe, player-lifecycle, and view-rollback regressions; validate Linux/macOS builds and sanitizer suites. Physical-terminal visual behavior and actual screen FPS remain separate from automated submission and timing checks.

- v1.8.8: Clear stale Kitty images when entering grid preview.
    - **Preview Cleanup**: Explicitly delete old Kitty image placements before clearing the screen and drawing grid thumbnails. Fix the full-size image remaining underneath the preview grid in Warp over SSH, without changing non-Kitty protocols.
    - **Verification**: Add command-order and real-PTY single-image-to-preview regressions, and confirm the fix in a Warp SSH session on Arch Linux.

- v1.8.7: Reliable SSH graphics detection and startup input recovery.
    - **SSH Graphics**: Detect Sixel, iTerm2, and Kitty over direct SSH even when the remote environment only identifies `xterm-256color`. Extend the existing Warp Kitty compatibility fallback to direct SSH and use a non-displaying Kitty graphics query.
    - **Remote Latency**: Allow up to 500 ms per protocol response over direct SSH while retaining the 120 ms local timeout. Fix character-art fallback with measured 147–178 ms Rio and iTerm2 replies; keep explicit protocol overrides and the Sixel-first automatic priority unchanged.
    - **Input Recovery**: Preserve ordinary startup keystrokes, including NUL, instead of flushing them during probing. Handle interrupted reads, exclude replies queued before a query, and prevent prompt fragmented replies from triggering shortcuts. Bound incomplete-reply state so truncated responses do not lock out later keyboard input.
    - **Verification**: Add real-PTY startup, delayed-response, and keyboard-recovery regressions to normal, AddressSanitizer, and coverage test targets. Fix coverage report generation for conditional implementations, update translated protocol guides, and verify the latency fix in Rio and iTerm2 SSH sessions.

- v1.8.6: Reliable release version metadata and stricter packaging checks.
    - **Build Metadata**: Preserve Git version identifiers and fall back to `unknown` when Git metadata is unavailable. Release builds explicitly embed the requested tag and verify the actual version output before publishing.
    - **Release Safety**: Validate release inputs against the supported `vX.Y.Z` format before invoking Make. Reject empty, incorrect, or failed version-command output on Linux and macOS.
    - **Testing**: Add version fallback, override, whitespace, hostile-input, and command-exit regressions. Isolate fixture repositories from inherited Git paths and signing configuration, and skip Git-dependent cases when Git is unavailable.

- v1.8.5: Video pixel-format validation and regression coverage.
    - **Video Safety**: Reject unknown or unsupported decoder pixel formats before creating the scaler, avoiding a libswscale assertion abort for `AV_PIX_FMT_NONE` in playback and thumbnail loading.
    - **Testing**: Add regressions for invalid and unsupported pixel formats, supported software formats, and all existing YUVJ normalization cases.
    - **Maintenance**: Refresh pinned GitHub Actions dependencies and synchronize tracked version references for the release.

- v1.8.2: Build path defaults plus input and diagnostics hardening follow-up.
    - **Build Configuration**: Include local pkg-config search paths by default and refine local path handling so common Homebrew-style dependency layouts resolve without extra setup.
    - **Input Error Handling**: Treat persistent select/read failures and stdin EOF as shutdown conditions, while preserving transient EINTR/EAGAIN/EWOULDBLOCK behavior and capturing errno immediately after system calls.
    - **Config Diagnostics**: Sanitize config paths, groups, enum values, and parser error messages before printing to stderr, and centralize repeated config error formatting.
    - **Testing**: Add regressions for persistent stdin read errors and sanitized config diagnostics, with the full C TAP suite reporting 308/308 tests passing.

- v1.8.1: CLI/startup/input hardening and video resize stability.
    - **CLI and Config UX**: Reject unexpected extra positional arguments, improve invalid boolean and enum diagnostics, and include allowed values in CLI/config-file error messages.
    - **Startup Safety**: Reject unsupported regular files with a clear error instead of silently opening their parent directory, and preserve `stat()` failure details so missing or inaccessible paths report the real system error.
    - **Video Stability**: Keep paused videos paused after scale changes, surface video load failures directly, and resume playback after resize bursts only when the video was playing before resize handling paused it.
    - **File Manager Reliability**: Preserve the current directory state when refresh fails and prefer canonical full-path matching when loading files that share the same basename.
    - **Input Hardening**: Read high-bit input bytes safely and make SGR mouse parsing stricter by rejecting malformed coordinates, missing terminators, and non-SGR mouse-like packets without the `<` prefix.
    - **Installer and Docs Polish**: Improve install-script unknown-argument guidance, document checksum verification and dry-run usage, and refresh quick help/exit hints.
    - **Testing**: Add regressions for the repaired CLI, startup, file-manager, video, resize, installer, fullwidth input, and SGR mouse parser edge cases. The full C TAP suite now reports 303/303 tests passing.

- v1.8.0: Book-reader help overlay release follow-up.
    - **Book Reader Help**: Render book pages in text mode while help or info overlays are visible, preventing kitty/sixel/iTerm2 graphics placements from covering the centered help panel in Kitty, Warp, and other graphics-protocol terminals.
    - **Overlay Consistency**: Align book-reader overlay rendering with the existing single-image/video overlay behavior so help panels remain readable across media modes.
    - **Testing**: Link the real book-page renderer into the focused book test target and add a regression proving book help overlays force text rendering and disable graphics protocols.

- v1.7.30: Kitty video transfer controls, help-overlay polish, and build hardening.
    - **Kitty Video Transfer**: Add `kitty_transfer = auto|direct|shm` and `--kitty-transfer auto|direct|shm` so kitty video playback can use a conservative shared-memory fast path locally while preserving direct inline rendering as the stable fallback.
    - **Terminal Compatibility**: Keep shared-memory transfer disabled by default for SSH, tmux, screen, and Warp-oriented examples; document `direct` as the safer option when a kitty-compatible terminal becomes sluggish.
    - **Help Overlay UX**: Make `?` help dismiss on the next key or mouse input without passing that input through to the active view, and clear help/info overlays on mode transitions so menus no longer leak between image, video, preview, and file-manager views.
    - **Footer Hints**: Make bottom shortcut hints width-aware so narrow terminals keep the most important controls and hide secondary hints in the full help menu.
    - **Input Stability**: Reset mouse click/scroll timing when a mouse event dismisses help, preventing the dismiss gesture from turning the next click into a double-click or suppressing the next scroll.
    - **Build Hardening**: Enable configurable compiler/linker hardening defaults, including stack protector, fortified libc checks, Linux RELRO/NOW, and section garbage collection, while keeping downstream override hooks.
    - **Testing**: Add regressions for kitty shared-memory validation, transfer-mode parsing, help dismissal, footer hint priority/order, input timing reset, and hardening flag behavior. The full C TAP suite now reports 290/290 tests passing.

- v1.7.29: VideoPlayer lifecycle guard follow-up.
    - **Video Lifecycle Safety**: Stop playback immediately when detaching the video renderer, clear any active playback timer, and prevent tick scheduling when playback is inactive, EOF has ended, or no renderer is attached.
    - **Renderer Replacement Clarity**: Keep worker restart behavior for renderer swaps while documenting that a later renderer reattach after detach remains idle until playback is explicitly started again.
    - **Testing**: Add regressions for renderer detach cleanup, no-renderer tick suppression, inactive playback tick suppression, and EOF-ended tick suppression. The full test suite now reports 277/277 C TAP tests passing.

- v1.7.28: VideoPlayer module refactor, race-condition hardening, and preloader thread safety.
    - **VideoPlayer Module Split**: Extract the monolithic `video_player.c` (2606→2097 lines) into three focused internal modules: `video_player_decode` (FFmpeg init, sws context, RGBA buffer, decode teardown), `video_player_layout` (line cache, I/O timing, queue depth, pixel-mode labels), and `video_player_playback` (generation counter, frame delay, EOF flags, clock/PTS helpers, late-frame drop logic). Each module has its own internal header with clear ownership boundaries.
    - **Race-Condition Hardening (PR #22)**: Fix renderer replacement to stop old workers before starting new ones. Harden book table-of-contents and media-buffer concurrent access. Add `state_mutex` protection for `rewind_needs_resync` reads in late-frame drop decisions.
    - **Post-Refactor Fixes**: Resolve circular dependency by moving `get_slow_level`/`calc_late_window_ms` from layout to playback. Fix memory leak: clear line cache before freeing decode resources in `video_player_destroy`. Centralize `typedef RenderedFrame VideoFrame` in `video_player.h` to eliminate 4 local copies. Add `codec_context` NULL check and dimension validation to `video_player_create_sws_context`.
    - **Preloader Thread Safety**: Snapshot all mutable configuration fields under mutex before spawning the worker thread. Extract `preloader_clear_queue_locked` and `preloader_cache_cleanup_locked` to enforce consistent locking. Wrap `preloader_initialize` and `preloader_add_tasks_for_directory` dimension normalization with proper mutex coverage.
    - **Book Safety**: Extract `book_clamped_target_pixels` to cap decoded book page dimensions at 4096px, preventing oversized decode buffers.
    - **Testing**: 273/273 C TAP tests pass (up from 272). New tests for renderer replacement worker lifecycle, preloader cache semantics, and post-EOF seek preview safety. All new modules linked into the main test binary.
    - **Code Review Documentation**: Add `docs/project/CODE_REVIEW_REPORT.md` (145 lines) documenting race-condition findings and remediation.

- v1.7.27: Installer integrity, rendering hardening, and vivid color controls.
    - **Color Controls**: Add an explicit `--color-enhance off|vivid` mode so users can opt into stronger image saturation while keeping default rendering unchanged.
    - **Installer Integrity**: Verify release binaries against published `SHA256SUMS`, support pinned `--version <tag>` installs, and keep `--version latest` on the latest-release download path.
    - **Rendering Safety**: Harden terminal sanitizing, media buffer validation, and book table-of-contents limits so malformed metadata, control bytes, or oversized decoded buffers are rejected more predictably.
    - **File Manager Performance**: Cache directory media summaries during render passes so nested media-folder status is reused instead of recalculated repeatedly.
    - **CI Hardening**: Run the test suite under AddressSanitizer debug builds and isolate debug artifacts from normal build outputs.
    - **Testing**: Add regressions for installer checksum/download failures, vivid color enhancement, terminal sanitizing, media buffer limits, file-manager directory media summaries, and ASan-clean test ownership paths.

- v1.7.26: Overlay panel stability and video help/info fixes.
    - **Overlay Panels**: Route single-image help and info panels through the shared centered panel renderer so overlay layout, truncation, and borders stay consistent.
    - **Resize Stability**: Make terminal resize repainting wait for dimensions to settle, clear stale graphics placements, and avoid partial clears while overlays are visible so image, GIF, and panel layers no longer smear together.
    - **Video Overlays**: Keep `?` help and `i` file info visible in video view by pausing playback and skipping frame scheduling while overlays are open.
    - **Protocol Recovery**: Clear hidden help state when the terminal is too small to draw the panel, allowing image rendering to return to the active graphics protocol instead of staying in text mode.
    - **Panel Hardening**: Prevent narrow help panels from writing outside their borders, tolerate defensive null panel inputs, and use full-terminal sizing for centered info panels.
    - **Testing**: Add regressions for shared panel rendering, resize overlay clears, video help/info overlays, video `i` dispatch, and image navigation clearing overlay state.

- v1.7.25: Help overlay and file-manager navigation polish.
    - **Help Overlay**: Keep `?` help visible above image and preview-grid content by clearing graphics-protocol placements, forcing text rendering while help is open, and bypassing preloaded graphics thumbnails that could cover the panel.
    - **File Manager Controls**: Make English letters consistently jump to matching entries by first letter, while keeping arrow keys as the primary visible navigation controls.
    - **File Manager UI**: Improve list readability with fixed-width rows, full-row selection highlighting, file type labels, and lightweight size/status metadata.
    - **Input Compatibility**: Treat fullwidth Chinese/Japanese `？` as the help shortcut so help works without switching input methods.
    - **Testing**: Add regressions for help overlay text fallback, preview renderer behavior, file-manager letter jumps, parent-directory reselection, full-row highlighting, and fullwidth question-mark input.

- v1.7.24: Video stats toggle row restoration fix.
    - **Video Overlay**: Fix the `f` toggle in single-video view so hiding the refresh-rate overlay actually clears the on-screen stats row instead of leaving stale FPS text behind.
    - **Display Consistency**: Use a shared stats-row constant for both video drawing and overlay teardown, so future layout adjustments cannot desynchronize where stats are rendered versus cleared.
    - **Testing**: Add a focused regression covering repeated `f` toggles during video playback to ensure the stats row is restored correctly after the overlay is turned off.

- v1.7.23: Shared terminal-row helpers and layout contract tests.
    - **UI Plumbing**: Extract shared centered-row helpers for repeated title, filename, and preview-shell text drawing while keeping the current single-view and preview-grid layout unchanged.
    - **Layout Contracts**: Replace a few scattered row-count magic numbers with explicit single-view and preview header/footer layout helpers so future shell cleanup does not silently move the image or preview content areas.
    - **Testing**: Link the real UI render helpers into the focused test targets and add ANSI-layout regressions for single-view, preview-grid, and shared terminal-row drawing.

- v1.7.22: In-layout single-image info panel.
    - **Single Image View**: Replace the old appended file-info dump with a centered in-layout terminal panel that toggles on `i` and disappears on a second `i` press.
    - **Display Stability**: Keep the info panel available even when UI text is hidden, avoid stale graphics-protocol payloads behind the panel, and stop animated GIF refreshes from overwriting the overlay while it is open.
    - **Testing**: Add focused regressions for `i` key dispatch, redraw visibility, graphics/text fallback, preloader-cache bypass, and animated-image overlay behavior.

- v1.7.21: Text block rendering modes and cleaner test runs.
    - **Text Rendering**: Add `--text-symbols auto|half|quarter` and matching config support so text-mode rendering can explicitly use half-block or quarter-block symbol sets instead of the default automatic symbol pool.
    - **Docs**: Update the English, Chinese, and Japanese README, usage, and terminal-protocol guides to document the new text-symbol modes and examples consistently.
    - **Testing**: Replace test-time process environment mutation with shared overrides so `make test` no longer floods output with GLib `unsetenv()` thread-safety debug warnings after threaded cases run.

- v1.7.20: Book Tab cycling alignment.
    - **Books**: Make `Tab` follow the documented three-mode cycle for books: file manager to book preview, book preview to reader, and reader back to file manager.
    - **Controls**: Update the on-screen book preview hint and control guides so `Tab` now clearly advertises opening the selected page for reading instead of returning early.
    - **Testing**: Add focused regressions for book preview `Tab` entry into reader mode, file-manager `Tab` entry into book preview, and file-manager double-click dispatch.

- v1.7.19: Book reader Enter shortcut repair.
    - **Books**: Restore the documented `Enter` shortcut in reader mode so pressing Enter opens book preview instead of doing nothing.
    - **Input Handling**: Keep `Enter` aligned with `Tab` for switching from the reader into page-grid preview, matching the shipped controls and on-screen hints.
    - **Testing**: Add a focused reader `Enter` regression for book input dispatch and include the book key-dispatch module in the main test binary.

- v1.7.18: Warp auto-detection and installer stability follow-up.
    - **Protocol Detection**: In local Warp sessions, trust the `WarpTerminal` family hint and keep `auto` on kitty even when Warp does not return the affirmative kitty probe reply that Ghostty-style terminals emit.
    - **Installer**: Fix the release installer cleanup trap so successful installs no longer finish with an unbound `tmp_dir` shell error after writing the binary.
    - **Testing**: Add regressions for Warp local auto-protocol fallback and the installer cleanup path so both follow-ups stay covered.

- v1.7.17: Ghostty kitty auto-detection follow-up.
    - **Protocol Detection**: Treat Ghostty and libghostty XTVERSION replies as affirmative kitty-compatible signals so `auto` mode selects kitty instead of falling back to text in Ghostty-based terminals such as cmux.
    - **Terminal Compatibility**: Preserve the existing resolver order and conservative SSH behavior while broadening local kitty probe recognition for Ghostty-family replies.
    - **Testing**: Add protocol-resolution regressions for Ghostty/libghostty probe replies and simplify the matcher/test helpers so future terminal token updates stay easier to maintain.

- v1.7.16: Linux preview-buffer fix and release stability follow-up.
    - **Video Stability**: Fix Linux heap corruption in post-EOF seek preview and video first-frame rendering by switching RGBA preview buffers to FFmpeg-managed aligned image allocations.
    - **Preview Rendering**: Match preview-frame cleanup to the FFmpeg allocator so thumbnail and single-view first-frame extraction no longer risk allocator mismatches on Linux.
    - **Testing**: Add a real seek-preview regression that exercises the post-EOF preview path in a subprocess, so the release pipeline catches this crash class before tagging.

- v1.7.15: Static-analysis repair and automated release version sync.
    - **CI Stability**: Fix the seek-test cleanup path that used the wrong FFmpeg teardown API for a manually allocated format context, which caused the Linux `Static Analysis` test job to abort with `free(): invalid next size (fast)`.
    - **Release Automation**: Add a narrow `scripts/sync_version_refs.py` helper and release-workflow docs-sync job so formal `vX.Y.Z` tags can automatically sync tracked version references back to `main`.
    - **Safety Guards**: Limit automated version sync to six approved docs, distinguish safe drift from hard helper failures, refuse non-mainline or older-tag rewrites, and retry safely on push races.
    - **Testing**: Add regression coverage for the FFmpeg seek-context teardown path plus unit tests for version-sync matching, version comparison, and rollback prevention semantics.

- v1.7.14: Stable video EOF playback and explicit replay behavior.
    - **Video Playback**: Let queued tail frames drain to the true final frame before entering terminal EOF, so videos no longer pause, jump backward by a frame or two, and then rush back to the ending.
    - **Replay and Seek**: Make replay from EOF explicit by rewinding only when playback is restarted, and tear down parked workers before post-EOF seek or paused preview rendering reuses FFmpeg state.
    - **Stability**: Reject old-generation rendered frames and stale tail work after EOF invalidation so in-flight decode or render results cannot be reinserted after playback has ended.
    - **Testing**: Add deterministic regressions for worker EOF drain, post-EOF replay, post-EOF seek preview, generation-based tail-frame rejection, and debug filter coverage for the shipped EOF debug events.

- v1.7.13: Short-term quality alignment and stricter verification consistency.
    - **Preview Navigation**: Preserve short last-page row and column position across preview-grid and book-preview page moves, including render-after-scroll and partial final-row cases.
    - **Video Playback**: Restore the paused seek target after seek-preview redraw so repeated left/right seeks continue from the latest requested position instead of drifting back to the preview frame timestamp.
    - **Verification**: Expand isolated regression coverage for preview/book navigation, paused seek behavior, and CLI config-help text, and make warning-clean debug validation match the stricter local baseline.
    - **Docs**: Align protocol, troubleshooting, usage, roadmap, and versioned README guidance with the current resolver, config fallback, and four-binary `make test` baseline.

- v1.7.12: Preview pagination consistency for images and books.
    - **Preview Grid**: Keep the last preview page aligned to page boundaries so short final pages no longer repeat items from the previous page.
    - **Book Preview**: Apply the same non-overlapping last-page behavior to book page thumbnails so paging, scroll-wheel navigation, and selection movement stay consistent with the image preview grid.
    - **Testing**: Add isolated regression coverage for image and book preview pagination, and include the new book-preview target in `make test`.

- v1.7.11: Safer auto protocol detection and SSH fallback behavior.
    - **Protocol Detection**: Route `auto` protocol choice through a dedicated resolver instead of relying on a hardcoded probe chain.
    - **Terminal Probing**: Demote environment matches to weak hints, add a bounded probe transport, and avoid raw-mode screen-state transitions during startup probing.
    - **Remote Sessions**: Make direct SSH sessions conservative by default: without an affirmative hinted signal, `auto` now falls back to text with the structured reason `ssh-no-affirmative-signal`.
    - **Docs**: Update terminal protocol support and troubleshooting guides to explain the new detection flow, SSH behavior, and manual override expectations.

- v1.7.10: Path handling polish and video-player maintainability splits.
    - **CLI and Startup**: Treat paths after `--` as positional input, canonicalize unsupported-file fallback directories, and reject directory paths when opening books.
    - **Navigation Stability**: Tighten file-manager hidden-file toggling and preview-grid zoom refresh so stale selection or scroll state is normalized instead of drifting to the wrong item.
    - **Code Health**: Split video-player clock, seek-preview, and debug/test helpers into focused internal modules and centralize `AppConfig` runtime application instead of copying fields inline in `main`.
    - **Docs**: Refresh usage, troubleshooting, architecture, and refactor notes to match the repaired behavior and new module boundaries.

- v1.7.9: Verification baseline expansion and CI hardening.
    - **Testing**: Add direct automated coverage for terminal protocol helpers, CLI/startup behavior, and book core paths so more shipped flows are exercised without manual setup.
    - **Navigation**: Add isolated file-manager and preview-grid state suites, and fix refresh, selection, scroll, and normalization edge cases those regressions exposed.
    - **Stability**: Extract startup path classification into a testable helper, tighten book/file-manager behavior around missing or invalid inputs, and reduce noisy invalid-book error output during verification.
    - **CI**: Validate MuPDF-backed warning-clean builds plus debug AddressSanitizer builds on Linux, and add pull-request macOS build/test/debug coverage.

- v1.7.8: Repeated video seek stability and input-queue recovery.
    - **Video Playback**: Keep repeated left/right seek actions moving from the latest seek target during playback so long key holds no longer jump back to an earlier position.
    - **Input Handling**: Drain queued repeated seek keys one step at a time and preserve unconsumed input when a later seek fails, so follow-up keyboard and mouse actions stay responsive.
    - **Code Health**: Simplify single-view video seek dispatch by relying on the shared seek guard path and clarify the fallback position assumptions used while playback timing is rebuilding.
    - **Testing**: Add regression coverage for fallback playback position recovery, repeated seek accumulation, seek-failure queue preservation, and related input-dispatch test state resets.

- v1.7.7: Video arrow-key seeking and seek-preview stability.
    - **Video Playback**: Add left/right arrow-key seeking in single-video view so you can jump backward or forward without leaving playback.
    - **Seek Preview**: Refresh the paused frame immediately after a seek and bound preview decoding retries so scrubbing feedback stays visible without runaway work.
    - **Stability**: Tighten seek resume, navigation, and state-sync handling to avoid inconsistent playback state after repeated seek actions.
    - **Testing**: Add focused regression coverage for key dispatch, seek target clamping, paused-preview rendering, retry limits, and error paths in the video seek pipeline.

- v1.7.6: Media switching stability and single-view cleanup.
    - **Media Playback**: Stop inactive GIF and video players when switching between videos, animated images, and static images so single-view playback no longer flickers between media types.
    - **Single Image View**: Clamp missing file-size metadata in the info panel so unreadable files show `0.0 MB` instead of `-0.0 MB`.
    - **Code Health**: Centralize shared single-view async-render helpers and add a smaller render test seam so runtime and regression code stay aligned.
    - **Testing**: Expand media-session and single-view render coverage for null-player cases, invalid media kinds, cross-media switches, and file-size display edge cases.

- v1.7.5: Video playback pipeline and interaction responsiveness.
    - **Video Playback**: Split video playback into a decode stage plus parallel render workers so high-resolution sixel output keeps moving under load.
    - **Responsiveness**: Prioritize pending input before redraw work and limit animation event draining to one main-context iteration at a time so keyboard and mouse actions stay responsive.
    - **Stability**: Refresh worker render layouts when the terminal geometry changes, resync timing after rewind, and harden queue backpressure handling to avoid stalled render workers.
    - **Testing**: Add focused regression coverage for video queue blocking, animation scheduling, and debug logging filters around the new playback pipeline.

- v1.7.4: Release automation and protocol-safe preview rendering.
    - **Releases**: Add automated release-note generation with a GitHub Actions workflow, a dedicated release-notes script, and regression coverage for tag and PR aggregation.
    - **Previews**: Keep image and book preview cells centered correctly for kitty, sixel, and iTerm2 graphics protocols by drawing graphics payloads as single blocks.
    - **Caching**: Preserve rendered dimensions and graphics-mode metadata in the preloader cache so preloaded previews align the same way as freshly rendered ones.
    - **Stability**: Reset cached preview metadata on cache misses and restore terminal attributes after graphics preview output to avoid stale terminal state.

- v1.7.3: Documentation redesign, protocol notes, and refactor hardening.
    - **Docs**: Redesign the English and Chinese README files for end users, add a Japanese README, and move terminal-specific guidance into a dedicated protocol support reference.
    - **Compatibility**: Add `docs/guides/TERMINAL_PROTOCOL_SUPPORT.md` to document current terminal/protocol notes and manual override guidance without maintaining a ranked terminal list.
    - **Testing**: Add focused regression coverage for pending preview clicks, delete dispatch flows, last-image transitions back to file manager, and preloader cached-image ownership.
    - **Refactor Hardening**: Follow up on the input/preview refactor with safer cached-render ownership handling and stale pending-click cleanup across mode changes.
    - **Repo Hygiene**: Ignore local `.worktrees/` directories to keep isolated workspaces out of repository status.

- v1.7.2: Preview grid navigation stability fix.
    - **Preview**: Stabilize grid placement when navigating forward/backward near the end of long lists.
    - **Scrolling**: Clamp preview scroll range to full-page bounds (`rows - visible_rows`) to prevent partial-page jumpiness.

- v1.7.1: Build runner correction and CLI help text refresh.
    - **CI**: Build `amd64` macOS artifacts on Intel runner (`macos-15-intel`) while keeping `arm64` on `macos-latest`.
    - **CLI**: Update help description and `PATH` argument text to explicitly cover image/video/book files and directory browsing.

- v1.7.0: Full modular refactor, mode-transition hardening, and release engineering updates.
    - **Architecture**: Split the former monolithic `app.c` and `input_dispatch.c` into focused modules (`app_core`, file-manager/render split, preview/book-preview split, book TOC/page render split, and mode-routed input handlers).
    - **State Model**: Introduce `app_state.h`, group click tracking under `ClickTracker`, and split app API declarations into module headers while keeping `app.h` as a compatibility umbrella.
    - **Mode Safety**: Centralize mode switching with `app_transition_mode()` tests, add transition-path regression coverage, and normalize mode-guard errors to `ERROR_INVALID_ARGS`.
    - **Performance**: Remove remaining list random-access hotspots from critical paths and use cached pointer/index hints in preview, file manager, and browser navigation.
    - **Quality Gates**: Harden CI/build checks (`cppcheck` gate + `-Werror` test flow) and refresh architecture/refactor documentation in English.

- v1.6.12: Config files and CLI flag alignment.
    - **Config**: Load `$XDG_CONFIG_HOME/pixelterm/config.ini` (or `--config` path) and support terminal-specific override sections keyed by `TERM_PROGRAM`, `LC_TERMINAL`, `TERMINAL_NAME`, or `TERM`, with `[default]` as the baseline.
    - **CLI**: Align boolean flags with config keys (`--preload true|false`, `--alt-screen true|false`) and drop the `--no-*` variants.
    - **Gamma**: Remove kitty-specific default gamma; default is now 1.0 unless configured.
    - **Docs**: Add `config.example.ini` and refresh usage/completion docs to match the new config and flag behavior.
    - **Protocols**: Prefer kitty output on Konsole in auto mode to avoid sixel ghosting artifacts.

- v1.6.11: Tooling, tests, and stability polish.
    - **Stability**: Harden null checks and error handling across input, GIF/video playback, and book rendering paths.
    - **Testing**: Add UTF-8 text utility coverage and include the new tests in the test target.
    - **Tooling**: Add `.clang-format`, a Doxygen configuration, and a CONTRIBUTING guide; expand media/text utility API docs.
    - **CI**: Add a cppcheck static analysis workflow.

- v1.6.10: Internal refactor and modularization.
    - **App State**: Split `PixelTermApp` into `PreviewState`, `FileManagerState`, `BookState`, `InputState`, `AsyncState`.
    - **Input**: Move input handling into `input_dispatch` to slim down `main.c`.
    - **Rendering**: Share preview/book grid cell rendering via `grid_render`.
    - **Performance**: Centralize preloader lifecycle control in `preload_control`.
    - **Maintenance**: Extract media/text utilities into `media_utils` and `text_utils`.

- v1.6.9: Single image footer stability.
    - **Rendering**: Keep filename/footer lines intact during image switches to eliminate bottom UI flicker.
    - **Rendering**: Clear footer/filename rows right before repainting to avoid leftover text artifacts.

- v1.6.8: Mode and CLI refactor cleanup.
    - **App State**: Replace per-mode booleans with `AppMode` helpers for consistent routing.
    - **CLI**: Move argument parsing and protocol resolution into `app_cli` with `AppConfig`.
    - **Rendering**: Deduplicate preview/book grid renderer setup and draw helpers.
    - **Maintenance**: Ignore external tool directories and refresh development docs.

- v1.6.7: Image switching responsiveness and book UI refinements.
    - **Rendering**: Add async image switching with placeholder and clear kitty placements to reduce ghosting.
    - **Books**: Show book titles without file extensions in reader/preview headers.
    - **Books**: TOC column width uses the full outline; add `T` TOC hint in reader/preview.

- v1.6.6: Terminal protocol detection and render stability.
    - **Rendering**: Reduce page-turn flicker with synchronized output and local clear handling.
    - **Protocols**: Centralize terminal protocol hints and extend env-based detection across more terminals.
    - **Protocols**: Prefer kitty on WezTerm in auto mode.

- v1.6.5: Book TOC UI and navigation polish.
    - **Books**: Add Table of Contents panel with file-manager-style layout and mouse support.
    - **Books**: Center selection within the TOC viewport and align page numbers.
    - **Books**: Sync TOC selection to current page and support wrapping navigation.
    - **Stability**: Harden TOC parsing against invalid outline links.

- v1.6.4: Code cleanup and optimization.
    - **Maintenance**: Remove unused `ImageInfo` and `MediaDimensions` structures.
    - **Maintenance**: Remove unused `browser_get_file_info()` function.
    - **Optimization**: Fix static constant arrays in header to avoid duplicate copies in each translation unit.

- v1.6.0: Book reader, preview grid, and input refinements.
    - **Books**: Add PDF/EPUB/CBZ support via MuPDF with book preview grid and reader mode.
    - **Books**: Page jump input (`P`) with inline prompt and fixed-width entry.
    - **Books**: Double-page layout based on terminal aspect ratio.
    - **Input**: Coalesce scroll events and apply a 200ms ignore window to reduce bursty wheel input.
    - **Images**: Mouse-wheel zoom in single image view (cursor over image, videos/animated excluded).
    - **Video**: Restore scaling controls and render flow to avoid artifacts.
    - **Docs**: Split Usage and Controls into dedicated files.

- v1.5.12: Test coverage and cleanup pass.
    - **Tests**: Add coverage for video/media helpers, animated-image detection, and GIF player edge cases.
    - **Tests**: Fix test target linking to include `video_player`.
    - **Maintenance**: Remove unused browser refresh API and `show_info` state, plus minor dead code cleanup.
    - **Core**: Reduce duplicate main-loop animation draining logic.
    - **Docs**: Normalize GIF player comments to English.

- v1.5.11: Linux-only kitty gamma default.
    - **Gamma**: Apply the kitty default gamma (0.5) only on Linux to avoid over-bright images on other platforms.

- v1.5.10: Video protocol switch cleanup.
    - **Video**: Clear the render area when switching from text to graphics protocols to prevent stale blocks.

- v1.5.9: Kitty protocol robustness and delete prompt polish.
    - **Input**: Ignore kitty APC image responses (`ESC _ ... ESC \`) to prevent stray input and playback stalls in iTerm2.
    - **Video**: Debounce `P` protocol cycling to avoid accidental rapid toggles.
    - **Rendering**: Supplement terminfo fallback when forcing kitty/iterm2/sixel, including on resize.
    - **Gamma**: Default kitty gamma only on actual kitty terminals.
    - **UI**: Center delete confirmation near the image area, clear it without full refresh, and return to file manager after the last deletion.
    - **Docs**: Update README version badge.

- v1.5.8: Gamma correction for terminal rendering.
    - **Rendering**: Add `--gamma` to adjust image brightness across protocols.
    - **Kitty**: Default gamma to 0.5 when kitty protocol is used (1.0 elsewhere).
    - **Build**: Link `libm` to support gamma correction.

- v1.5.7: Video protocol toggle and stats layout.
    - **Video**: Add `P` key to cycle rendering protocol during video playback.
    - **Video**: Show protocol on the left and FPS on the right in the stats overlay (values only).

- v1.5.6: Video playback responsiveness and controls.
    - **Video**: Reduce terminal IO with line-diff rendering and more aggressive late-frame dropping to keep pace.
    - **Video**: Add FPS overlay toggle (F) with on-screen display in video view.
    - **Video**: Add +/- scaling controls with vertical centering and guard against overscaling.
    - **Playback**: Restart video on scale changes to avoid visual artifacts.

- v1.5.5: Source archive cleanup.
    - **Release**: Exclude screenshots from GitHub source archives via export-ignore.

- v1.5.4: Code hygiene and input cleanup.
    - **Input**: Remove unused APIs/enums and clarify input documentation.
    - **Core**: Refactor main loop pending-click/animation handling into helpers.
    - **Maintenance**: Drop unused renderer/preloader APIs and normalize comments.

- v1.5.3: Video timing smoothing and resize safety.
    - **Video**: Smooth PTS pacing to reduce jumpy playback while keeping sync.
    - **Resize**: Pause video during terminal resize to avoid layout glitches.
    - **Build**: Track header dependencies to prevent stale object ABI mismatches.

- v1.5.2: Animated image detection for more formats.
    - **Animation**: Detect animated WebP and APNG plus multi-page TIFF for playback.
    - **Formats**: Recognize `.apng` extension and scan PNG/WebP headers for animation chunks.

- v1.5.0: Video playback, previews, and media UI polish.
    - **Video**: Add FFmpeg-backed video playback with smoother frame scheduling and pause/resume controls.
    - **Preview Grid**: Render video first-frame thumbnails instead of placeholder labels.
    - **UI**: Truncate long filenames with middle ellipsis and keep extensions; cap display width for better centering.
    - **Input**: Space/left-click toggle video playback; suppress info overlay on videos.
    - **Build**: Deduplicate pkg-config linker flags to avoid duplicate library warnings.

- v1.4.2: Runtime safety and terminal handling fixes.
    - **GIF**: Guard renderer initialization failures and avoid double-free when an external renderer is injected.
    - **Input**: Only enable/disable mouse tracking on TTY outputs to avoid control code leaks.
    - **Rendering**: Always probe sixel support instead of short-circuiting on `TERM_PROGRAM`.

- v1.4.1: Preview grid double-click hit testing.
    - **Preview Grid**: Ignore double-clicks on empty grid space to avoid unintended mode switches.
    - **Input**: Expose hit flag from preview grid click handling for callers to detect valid clicks.

- v1.4.0: Input refactor and preview paging polish.
    - **Input**: Split per-mode event handling, add input event pushback/peek support, and remove main-loop pending event globals.
    - **Preview Grid**: PageUp/PageDown now keep the selection's row position while paging.
    - **App State**: Replace return_to_mode magic numbers with an enum and centralize render-by-mode routing.
    - **Timing**: Hoist input/paging delays into constants for easier tuning.

- v1.3.16: Reduce Zen toggle flicker in single image view.
    - **Single Image View**: Skip full screen clear when toggling Zen to avoid flashing.

- v1.3.15: Preview selection polish and layout alignment.
    - **Preview Grid**: Update selection highlight by redrawing borders only (no image re-render).
    - **UI**: Align preview and image view header/footer rows.

- v1.3.14: Reduce preview grid flicker on selection change.
    - **Preview Grid**: Redraw only the affected cells and filename when selection changes without scrolling.

- v1.3.13: Fix GIF rendering in Single Image View.
    - **Single Image View**: Prevent GIF frames from overwriting UI text by rendering within the image area.
    - **Rendering**: Stabilize GIF frame placement and fix sixel frame output handling to avoid flicker/ghosting.
    - **UI**: Keep the filename on the second-to-last line and move the index indicator to row 2.

- v1.3.12: Sixel probing and CLI cleanup.
    - **Rendering**: Probe for sixel support when `TERM_PROGRAM` is missing and force sixel output when supported.
    - **CLI**: Remove `--term` option; help output no longer lists control keys.
    - **Completions/Docs**: Remove `--term` from shell completions and READMEs.

- v1.3.11: Adjust terminal override to avoid color regressions.
    - **CLI**: `--term` now overrides `TERM_PROGRAM` instead of `TERM`.
    - **Compatibility**: Default `TERM_PROGRAM=rio` when unset, keeping `TERM` intact for color detection.

- v1.3.10: Terminal override flag and safer defaults.
    - **CLI**: Add `--term TERM` to override terminal detection.
    - **Rendering**: Only default `TERM=rio` when `TERM_PROGRAM` is missing and `TERM` is empty or `xterm-256color`.

- v1.3.9: Codebase cleanup and documentation alignment.
    - **Rendering**: Clamp and normalize work factor using chafa's 0.0–1.0 scale.
    - **Code Cleanup**: Remove unused renderer config fields and unused input/preloader APIs.
    - **Docs**: Refresh architecture, development, status, and roadmap docs to match current behavior.

- v1.3.8: Improve SSH terminal detection defaults.
    - **Rendering**: When `TERM_PROGRAM` is missing and `TERM` is empty or `xterm-256color`, default `TERM` to `rio` to preserve image clarity in SSH sessions.

- v1.3.6: Rendering quality controls and sixel tuning.
    - **CLI**: Add `--work-factor N` (1-9, default: 9) to adjust quality vs speed.
    - **Rendering**: Align non-symbols pixel modes with TrueColor defaults, apply sixel noise dither, and set grain size to 1x1 for smoother color transitions.
    - **Docs/Completions**: Document the new flag and update shell completions.

- v1.3.5: Shell completion cleanup.
    - **Completions**: Translate completion descriptions to English.

- v1.3.4: Add shell completions and doc updates.
    - **Completions**: Add Bash/Fish/Zsh completion scripts.
    - **Docs**: Update development status notes and TAB cycling hints.
    - **Repo**: Ignore `.iflow` artifacts.

- v1.3.3: Rendering efficiency and README refresh.
    - **Rendering**: Avoid redundant redraws in preview and file manager.
    - **Docs**: Refresh README screenshots, usage notes, and add changelog link.

- v1.3.2: UI hints and clear workaround tweaks.
    - **UI**: Improve clear workaround behavior and single-view TAB hinting.

- v1.3.1: Fix preview selection on double-click; improve install portability.
    - **Preview Grid**: Double-click switching between Single Image View and Grid Preview now preserves the selected image and avoids unintended yellow (virtual) selection state.
    - **Build/Install**: Make `make install` portable across GNU/BSD `install` by removing GNU-only `-D` usage and supporting `PREFIX`/`DESTDIR`.

- v1.3.0: UI/UX improvements, Zen mode, and compatibility options.
    - **Zen Mode**: Add `~` / `` ` `` to hide/show all on-screen text in Image View and Grid Preview.
    - **Single Image View**: Add file-manager-style hints, show the current image index within the folder, and improve header layout.
    - **Grid Preview**: Add `r` to delete the selected image and reflow the grid; refine overlay layout and keep hints colorized and centered.
    - **File Manager**: Improve layout symmetry and default selection behavior when entering directories.
    - **Input**: Debounce mouse wheel paging to reduce accidental multi-page jumps.
    - **CLI**: Add `--no-alt-screen` and `--clear-workaround` for improved terminal compatibility.

- v1.2.8: File manager mouse interaction and navigation improvements.
    - **Mouse Handling**: Refactored file manager mouse handling with dedicated hit-test function for accurate position-to-entry mapping. Implemented deferred single-click handling (400ms delay) to distinguish between single and double-click actions.
    - **Navigation**: Added parent directory (..) entry at the top of file manager list for easier upward navigation. Improved preview mode navigation with proper return_to_mode state tracking for virtual and actual selections.
    - **Rendering**: Fixed screen clearing on zoom changes and terminal resize to eliminate visual artifacts. Added TAB key hint to preview grid help text.
    - **UX**: Double-click now opens entries directly without intermediate selection jumps. Centralized viewport calculation logic for better maintainability and consistent scrolling behavior.

- v1.2.6: Enhanced navigation and visual improvements.
    - **Navigation**: Implement enhanced file manager and preview navigation logic with improved startup behavior (enter file manager by default for directories), yellow border preview mode for non-image selections, blue border preview mode for image selections, and fixed Tab key navigation between modes.
    - **UX**: Add visual enhancement to highlight directories containing images in yellow for better visual distinction, while directories without images remain blue and images stay green.
    - **Performance**: Optimize preview grid rendering by clearing screen only on page changes to remove afterimage without flicker, and fix preview grid scrolling refresh and selection positioning artifacts.
    - **Navigation Logic**: Ensure proper image selection synchronization across modes and add functions for image detection and index mapping with improved return_to_mode logic for different navigation states.

- v1.2.4: Optimize rendering for flicker-free mode transitions and scrolling.
    - **Rendering**: Eliminated ghosting in File Manager by clearing lines (`\033[2K`) before printing rows. Removed full screen clears (`\033[2J`) during in-mode navigation to prevent flickering.
    - **Performance**: Prevented redundant display refreshes in Single Image View and Preview Grid when the image selection does not change.
    - **UX**: Added explicit full screen clears on entry to Grid Preview and File Manager modes to ensure a clean visual state when switching modes.

- v1.2.3: Enhanced mouse interaction and navigation polish.
    - **Single Image View**: Double-clicking switches to Grid Preview. Implemented a 400ms delay for the single-click "Next Image" action to prevent conflict, ensuring smooth transition to grid without skipping images.
    - **Preview Grid**: Double-clicking opens the image directly. Implemented delayed selection logic to prevent the selection from jumping before opening.
    - **File Manager**: Improved list centering to keep the selected item centered even when navigating to the end of the list.

- v1.2.2: Improve File Manager list centering.
    - **UX**: Allow scrolling past the bottom of the list to keep the selected item centered even when it is the last entry, ensuring consistent visual alignment.

- v1.2.1: Add mouse scroll support for Preview Grid.
    - **Preview Grid**: Enable mouse wheel to scroll/page through the image grid.

- v1.2.0: Comprehensive mouse support for enhanced navigation and interaction.
    - **Single Image View**: Left-click to next image, scroll wheel to navigate images.
    - **Preview Grid**: Left-click to select, double-click to open image.
    - **File Manager**: Left-click to select, double-click to open/enter, scroll wheel to navigate list.
    - **Technical**: Enabled SGR mouse mode (1006) for precise coordinates and scroll support. Implemented double-click detection and scroll event debouncing (100ms) for smoother experience.

- v1.1.17: Optimize navigation performance by avoiding unnecessary redraws. Added index change detection in image navigation functions (app_next_image, app_previous_image, app_goto_image) and in main input handling. The system now only triggers screen refreshes and preloader updates when the image index actually changes, eliminating unnecessary redraws when navigating to the same image (e.g., single-image directories or wrap-around scenarios). This improves responsiveness and reduces CPU usage.

- v1.1.16: Preserve preview grid scroll position. Fixes a bug where the preview grid's scroll position was reset to the top when re-entering preview mode (from single image view via Enter, or from file manager via Tab). The `app->preview_scroll = 0;` line was removed from `app_enter_preview` to ensure scroll context is maintained, improving user experience.

- v1.1.15: Align image preview order with file manager. This update ensures that image files displayed in the preview pane are sorted identically to how they appear in the file manager, using the custom AaBb… ordering. It also includes a critical fix for a segmentation fault that occurred when loading directories, caused by improper memory management during file list processing. Additionally, redundant code for `is_valid_image_file` checks has been removed for improved code clarity and minor performance gains.

- v1.1.14: Implement dithering control. Dithering is now disabled by default. Added `--dither` and `-D` command-line arguments to enable it. Implemented 'D' key binding to toggle dithering on/off in single image and preview grid modes. Fixed a bug where dithering setting was not correctly propagated to the preloader's internal renderer, and ensured cache is cleared upon toggling to force re-render. Resolved instability of dithering toggling in preview grid mode by correctly re-initializing and restarting the preloader with the updated dithering setting when toggled.

- v1.1.13: Enhance TAB key navigation and refine help text. Implemented contextual TAB behavior for file manager entry/exit, allowing return to previous view (single image or preview grid) on TAB from FM, and making TAB invalid if FM was entered directly without a prior view mode. Fixed compilation errors in src/app.c (missing parentheses in printf statements). Refined help text for preview grid mode, changing 'Enter Toggle' to 'Enter Open', replacing 'q Back' with 'ESC Exit', and capitalizing action words for consistency.

- v1.1.12: Fix mosaic artifacts in Konsole and other terminals by disabling dithering in the renderer configuration for image viewing, preview grid, and GIF playback.

- v1.1.11: Fix file manager selection jumping on long press of arrow keys by robustly parsing terminal escape sequences, supporting both `^[[` and `^[O` prefixes, and preventing greedy consumption of next sequence headers.

- v1.1.9: Fix GIF ghosting artifacts during window resize by clearing the screen area after each frame. Resolve Chafa assertion failures by correctly initializing dither_mode and color_extractor in renderer configuration. Fix compilation error in preloader module.

- v1.1.8: Add high-performance animated GIF support with correct frame timing and TrueColor rendering. Significantly improve image quality by enabling advanced Chafa features (work_factor=9, median color extraction, ordered dither, all optimizations) and removing ASCII symbol restrictions to allow full Unicode block character usage. Fix animation glitches when switching modes and ensure correct terminal resizing behavior during playback.

- v1.1.7: Unify all comments to English for better maintainability and consistency, standardize comment format throughout the codebase, improve clarity of comments in file manager scrolling functions, and fix minor comment issues in other functions.

- v1.1.6: Add invalid image file handling and display improvements, implement proper validation using magic numbers, show invalid files with [Invalid] label in file manager, only highlight filename (not [Invalid] label) when invalid files are selected, prevent opening invalid image files, add intelligent mode switching when opening invalid files, implement empty directory detection with centered (No items) message, and update browser scanning to filter out invalid image files.

- v1.1.5: Fix 0KB image file handling by implementing proper validation using magic numbers instead of strict image loading, add white background red text display for selected invalid files, show centered "（No items）" message in empty directories, skip invalid files in preview grid, and implement intelligent mode switching when opening invalid files directly.

- v1.1.4: Refactored code and documentation for improved performance and consistency. Restored ImageRenderer's internal caching due to its crucial role in performance, especially when preloading is disabled or during frequent dimension changes. Re-confirmed and removed various unused code including unnecessary <pthread.h> include, browser file filtering/sorting functions, input_is_key_pressed function, and unused mouse event fields. Synchronized docs/development/ARCHITECTURE.md and include/common.h with current codebase by removing outdated references.

- v1.1.1: Improve file manager scrolling/rendering so the highlighted row stays centered even when the directory has fewer rows than the viewport or when wrapping back to the top.

- v1.1.0: Fix Chinese filename centering in the browser by using UTF-8 display width instead of byte length and improve truncation to respect multibyte characters.

- v1.0.20: Improve file manager scrolling/rendering so the highlighted row stays centered even when the directory has fewer rows than the viewport or when wrapping back to the top.

- v1.0.19: Add support for image files without extensions by implementing magic number detection for JPEG, PNG, GIF, WebP, BMP, and TIFF formats, automatically detecting image files without file extensions by reading file headers while maintaining backward compatibility with extension-based detection.

- v1.0.18: Add wrap-around navigation in file manager (up from top jumps to bottom, down from bottom jumps to top), fix preview zoom jumping issues by using floating-point precision and proper rounding, improve terminal geometry fallback and Konsole handling, clamp terminal cell aspect ratio to sane range, and prefer local chafa at runtime.

- v1.0.16: File manager now sorts entries in AaBb order (uppercase before lowercase within each letter) and skips `$…` system items, matching `ls` ordering while keeping directories grouped ahead of files.

- v1.0.15: Add support for image files without extensions by implementing magic number detection for JPEG, PNG, GIF, WebP, BMP, and TIFF formats, automatically detecting image files without file extensions by reading file headers while maintaining backward compatibility with extension-based detection.

- v1.0.14: File manager header now truncates and centers long/UTF-8 paths correctly, and long file/folder names use smarter centering-friendly truncation.

- v1.0.13: Preview grid UX polish (single render on entry, predictable zoom with min 2 columns, better paging/wrap), preloader now truly pauses/disables without burning CPU and fixes cache ownership, and CLI error messages are clearer for help/version/argument cases.
