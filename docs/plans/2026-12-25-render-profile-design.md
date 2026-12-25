# RenderProfile Design

## Objective

Replace the four mutually exclusive `force_*` protocol flags with one
`RenderProfile` value object. Preserve current protocol selection behavior while
reducing configuration copying and constructor parameter count across the
renderer, preloader, GIF player, and video player.

## Design

- Add `RenderProtocol` with `AUTO`, `TEXT`, `SIXEL`, `KITTY`, and `ITERM2`.
- Add `RenderProfile` containing protocol plus the existing rendering options
  that travel with the protocol configuration, including `gamma` and `gamma_set`.
- Store one profile in `AppConfig`, `PixelTermApp`, `RendererConfig`, and
  `ImagePreloader`.
- Change internal constructors and initialization functions to accept a
  `const RenderProfile *` or `RenderProfile` according to existing project
  ownership conventions. Test fixtures use explicit `RenderProtocol` values;
  production code has no legacy constructor adapters.
- Centralize protocol-to-renderer behavior in one helper used by renderer
  configuration and the single-image rendering path.
- Keep book/preview special cases explicit by constructing a profile with the
  requested protocol.

## Boundaries

- Update startup, mode dispatch, and terminal output utilities only where they
  read or pass the render profile. Keep the existing GridView, mode dispatch,
  playback, terminal output, and event loop architecture.
- No new dependency.
- Preserve public behavior and existing protocol precedence.

## Testing

- Add or update tests for automatic protocol selection and each forced protocol.
- Build and run the complete test suite with `EXTRA_CFLAGS=-Werror`.
- Run `git diff --check`.

## Success Criteria

1. No `force_text`, `force_sixel`, `force_kitty`, or `force_iterm2` fields or
   constructor parameters remain in the migrated rendering configuration path.
2. Protocol selection has one shared implementation.
3. Existing tests pass without weakening warnings or changing unrelated code.
