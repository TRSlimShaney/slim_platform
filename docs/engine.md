# The engine: layers and interfaces

Each port (Port Hydro, Port Offroad) builds one executable from its game's decomp and the code the
games share, which is here. This is how the layers fit and what each interface asks of a game. Each game's
own guide is `port_hydro/docs/port.md` and `port_offroad/docs/port_offroad.md`.

## Four kinds of source, two conventions

`cmake/scalefx.cmake` (`scalefx_add_game`) puts a game together from:

| Source | What | Convention |
|---|---|---|
| The decomp's `src/` | The game, compiled with `PORT` defined | The game's own: Hydro `__fastcall` by default (VC6's `/Gr`, `FASTCALL`), Offroad `__cdecl` |
| `port_<game>/glue/` | Stand-ins for the decomp's replaced platform files | The game's |
| `open_scalefx/engine/` | Code Hydro and Offroad share that reads their memory | The game's (compiled into each game) |
| `port_<game>/host/` | The game's own code that talks to SDL and the system: main, the window loop, the command line, its settings | Normal C |
| `platform/` | The game-agnostic layer | Normal C |

Host and platform code call the game only through functions declared with an explicit convention, and
every function in `platform/include/` carries one: those headers are compiled on both sides. clang
applies the fastcall default only with SSE2, so no `-march`/`-mno-sse2`. All game code runs on the main
thread.

The shared flags (`SCALEFX_GAME_FLAGS`) take the games as VC6 built them: MSVC extensions, no strict
aliasing, wrapping signed arithmetic, and mismatched pointer types left as warnings.

## What `platform/` needs to know of a game

`port_<game>/scalefx_game.h`, as macros:

| Macro | What |
|---|---|
| `SCALEFX_GAME_NAME` | The game's name for hosted lobbies and the router's port mapping (`PortOffroad`) |
| `SCALEFX_LOBBY_SALT` | Salts lobby passwords, so the games' never match |
| `SCALEFX_NET_UNITS` | The link's unit count (Hydro 8, Offroad 4) |
| `SCALEFX_NET_PORT` | The first unit's UDP port; unit N listens on it + N - 1 |
| `SCALEFX_NET_UNIT_AT` | Where a link message gives its sender's unit |
| `SCALEFX_WATERMARK`, `SCALEFX_WATERMARK_OWN` | The watermark's text; 1 when the game draws it in its own letters, else `platform/menu.c` does |
| `SCALEFX_REPLAY_MAGIC`, `SCALEFX_REPLAY_EXT` | A replay file's magic and extension |

`port_<game>/CMakeLists.txt` lists which decomp files the glue replaces and names the game's lobby
server build (`scalefx_add_lobby`: a game name and protocol number of its own, so lobbies never mix).

## `platform/`

| Area | Files | Interface | What a game gives |
|---|---|---|---|
| Drawing | `gl_sdl.c` (OpenGL 3.3 core), `vblank_sdl.c` | `port_gpu.h` | Screen-space triangles in Direct3D's TL-vertex form, a small render state, textures in numbered slots, meshes kept on the GPU (Offroad's packs), the frame to present; the backend scales (bilinear, or sharp-bilinear with `port_GpuSetScaleFilter`) and letterboxes, anti-aliases (SMAA) and draws the menu's overlay |
| Textures | `fsr.c`, `texcache.c` | `port_fsr.h`, `port_texcache.h` | Its texture uploads call the upscaler (FSR 1 EASU at 2-4x, RCAS, dedither) and the disk cache |
| Window | `window_sdl.c` | `port_sdl.h` | The host makes the window through it: full screen or not, tiled for local play |
| Input | `input_sdl.c` | `port_input.h` | Keys by Windows virtual-key code, joysticks and controllers in DirectInput's shape, force feedback, a wheel the port reads itself (`port_JoySetOwnWheel`); the scripted keys and pad buttons of test runs |
| Sound | `audio_front.c` over `audio_al.c` (OpenAL Soft, loaded at run time) or `audio_sdl.c` (a software mixer), `dsound_sdl.c`, `resample.c`, `harmonics.c` | `port_sound.h` (and `port_audio.h` inside) | Its sound layer keeps the game's rules and asks the output for samples and voices: play, stop, volume, rate, a 3D position in enhanced audio, the room for the reverb; streamed music through `dsound_sdl.c`'s DirectSound buffers |
| Settings | `settings.c` | `port_config.h` | Its settings table (name, values, what each does) and hooks; the file is `port_<game>.cfg`, the command line over it |
| Menu | `menu.c`, `font_win.c`, `text_sdl.c` | `port_menu.h`, `port_text.h` | Its pages (titles, items: settings, actions, values of its own, bindings, typed text) and its sounds; Esc, F1 or a pad's Start opens it |
| Link | `net_udp.c`, `net_upnp.c` | `port_net.h` | A driver for its link's messages over UDP: every unit on the LAN and this PC, peers given, a lobby's relay; round trips for the input delay |
| Lobbies (the protocol: `docs/net_lobby.md`) | `net_lobby.c`, `menu_lobby.c` | `port_lobbypage.h` | The LOBBY page's needs (`PortLobbyGame`): whether it is up, at rest, playing; opening and closing its link; the input delay and rollback a race would have; how a race starts |
| Replays | `replay_file.c`, `menu_replays.c` | `port_replay.h`, `port_replaypage.h` | Its own recording and playback; the platform keeps the files in `replays\` and the REPLAYS page lists and plays them |
| Game memory | `gamemem.c` | `port_gamemem.h` | Names its sections and heaps; the platform saves, puts back, hashes and compares them, tracks a step's writes and keeps an undo log |
| Going back steps | `rewind.c` over `gamemem.c` | `port_rewind.h` | Says when a step starts and ends and how far to go back; the platform keeps the last steps' writes, puts the memory back and times it. Running the steps again, and their controls and sounds, is the game's |
| Frames between steps | `pace.c` | `port_pace.h` | A rate; the platform says when the next frame is due, and when the driver ignores vsync (Hydro asks). What the frame blends, and the step's own clock, are the game's |
| Arcade data | `chd.c`, `menu_chd.c` | `port_chd.h`, `port_chdpage.h` | The disk image, the file in it and its SHA-256, and when it can be asked (`PortChdGame`); the platform offers to copy the file out and copies it |
| Crashes | `crash_win.c` | — | The host installs it; a crash prints the address, the function and line, the callers and the game's frame, and first adds the addresses to `crash.txt` in the game's folder |

## `engine/` (in `../open_scalefx`)

Code that reads a game's memory and is shared, compiled into each game with its convention:

- `rain.c` (`rain.h`): rain round the camera, for the picture only. Each drop's place depends on the clock
  alone, and a ray through the world (`room.c`'s `port_RoomCast`) finds what shelters it. The game gives the
  clock, the camera and its world, and draws the streaks. Port Hydro's WEATHER setting uses it.
- `room.c` (`room.h`): enhanced audio's room measure. Rays from points in the camera's sector against
  the faces of the sectors drawn from it give how enclosed it is, for the output's reverb. SCLFX's sector,
  group, face and mesh layouts are the same in both games; each gives its world through a struct of
  fields and callbacks (`port_<game>/glue/room_port.c`).

Most of the games' code stays apart: their SCLFX modules share little that is the same code
(`open_scalefx/tools/sclfx_diff.py` compares them).

## The games side by side

| | Port Hydro | Port Offroad |
|---|---|---|
| The original | Hydro Thunder PC (2000), Direct3D 7 | Offroad Thunder, MAT3 PC (2005), Direct3D 9 |
| Convention | `__fastcall` | `__cdecl` |
| Link | The arcade's `net_link`/`statemgr`, 8 units | The arcade's `network`/`gamenet`, rebuilt from `offroad3.exe`, 4 units |
| Fps setting | Its own saves (`frame_port.c`: the step's memory before its draw and after it, and the step before's, for blending) | `platform/gamemem.c`: whole saves |
| Rollback | `platform/rewind.c` (`rollback_port.c` runs the frames again itself); its arena a write-watched block | `platform/rewind.c` (`rollback_sdl.c` runs the steps again through the main loop) |
| Replays | `glue/replay_port.c` | The decomp's `port/replay_port.c` |
| Arcade data | Textures and sounds (`HT.R2`) | Sounds (`GD3.R2`) |

## Checks

Each port has its own in its `tools/`: `abcheck` (a reference build and this one play identically: every
refactor must pass it for both games; `tools/abrun.py` here), `lancheck`, `rollbackcheck`, `fpscheck`. Each
port's `CLAUDE.md` lists them all.
