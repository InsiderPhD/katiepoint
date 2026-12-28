#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/bookmark_counter"
BINARY="$BUILD_DIR/BookmarkCounterTest"

mkdir -p "$BUILD_DIR"

SOURCES=(
  "$ROOT_DIR/test/bookmark_counter/BookmarkCounterTest.cpp"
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
