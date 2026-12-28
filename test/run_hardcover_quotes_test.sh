#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEST_DIR="$ROOT_DIR/test/hardcover_quotes"
LIB_DIR="$ROOT_DIR/lib/HardcoverSync"
BUILD_DIR="$ROOT_DIR/build/hardcover_quotes"

# ArduinoJson is header-only; use the copy PlatformIO fetched for any env.
ARDUINOJSON_DIR="$(find "$ROOT_DIR/.pio/libdeps" -maxdepth 3 -type d -path '*/ArduinoJson/src' 2>/dev/null | head -n 1)"
if [[ -z "$ARDUINOJSON_DIR" ]]; then
  echo "ArduinoJson not found under .pio/libdeps; run 'pio run -e simulator' (or any env) once first." >&2
  exit 1
fi

mkdir -p "$BUILD_DIR"
CXXFLAGS=(-std=c++20 -O1 -g -Wall -Wextra -I"$LIB_DIR" -I"$ROOT_DIR/lib/Utf8")

# The list of waiting and sent highlights, and the quote text.
c++ "${CXXFLAGS[@]}" "$TEST_DIR/HardcoverQuotesTest.cpp" "$LIB_DIR/HardcoverQuoteLog.cpp" \
  "$ROOT_DIR/lib/Utf8/Utf8.cpp" -o "$BUILD_DIR/HardcoverQuotesTest"
"$BUILD_DIR/HardcoverQuotesTest"

# The client posting them, against a scripted server.
c++ "${CXXFLAGS[@]}" -DARDUINOJSON_ENABLE_ARDUINO_STRING=1 -I"$TEST_DIR/stubs" -I"$ROOT_DIR/lib/Memory" \
  -I"$ROOT_DIR/lib/JsonText" -I"$ARDUINOJSON_DIR" \
  "$TEST_DIR/HardcoverQuotePushTest.cpp" "$LIB_DIR"/*.cpp "$ROOT_DIR/lib/JsonText/JsonText.cpp" \
  "$ROOT_DIR/lib/Utf8/Utf8.cpp" -o "$BUILD_DIR/HardcoverQuotePushTest"
"$BUILD_DIR/HardcoverQuotePushTest"
