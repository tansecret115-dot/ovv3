# OVV3 — Open Vegas Video 3

A clean-room, from-scratch reimplementation effort for **Sonic Foundry VEGAS Video 3.0
(Build 76)**, based on the findings of the **OVV3S** reverse-engineering project.

This repository is a *seed*: it contains buildable tooling and the first working component
(an original C implementation of the VEGAS RIFF64 `.veg` container reader), plus the
build system to compile it on **Windows, Linux and macOS**.

> **Important:** this repository contains **no original VEGAS code, binaries or datasets**.
> The enormous Ghidra pseudocode corpus produced during the reverse-engineering project is
> *not* published here, because it is decompiler output derived from licensed third-party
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
│   └── ovv3.c                  the seed implementation (C11, no dependencies)
├── tools/
│   ├── parse_veg.py            reference RIFF64 .veg tree parser (Python)
│   └── disasm2pseudo.py        annotated disassembly renderer (Python)
├── docs/
│   └── VEG-FORMAT.md           confirmed .veg container findings
└── .github/workflows/build.yml CI build matrix (Windows/Linux/macOS)
```

## Build

### Linux / macOS

```sh
./build.sh              # tries cmake, then make, then cc/gcc/clang
# or:
make                    # plain make
cmake -S . -B build && cmake --build build
```

### Windows

```bat
build.bat               :: tries cmake, then cl, then MinGW gcc
```

```powershell
.\build.ps1             # PowerShell version
```

or manually:

```bat
cmake -S . -B build
cmake --build build --config Release
build\Release\ovv3.exe version
```

Requires either CMake, MSVC (Visual Studio / Build Tools), or MinGW-w64.
The program itself has **no external dependencies** — it is a single C file.

### Usage

```text
ovv3 dump    <file.veg>    print the RIFF64 chunk tree
ovv3 effects <file.veg>    list video-effect CLSIDs and parameter sizes
ovv3 version
```

## Roadmap to a full rebuild

The reverse-engineering project produced ~68,890 decompiled functions from the original
binaries. Those are **Ghidra pseudocode, not compilable source**, so VEGAS cannot simply be
"rebuilt" from them. A realistic reconstruction is a staged, clean-room effort:

1. **Data formats first (current stage).** Reimplement the project container, media
   handling and effect serialization against the documented format. `src/ovv3.c` begins
   this for the RIFF64 container.
2. **Reimplement modular subsystems.** Audio mixer/transport, video compositor, effect
   hosts, file-format plug-ins. Each subsystem maps to a set of documented functions in
   the reverse-engineering corpus and is rewritten independently.
3. **Effect compatibility.** Video effects are DirectX Transforms identified by CLSID;
   audio effects use the integer-ID system. Reimplementations must reproduce observed
   parameter behaviour and output.
4. **Regression testing.** Compare reimplemented output (pixel/audio) against the
   reference renders produced during analysis.
5. **Repeat until feature parity.** This is a long-term, multi-month effort comparable to
   reimplementing a non-linear editor.

Do **not** expect the pseudocode corpus to compile. Treat it as documentation of behaviour.

## License

No license has been chosen yet. Until a `LICENSE` file is added, all rights are reserved
by the author. (If you want this to be permissive, add e.g. an MIT or Apache-2.0 file.)

## CI note

`extras/github-build-workflow.yml` is the GitHub Actions build matrix
(Windows/Linux/macOS). It is kept outside `.github/workflows/` because the
current push token lacks the `workflow` scope. To enable CI:

```sh
gh auth refresh -s workflow
mkdir -p .github/workflows
git mv extras/github-build-workflow.yml .github/workflows/build.yml
git commit -m "enable CI" && git push
```
