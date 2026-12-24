# slim_platform

The platform layer shared by two PC game ports: Port Hydro (Hydro Thunder) and Port Offroad (Offroad Thunder).
It knows nothing of any one game beyond a few macros each port defines.

It provides:

- an OpenGL 3.3 renderer, with SMAA and texture upscaling
- sound through OpenAL Soft or a software mixer
- keyboard, joystick, controller and force-feedback input through SDL2
- play over UDP on a LAN or the internet, with lobbies and UPnP port forwarding
- replay files, settings and an in-game menu

**There is no game here.** The repository holds no game data and no game source, and builds nothing by itself:
each port's CMake project includes `cmake/` and compiles `platform/`. The ports live in their own repositories.

## Requirements

32-bit Windows is the only target so far. The tools expect a virtual environment in `.venv` here, made with
Python 3.13 (PowerShell):

```
py -3.13 -m venv .venv
.venv\Scripts\python -m pip install ziglang==0.17.1 cmake==4.4.4 ninja==1.13.2
.venv\Scripts\python -m pip install reccmp==0.1.7 numpy capstone   # for the analysis tools
```

zig is the C compiler. The other libraries are downloaded when a port is configured, each pinned by hash.

## Using it from a port

Put this folder beside the port's, named `slim_platform`. In the port's `CMakeLists.txt`:

```cmake
set(SLIM_PLATFORM_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../slim_platform" CACHE PATH "the slim_platform checkout")
include("${SLIM_PLATFORM_ROOT}/cmake/deps.cmake")
include("${SLIM_PLATFORM_ROOT}/cmake/scalefx.cmake")
```

Then call `scalefx_add_game` (its arguments are described in `cmake/scalefx.cmake`) and supply a
`scalefx_game.h`. [docs/engine.md](docs/engine.md) describes the layers, that header and each interface.

## Layout

| Folder | What |
|---|---|
| `platform/` | The platform layer |
| `platform/include/` | Its interfaces to the games |
| `cmake/` | Dependencies, the zig toolchain, `scalefx_add_game` |
| `tools/` | The build, packaging, test and crash-address scripts the ports share |
| `docs/` | How the layers fit |

## Licence

MIT: see [LICENSE](LICENSE). Code from others is listed in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

This is an unofficial project, not affiliated with or endorsed by the games' owners. The games' names are
trademarks of their respective owners.
