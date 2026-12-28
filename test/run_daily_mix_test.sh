#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/daily_mix"
BINARY="$BUILD_DIR/DailyMixTest"

mkdir -p "$BUILD_DIR"

SOURCES=(
  "$ROOT_DIR/test/daily_mix/DailyMixTest.cpp"
)

CXXFLAGS=(
  -std=c++20
  -O2
  -Wall
  -Wextra
  -pedantic
  -I"$ROOT_DIR"
  -I"$ROOT_DIR/src"
  -I"$ROOT_DIR/src/util"
  -I"$ROOT_DIR/lib/Epub"
)

c++ "${CXXFLAGS[@]}" "${SOURCES[@]}" -o "$BINARY"

"$BINARY" "$@"
