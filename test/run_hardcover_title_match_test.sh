#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/hardcover_title_match"
BINARY="$BUILD_DIR/HardcoverTitleMatchTest"

mkdir -p "$BUILD_DIR"

SOURCES=(
  "$ROOT_DIR/test/hardcover_title_match/HardcoverTitleMatchTest.cpp"
)

CXXFLAGS=(
  -std=c++20
  -O2
  -Wall
  -Wextra
  -pedantic
  -I"$ROOT_DIR"
)

c++ "${CXXFLAGS[@]}" "${SOURCES[@]}" -o "$BINARY"

"$BINARY" "$@"
