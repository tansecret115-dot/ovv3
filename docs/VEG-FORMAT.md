# VEGAS Video 3.0 `.veg` container — confirmed format notes

These notes summarise findings confirmed by the OVV3S reverse-engineering project
(static analysis of the original binaries plus genuine VEGAS 3.0 projects).
They describe *behaviour*, not original code.

## 1. Container

`.veg` project files are **RIFF64** (Wave64-style) containers.

- Every chunk header is:
  - 16-byte chunk ID (a GUID, mixed-endian COM byte layout)
  - 8-byte little-endian size, **including** the 24-byte header
- Chunks are padded to an **8-byte boundary**.
- The root chunk:
  - ID `66666972-912e-11cf-a5d6-28db04c10000` (`"riff"` + suffix)
  - 8-byte size
  - 16-byte form-type GUID `46c429ef-904a-11d2-8722-00c04f8edb8a`
  - then content (size − 40 bytes)

## 2. Lists

- `"list"` chunks use ID `7473696c-912f-11cf-a5d6-28db04c10000` (`"list"` + suffix).
- A list's content starts with a 16-byte **list-type GUID**, followed by sub-chunks.
- Observed list types (all confirmed in genuine projects):
  - `b28f2d5b-…` — media/reference list (UTF-16 file paths)
  - `4d6c0747-…` — track container
  - `4d6c0748-…` — track
  - `4d6c0749-…` — event/clip
  - `4d6c074a-…` — effect container
  - `1af0e4e4-…` — video-effect instance container
  - `b8e73e18-…` — small project metadata chunk

## 3. Video effects

An effect instance is a `1af0e4e4-6e7f-11d2-8705-00c04f8edb8a` list containing a
`1af0e4e6-6e7f-11d2-8705-00c04f8edb8a` chunk whose content is:

| Offset | Size | Field |
|---|---:|---|
| 0 | 4 | declared length (observed 52) |
| 4 | 16 | effect CLSID |
| 20 | … | effect parameter block |

Confirmed effect CLSIDs:

| CLSID | ProgID | Name | Implementation |
|---|---|---|---|
| `{EC1A2314-0C38-11D2-9AAC-00A0C99B12C5}` | DXTWave.DXTWave.1 | Sonic Foundry Wave | vidpcore.dll |
| `{B432972D-E08D-11D2-BF8A-006097C9EBF7}` | DXTHSLAdjust.… | Sonic Foundry HSL Adjust | vidpcore.dll |
| `{C3062BE7-E69D-11D1-9AA9-00A0C99B12C5}` | DXTInvert.… | Sonic Foundry Invert | vidpcore.dll |
| `{9F96F056-9EBD-4880-B120-1292F7FAFF29}` | DXTSfMirror.… | Sonic Foundry Mirror | sftrans1.dll |
| `{B3A8C4CF-E5AD-4B2F-A603-2F0FCB3B546E}` | DXTSfSwirl.… | Sonic Foundry Swirl | sftrans1.dll |

Note: effect-data chunks were also observed under a `2e9da70c-7619-415a-a73e-775e1c3ee01d`
list in one project; that container's role is not yet established.

## 4. Audio effects

Audio effects do **not** use CLSIDs in the project stream. They serialize through
`168d206a-…` chunks with integer identifiers and mixed int32/float32 fields.
The audio effect ID → implementation mapping was not fully resolved.

## 5. Status

Confirmed: container structure, list types, video-effect serialization, five effect
CLSIDs. Unresolved: timing units, metadata chunk decoding, parameter semantics,
audio effect IDs. See the reverse-engineering project's uncertainty ledger for details.
