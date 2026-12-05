# OVV3 — Open Vegas Video 3

A clean-room, from-scratch reimplementation effort for **Sonic Foundry VEGAS Video 3.0
(Build 76)**, based on the findings of the **OVV3S** reverse-engineering project.

This repository contains the OVV3 engine and tooling:

- **`tved` — the OVV3 engine.** A text-driven video editor that renders with ffmpeg.
  It imports **VEGAS 3.0 projects** directly (`tved import` / `tved veginfo`),
  maps the VEGAS 3.0 video effects it knows to native effects, and renders
  to MP4. VEGAS 4.0+ features are deliberately **not** supported.
- **`ovv3`** — a format CLI: RIFF64 `.veg` dumper, effect CLSID lister and a small
  self-contained engine (keyframed parameters, built-in effects, AVI output).
- build scripts for **Windows, Linux and macOS**.

> **Important:** this repository contains **no original VEGAS code, binaries or datasets**.
> The Ghidra pseudocode corpus produced during the reverse-engineering project is *not*
> published here, because it is decompiler output derived from licensed third-party
> binaries. VEGAS Video 3.0 is copyright Sonic Foundry / MAGIX. This project is an
> independent interoperability effort and is not affiliated with or endorsed by them.

---

## What is in here

```
ovv3/
├── CMakeLists.txt              cross-platform build
├── Makefile                    plain make build (Unix / MinGW)
├── build.sh                    Linux/macOS build script
├── build.bat                   Windows (cmd) build script
├── build.ps1                   Windows (PowerShell) build script
├── src/
│   ├── tved.c                  the OVV3 engine (text-driven editor + VEGAS 3 import)
│   ├── ovv3.c                  CLI: .veg dump/effects/info + small AVI renderer
│   ├── engine.c                ovv3 CLI engine: keyframes, effects, AVI writer
│   └── engine.h
├── tools/                      Python reference parsers
├── docs/VEG-FORMAT.md          confirmed .veg container findings
├── examples/demo.ovv3proj      engine demo (keyframes + effects)
└── extras/github-build-workflow.yml
```

## Build

### Linux / macOS

```sh
./build.sh              # tries cmake, then make, then cc/gcc/clang
# or:
make
cmake -S . -B build && cmake --build build
```

### Windows

```bat
build.bat               :: tries cmake, then cl, then MinGW gcc
```

```powershell
.\build.ps1
```

Requires CMake, MSVC, or MinGW-w64. No external libraries.

## Usage — the OVV3 engine (`tved`)

```text
tved new      PROJECT                  write a commented example project
tved check    PROJECT                  validate and print every clip
tved timeline PROJECT [WIDTH]          draw the tracks as text
tved frame    PROJECT TIME OUT.png     render one frame (fast preview)
tved render   PROJECT -o OUT.mp4       render (needs ffmpeg)
tved import   PROJECT.veg [-o OUT.tved] [--media-dir DIR] [--no-fx]
tved veginfo  PROJECT.veg              inspect a VEGAS 3.0 project
tved version
```

Import a genuine VEGAS 3.0 project and render it:

```sh
tved veginfo project.veg
tved import project.veg -o project.tved --media-dir /path/to/media
tved render project.tved -o out.mp4
```

Everything below the import is honest about its limits: the VEGAS 3.0 effect
*mappings* are by CLSID against effects confirmed in the VEGAS 3.0 binaries, but
the effect **parameter values** inside `.veg` are not decoded yet, so mapped
effects use conservative defaults. See `docs/VEGAS3-IMPORT.md`.

## Usage — the format CLI (`ovv3`)

```text
ovv3 dump    <file.veg>        print the RIFF64 chunk tree
ovv3 effects <file.veg>        list video-effect CLSIDs
ovv3 info    <file.veg>        project summary: tracks, events, effects, media paths
ovv3 render  <p.ovv3proj> -o <out.avi|dir>
ovv3 effects-list              list built-in engine effects
ovv3 version
```

## The engine

The engine renders its own text project format (`.ovv3proj`, see `examples/`):

- **Layers:** solid colour, built-in test patterns (checker/gradient/bars), or PPM images.
- **Keyframes:** per-parameter key tracks with `hold`, `linear`, and `smooth`
  (Catmull-Rom) interpolation.
- **Effects:** invert, grayscale, mirror, swirl, wave, blur.
- **Output:** uncompressed RGB AVI (`-o out.avi`) or PPM frame sequences (`-o dir/`).

## Honest status and roadmap

**What works today:**

- VEGAS 3.0 import: tracks, clips, media references, generators, pan/crop keyframes,
  effect CLSIDs, and the audio event pitch ratio (decoded as part of this work);
  mapped effects render through ffmpeg.
- `tved` as a standalone editor (text projects, keyframed pan/crop, colour/audio/
  video effects, chunked parallel render).
- `ovv3` format tooling and its small self-contained AVI engine.

**What is still missing:**

1. **Effect parameter values** — the `.veg` effect blocks store parameter data whose
   semantics are not decoded; mapped effects currently use default values.
2. **Full effect coverage** — several confirmed VEGAS 3.0 effects (HSL Adjust,
   Levels, transitions, generators, …) are recognised but not mapped yet.
3. **VEGAS 4.0+ features** — intentionally unsupported.
4. **Media decoding** — delegated to ffmpeg (a documented runtime dependency).

`tved`'s effect implementations are clean-room; this repository does not claim
pixel-exact reproduction of the original VEGAS effects.

## License

No license has been chosen yet. Until a `LICENSE` file is added, all rights are reserved by
the author. (Add e.g. MIT or Apache-2.0 if you want this to be permissive.)
