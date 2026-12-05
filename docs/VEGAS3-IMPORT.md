# VEGAS 3.0 project import (tved / OVV3 engine)

`tved import project.veg` converts a Sonic Foundry VEGAS Video 3.0 project into a
tved text project. This build targets **VEGAS 3.0 only**; VEGAS 4.0+ features are
deliberately rejected.

## Confirmed container facts used by the importer

All of these were verified against genuine VEGAS 3.0 projects and the VEGAS 3.0
binaries during the OVV3S reverse-engineering project.

| Item | Value |
|---|---|
| Container | RIFF64, 16-byte GUID chunk IDs, 8-byte aligned |
| Take chunk (`168d206d-…`) | dword at `+0` = byte offset of the UTF-16 source name (56 in all genuine VEGAS 3 samples) |
| Take media id | dword at `+36` |
| Event chunk (`168d206a-…`) | start `int64` at `+16`, length `int64` at `+24`, timebase 10,000,000 ticks/s |
| Event kind byte | `+71`: `0x20` = audio, `0x30` = video |
| Audio event pitch | `double` at `+40`, a frequency ratio (e.g. `1.059463` = +1 semitone). The event length is **not** affected. |
| Media list (`b28f2d5d-…`) | UTF-16 Windows paths |

## Video effect mapping

Effect chunks (`1af0e4e6-…`) contain a CLSID at `+4` and a preset blob whose
parameter semantics are not decoded yet, so mapped effects use conservative
defaults. The CLSIDs below were confirmed present in the installed VEGAS 3.0
binaries (`vidpcore.dll`, `sftrans1.dll`).

| VEGAS 3.0 effect | tved import |
|---|---|
| Black and White | `gray=1` (or `sat=` when a 0..1 amount is present) |
| Invert | `invert=1` |
| Mirror | `mirror=left` |
| Swirl | `swirl=30,1` (default angle) |
| Wave | `wave=6 wavelength=48` (defaults; **parameters not decoded**) |
| Gaussian Blur / Quick Blur | `blur=2` / `blur=1` |
| Sharpen | `sharpen=1` |
| Pixelate | `pixelate=8` |

Other confirmed VEGAS 3.0 effects (HSL Adjust, Levels, Brightness/Contrast,
Noise, Sepia, Threshold, Broadcast Colors, Chroma Keyer, Mask Generator, Median,
Min/Max, transitions such as Dissolve/Wipe/Push/Zoom/Squeeze, generators) are
recognised by name and reported as *not mapped yet*; unknown CLSIDs are reported
as unknown/4.0+ and skipped.

## Removed VEGAS 4.0+ support

- **Take pitch chunk** (`b66a95ce-…`, "Vegas 4 take pitch"): not present in
  VEGAS 3.0 binaries or projects — removed.
- **Track motion chunk** (`cd6915d8-…`): not present in VEGAS 3.0 — removed.
- The fixed `+42` take-name offset (which does not occur in VEGAS 3.0) was
  replaced by the self-describing name offset.

## Command examples

```sh
tved veginfo project.veg
tved import project.veg -o project.tved --media-dir /path/to/media
tved check project.tved
tved render project.tved -o out.mp4
```
