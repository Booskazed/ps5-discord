# In-game overlay

The app's overlay. It runs inside the PS5 system UI (SceShellUI) and shows call controls,
who is talking, the Go Live status, chat and settings on top of any game. It also carries
the **TV / Controller** call audio while a game is running.

It loads on firmware 13.00 only for now.

## Layout

| Path | What it is |
| --- | --- |
| [`src/app/`](src/app/README.md) | The overlay UI |
| [`src/core/`](src/core/README.md) | Loader, hooks, lifecycle and the TV / Controller audio relay |
| [`vendor/shellui-loader/`](vendor/shellui-loader/SOURCES.md) | The pinned loader and our changes |
| `tests/` | Host tests |
| `tools/` | ELF embedding, checks and UI previews |

## Build

From the repository root:

```sh
make -C overlay PS5_PAYLOAD_SDK="$(pwd)/.deps/ps5-payload-sdk"
make -C overlay test CC=clang CXX=clang++
```

Build the overlay before the app: `cd app && make` packages `overlay-service.elf`,
`overlay-restart.elf` and `overlay.build` into the app's `assets/`, and skips them
silently if they're missing.

## How it runs

- The overlay is on by default; the core loads it and reloads the home screen if needed.
- **L3+R3**, or holding **Options**, opens the panel.
- The core sends call state and chat through small files in `/data/discord-overlay-poc/`.
  If the core stops, the overlay goes idle.
- Logs: `loader.log` and `worker.log` in that folder, rolling over at 1 MiB.

The folder keeps its old `discord-overlay-poc` name so existing installs keep working.

## Development tools

Optional, never packaged. Run from `overlay/`.

- `make preview CXX=clang++`: renders the UI to `build/preview-out/` (needs Python Pillow).
  Look at it before deploying layout changes.
- `make pill-lab`: an on-console editor for the live-status pill.
- `make audioprobe`: plays a test tone and samples the mic from SceShellUI. Needs the
  overlay unloaded.

## License

GPL-3.0-or-later ([LICENSE](LICENSE)); the loader keeps its own [COPYING](vendor/shellui-loader/COPYING).
