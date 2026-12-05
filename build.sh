#!/bin/sh
# ovv3 build script for Linux and macOS
# Detects cmake; falls back to make; falls back to a direct compiler invocation.
set -e

cd "$(dirname "$0")"

echo "== ovv3 build (unix) =="

if command -v cmake >/dev/null 2>&1; then
  echo "-- using cmake"
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
  cmake --build build --config Release
  echo "-- built: build/ovv3 build/tved"
  ./build/ovv3 version || true
  ./build/tved version || true
  exit 0
fi

if command -v make >/dev/null 2>&1; then
  echo "-- using make"
  make
  ./ovv3 version || true
  ./tved version || true
  exit 0
fi

for CC in cc gcc clang; do
  if command -v "$CC" >/dev/null 2>&1; then
    echo "-- using $CC"
    "$CC" -std=c11 -O2 -Wall -Wextra -o ovv3 src/ovv3.c src/engine.c -lm
    "$CC" -std=c11 -O2 -Wall -Wextra -o tved src/tved.c -lm
    ./ovv3 version || true
    ./tved version || true
    exit 0
  fi
done

echo "error: no C compiler, make or cmake found" >&2
exit 1
