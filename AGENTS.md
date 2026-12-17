# Repository Guidelines

## Project Structure

- `discord_presence.c` implements the DeaDBeeF plugin and Discord presence updates.
- `artwork/` contains album art lookup and URI escaping helpers.
- `discord-rpc/` is the pinned Git submodule used to build Discord Rich Presence.
- `.github/workflows/build.yml` builds Linux, Windows, and macOS artifacts.
- `LICENSES/` and `.reuse/dep5` hold licensing information; preserve SPDX headers when editing source files.

## Build and Development

Install Clang with block support, a C++ toolchain, libdispatch, and Jansson development files. Link BlocksRuntime on platforms where it is not provided by the system. Provide DeaDBeeF headers at `deadbeef/deadbeef.h`, then initialize and build:

```sh
git submodule update --init
make CC=clang
```

`make` builds the RPC library and plugin (`.so`, `.dll`, or `.dylib` for the host platform). This project uses Clang block syntax (`-fblocks`) for dispatch callbacks. Use `make DEBUG=1 CC=clang` for a debug build, `make discord_presence CC=clang` when the RPC library is already built, and `mkdir -p binary && make install PREFIX=./binary` to stage the plugin locally. `make clean` also runs `git clean -df` and `git reset --hard` inside `discord-rpc`; save any submodule changes before using it.

## Code Style

Write GNU99 C with Clang block syntax for dispatch callbacks, use four spaces with no tabs, and follow `.clang-format` (`clang-format -i <file>`). Match existing `snake_case` names for functions and variables, uppercase macros, and right-aligned pointers (`char *value`). Use descriptive names for parameters and locals; do not use `_` as a placeholder identifier. Preserve DeaDBeeF API names such as `DB_*` and `ddb_*`.

## Validation

There is no automated test suite. Build normally and with `DEBUG=1`; for platform-specific changes, check the Linux, Windows, and macOS workflow. When practical, manually verify plugin loading, playback and pause/resume updates, seeking, streams, settings, and artwork display.

## Commits and Pull Requests

Use concise, imperative commit subjects; the history includes scoped forms such as `Makefile: pass CFLAGS to other dirs`. In pull requests, describe user-visible behavior, list builds or manual checks performed, note platform impact, link related issues, and include screenshots for visible settings or presence changes. Ensure CI passes.
