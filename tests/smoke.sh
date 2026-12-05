#!/bin/sh
# OVV3 smoke test. Expects ./ovv3 and ./tved to be already built.
# Optional: pass a genuine VEGAS 3.0 .veg file to also exercise the importer.
set -e
cd "$(dirname "$0")/.."

echo "== binaries =="
./ovv3 version
./tved version

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

cat > "$TMP/color.tved" <<'PROJ'
size 64x64
fps 15
length 0.4
color 1 0 0.4 blue
PROJ

echo "== tved check =="
./tved check "$TMP/color.tved" >/dev/null

echo "== tved frame =="
./tved frame "$TMP/color.tved" 0.2 "$TMP/frame.png" >/dev/null
test -s "$TMP/frame.png"

if command -v ffmpeg >/dev/null 2>&1; then
    echo "== tved render (ffmpeg) =="
    ./tved render "$TMP/color.tved" -o "$TMP/out.mp4" >/dev/null
    test -s "$TMP/out.mp4"
fi

if [ -n "$1" ]; then
    echo "== tved veginfo (VEGAS 3 file) =="
    ./tved veginfo "$1" | head -8
fi

echo "smoke tests passed"
