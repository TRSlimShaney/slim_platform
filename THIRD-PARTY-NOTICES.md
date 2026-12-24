# Third-party notices

slim_platform's own code is under the MIT licence in `LICENSE`. This file covers what comes from others.

## In this repository

`cmake/hto/*.old` and `*.new` are changes to HydroThunderOnline's `lobby.c`
(<https://github.com/LANCommander/HydroThunderOnline>) and quote parts of it. Its licence:

```
MIT License

Copyright (c) 2026 Pat Hartl

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Fetched when a port is configured

`cmake/deps.cmake` downloads these, pinned by hash. They are not in this repository. A build copies their
licence files beside the program, and `tools/distport.py` puts them in the player's package.

| Library | Licence |
|---|---|
| SDL2 | zlib |
| OpenAL Soft (a DLL, loaded at run time) | LGPL 2.1 |
| SMAA | MIT |
| HydroThunderOnline (lobby server and protocol) | MIT |
| libchdr, and the LZMA SDK, miniz and dr_flac it bundles | BSD 3-clause; the bundled ones have their own |
| zstd | BSD |
| miniupnpc | BSD 3-clause |
| The mingw-w64 runtime, linked in by zig | Zope Public License 2.1 |
