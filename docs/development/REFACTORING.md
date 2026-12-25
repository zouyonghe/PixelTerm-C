# Refactoring roadmap after RenderProfile

Baseline: `039dd09` (PR #79). Each numbered change has its own review and rollback boundary. Keep command-line behavior, key bindings and terminal output stable. When a change depends on an earlier PR, use that branch as its review base until the prerequisite lands.

## P1: State and rendering

1. **Remove the renderer file cache.** Production code no longer populates it. Keep synchronization for mutable renderer state and the bounded preloader cache. Render a modified file twice at the same path and verify the second read observes the change.
2. **Index file collections with `GPtrArray`.** Migrate image lists, browser lists and file manager entries. Remove link hints, retain ordering and free each element once. Test first, middle, last and sole-entry deletion, directory changes and selection after sorting. Compare random access on a large list before and after.
3. **Share grid layout calculations.** Put column counts, visible ranges, cell rectangles and coordinate conversion in `PreviewLayout`. Test narrow terminals, partial rows, margins and empty grids for both pages and images.
4. **Share grid interaction.** Use the common layout for scrolling, zoom, selection and hit testing. Keep page and file actions in their respective delegates. Compare keyboard and mouse behavior at viewport boundaries.
5. **Separate internal headers.** Move private headers to `src/internal/` and update build paths. Verify a clean build of every test binary and check that public headers compile without private include paths.
6. **Return dispatch errors directly.** Propagate `ErrorCode` to the dispatch boundary. Test output failures and successful subsequent input so a previous failure cannot leak into the next event.
7. **Dispatch by application mode.** Introduce `AppModeVTable` for the five modes. Test each mode's key, mouse, render and resize paths, including mode transitions.
8. **Clarify overlay priority.** Document which help, delete, jump and contents overlays can coexist. Use a single enum if mutually exclusive; otherwise use an overlay stack. Test Escape, focus restoration and event consumption.
9. **Split single-image frame rendering.** Separate frame selection, rendering and output. Preserve cleanup on decode and write failures. Compare output with and without overlays, zoom and cache hits.
10. **Share playback operations.** Adapt GIF and video to `MediaPlaybackVTable` for common controls. Keep decoder and timing details local. Test pause, resume, seek, end of playback, protocol changes and teardown.

## P2: Output and event loop

11. **Introduce `TerminalSink`.** Implement terminal and in-memory `GString` sinks. Compare exact bytes, including embedded NULs, and test short writes, flush and error propagation.
12. **Route output through the sink.** Migrate direct terminal writes and replace global stdout interception in tests. Remove test-only entry points only where equivalent coverage exists. Verify all test binaries and compare captured terminal sequences.
13. **Drive the loop from events and deadlines.** Use `poll` with the nearest playback or input deadline and wake on resize via a signal-safe pipe. Check idle CPU, input latency, resize bursts, playback timing, blocked output and shutdown before removing periodic sleeps.

## Verification

Run `make clean`, then `make -j6 all test EXTRA_CFLAGS=-Werror`. Check `git diff --check` and the CI changed-line formatting check against the PR base. Record platform-specific skips and measurements in each PR. Run the terminal-facing scenarios on representative text and graphics terminals before release.
