# OVV3 — Open Vegas Video 3

A clean-room, from-scratch reimplementation effort for **Sonic Foundry VEGAS Video 3.0
(Build 76)**, based on the findings of the **OVV3S** reverse-engineering project.

This repository contains buildable tooling and the beginning of the OVV3 engine:

- an original C implementation of the VEGAS RIFF64 `.veg` container reader;
- an original C **video engine seed** that renders its own project format with
  **keyframed parameters** and a set of built-in image effects;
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
│   ├── ovv3.c                  CLI: .veg dump/effects/info + render command
│   ├── engine.c                OVV3 engine: image buffers, keyframes, effects,
│   │                           timeline renderer, uncompressed AVI writer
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

## Usage

```text
ovv3 dump    <file.veg>        print the RIFF64 chunk tree
ovv3 effects <file.veg>        list video-effect CLSIDs
ovv3 info    <file.veg>        project summary: tracks, events, effects, media paths
ovv3 render  <p.ovv3proj> -o <out.avi|dir>
ovv3 effects-list              list built-in engine effects
ovv3 version
```

`info` works on genuine VEGAS 3.0 projects, e.g. it extracts media references:

```
$ ovv3 info project.veg
  form:   46c429ef-904a-11d2-8722-00c04f8edb8a
  media: C:\users\...\hum_01.wav
  tracks: 2   events: 2   effects: 2   media refs: 3
```

## The engine

The engine renders its own text project format (`.ovv3proj`, see `examples/`):

- **Layers:** solid colour, built-in test patterns (checker/gradient/bars), or PPM images.
- **Keyframes:** per-parameter key tracks with `hold`, `linear`, and `smooth`
  (Catmull-Rom) interpolation.
- **Effects:** invert, grayscale, mirror, swirl, wave, blur.
- **Output:** uncompressed RGB AVI (`-o out.avi`) or PPM frame sequences (`-o dir/`).

## Honest status and roadmap

**What works today:** `.veg` structure parsing and media-reference extraction; the OVV3
engine rendering its own projects with keyframes and effects.

**What does not work yet:** the engine cannot import and render `.veg` directly. Doing so
is blocked on reverse-engineering work that has not been completed:

1. **Event timing** — the timebase/units of track events are not decoded.
2. **Keyframe encoding** — VEGAS automation/keyframe structures in `.veg` are not decoded.
3. **Effect parameters** — the parameter semantics of the original effects are unknown
   (raw parameter blocks were recovered, meanings were not).
4. **Media decoding** — VEGAS projects reference compressed media (e.g. WMV); the engine
   currently decodes only PPM images.

The effects implemented here are original OVV3 implementations with OVV3-defined
parameters. They are **not** exact reproductions of the VEGAS effects, and this repository
does not claim that they are.

The long-term path to a full rebuild is: decode the remaining format semantics, then
reimplement each subsystem (mixer, compositor, effect hosts, codecs) as clean-room code and
verify it against reference renders.

## License

No license has been chosen yet. Until a `LICENSE` file is added, all rights are reserved by
the author. (Add e.g. MIT or Apache-2.0 if you want this to be permissive.)
