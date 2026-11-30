#!/bin/sh
# Build the decode-callback unit tests against the just-built libopusfile.
#
# This script deliberately does not touch the project's CMakeLists.txt: the
# suite is standalone test code. By default it links the static library in
# ../build (produced by the existing CMake/Ninja build) and the system
# libogg/libopus. Override any path through the environment variables below.
#
# Usage:
#   ./build_tests.sh            # build into ./build_tests/opf_tests
#   OPF_LIB=/path/libopusfile.a ./build_tests.sh
set -e

ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC_DIR="$ROOT/tests"
OUT_DIR="${OPF_TEST_OUT:-$SRC_DIR/build_tests}"
CC="${CC:-cc}"
OPF_LIB="${OPF_LIB:-$ROOT/build/libopusfile.a}"
OPUS_INCLUDE="${OPUS_INCLUDE:-/usr/include/opus}"

mkdir -p "$OUT_DIR"

# -std=c99 plus the project's own warning discipline; no internal headers of
# libopusfile are included, only the public opusfile.h.
WARN="-Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wno-long-long"

# shellcheck disable=SC2086
$CC -std=c99 -g -O1 $WARN \
  -I"$ROOT/include" \
  -I"$OPUS_INCLUDE" \
  -I"$SRC_DIR" \
  "$SRC_DIR/opf_test_harness.c" \
  "$SRC_DIR/opf_test_fixtures.c" \
  "$SRC_DIR/opf_test_callbacks.c" \
  "$SRC_DIR/test_decode_callback.c" \
  "$SRC_DIR/test_gain_responsibilities.c" \
  "$OPF_LIB" \
  -logg -lopus -lm \
  -o "$OUT_DIR/opf_tests"

echo "Built $OUT_DIR/opf_tests"
