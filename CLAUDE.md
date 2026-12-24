# slim_platform

The platform the ports share: Port Hydro (`../port_hydro`, Hydro Thunder PC 2000) and Port Offroad (`../port_offroad`, Offroad Thunder, MAT3 PC). Nothing is built here by itself: each port's own CMake project includes `cmake/` and compiles `platform/`. Split out of `../open_scalefx` on 2026-12-22 (the history up to then is in that repository). The plan and its status are in `../open_scalefx/docs/plan.md`; don't bring it back here, it was taken out of this repository on purpose.

## Layout
- The layers and their interfaces: `docs/engine.md`. The internet lobbies' protocol: `docs/net_lobby.md`.
- `platform/`: the game-agnostic layer (OpenGL renderer, audio output, SDL input, UDP link, lobbies, replay files, texture cache). Compiled with the normal C conventions. It calls game code only through functions declared with an explicit convention (`__fastcall` for Hydro).
- `platform/include/`: the interfaces between `platform/` and each game. Every function in them carries its convention. A header that no `platform/*.c` uses belongs in the port's `include/`.
- Code that reads a game's memory doesn't belong here: what Hydro and Offroad share of it is `../open_scalefx`'s `engine/`, which they pass to `scalefx_add_game` as `ENGINE_SOURCES`.
- `cmake/deps.cmake`: third-party libraries, pinned by hash. `cmake/scalefx.cmake`: `scalefx_add_game`. A port sets `SLIM_PLATFORM_ROOT` to this folder and includes both.
- Each port has a `scalefx_game.h`: what `platform/` needs to know of the game, as macros (`docs/engine.md`).

## Tools (`tools/`)
- `buildport.py` (each game port's `tools/build.py`), `abrun.py` (its `tools/abcheck.py`), `distport.py` (its `tools/make_dist.py`: the player's package), `hidden.py [--timeout S] [--log FILE] -- <command>` (runs nobody watches), `crashaddr.py` (run it from the port's folder, or `--build DIR`), `grab2png.py`, `shotdiff.py`, `shotshift.py`, `pe.py`.
- `crashaddr.py` needs reccmp's `cvdump.exe` (`reccmp==0.1.7` in the venv).

## The venv
- `.venv` here is the one the ports build and test with: Python 3.13 with `ziglang==0.17.1`, `cmake==4.4.4`, `ninja==1.13.2`, and `reccmp==0.1.7`, `numpy`, `capstone` for the tools. A venv can't be moved: make it again if this folder is.

## Rules
- A change here reaches every port. Build them all; `tools/abcheck.py` must pass in `../port_hydro` and `../port_offroad` after any refactor (a change meant to alter a game can't, so say which on purpose).
- Don't add `-march`/`-mno-sse2`: clang applies the fastcall default only with SSE2.
- Never copy game data or game source here.
- Commit only when the user asks.
