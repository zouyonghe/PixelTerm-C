# RenderProfile Implementation Plan

> **For Claude:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task.

**Goal:** Replace four mutually exclusive renderer protocol flags with one `RenderProfile` value object across application, renderer, preloader, GIF, and video configuration.

**Architecture:** Keep protocol resolution behavior unchanged, but represent the selected protocol with one enum and pass one profile through existing internal construction paths. Centralize conversion from the resolved terminal protocol to `RenderProtocol`; preserve other rendering options in the same profile so callers stop forwarding long boolean parameter lists.

**Tech Stack:** C11, GLib (including its `g_test` framework), Makefile, existing terminal protocol resolver.

---

### Task 1: Add the profile contract

**Files:**
- Create or modify `include/render_profile.h`, the shared configuration header that owns
  `RenderProtocol` and `render_protocol_from_terminal()`.
- Modify `include/app_state.h`, `include/renderer.h`, `include/preloader.h`, `include/gif_player.h`, and `include/video_player.h`.
- Test: existing renderer/config tests; add focused protocol-profile assertions if the current test layout has a suitable config test.

**Steps:**
1. Add `RenderProtocol` values for automatic, text, sixel, kitty, and iTerm2 rendering.
2. Define `RenderProfile` with protocol, text symbol mode, color enhancement, Kitty transfer mode, dithering, work factor, `gamma`, and `gamma_set`. Preserve `gamma_set` so an explicit gamma of 1.0 remains distinguishable from the default.
3. Store CLI and config-file selections directly in `AppConfig.render_profile.protocol`, including `RENDER_PROTOCOL_AUTO`. Probe the terminal only for `AUTO` and store the result in the same field. Remove `AppProtocolMode` and `protocol_mode`.
4. Require a profile in production GIF, video, and preloader constructors. Test fixtures build profiles from explicit `RenderProtocol` values.
5. Run `make test EXTRA_CFLAGS=-Werror` and fix only contract-level compile errors.
6. Commit the contract migration separately.

### Task 2: Centralize protocol resolution

**Files:**
- Declare `render_protocol_from_terminal()` in `include/render_profile.h` and implement it in `src/terminal_protocol_resolver.c`.
- Modify `src/renderer.c`, `src/app_cli.c`, and `src/terminal_protocol_resolver.c`.
- Test: terminal protocol resolver tests and renderer configuration tests.

**Steps:**
1. Add one helper converting the existing resolved terminal protocol to `RenderProfile.protocol`.
2. Replace both renderer protocol-priority decision blocks with the helper/profile field.
3. Preserve automatic detection and explicit text/sixel/kitty/iTerm2 behavior exactly.
4. Add or update tests for automatic selection and each explicit protocol.
5. Run the focused tests and confirm the old four-flag priority logic has no remaining duplicate implementation.
6. Commit the resolution migration separately.

### Task 3: Migrate construction and call sites

**Files:**
- Startup and runtime configuration: `src/main.c`, `src/app.c`, `src/app_config_runtime.c`.
- Rendering: `src/app_book_page_render.c`, `src/app_preview_shared.c`, `src/app_single_render.c`, `src/ui_render_utils.c`.
- Navigation and input: `src/app_file_manager.c`, `src/input_dispatch_core.c`, `src/input_dispatch_key_single.c`.
- Playback and preloading: `src/gif_player.c`, `src/video_player.c`, `src/preload_control.c`, `src/preloader.c`.
- Tests: `tests/render_profile_fixture.h` and the affected suites under `tests/`.

**Steps:**
1. Update renderer, preloader, GIF, and video initialization to copy or reference the profile according to existing ownership rules.
2. Replace call-site lists of four booleans with the profile object.
3. Update special book/preview profiles explicitly where text rendering is forced.
4. Remove obsolete four-flag assignments and parameters from migrated paths.
5. Run `make clean && make -j6 all test EXTRA_CFLAGS=-Werror`.
6. Commit the call-site migration separately.

### Task 4: Audit and finish

**Files:** all files touched by Tasks 1–3; no unrelated files.

**Steps:**
1. Search tracked source and headers for `force_text`, `force_sixel`, `force_kitty`, and `force_iterm2`.
2. Review the diff for accidental behavior changes, duplicated conversion logic, and unnecessary wrappers.
3. Run `make clean && make -j6 all test EXTRA_CFLAGS=-Werror`.
4. Run `git diff --check` and verify the untracked `CODE_REVIEW.md` is not staged.
5. Request code review, then push the branch and open one independent PR against `main`.

## Risks and Mitigations

- **Protocol behavior drift:** preserve existing resolver values and add per-protocol tests before changing call sites.
- **Large mechanical diff:** commit contract, resolution, and call-site migration separately.
- **Profile ownership mistakes:** use value copies for small configuration data and follow existing struct ownership patterns.
- **Hidden test constructor breakage:** let the full `make test` link step identify every call site before final cleanup.

## Completion Criteria

- No migrated configuration path contains the four mutually exclusive protocol flags.
- One `RenderProtocol` conversion path exists.
- All builds and tests pass with `EXTRA_CFLAGS=-Werror`.
- No unrelated architecture refactors are included.
