#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Jared Fowkes (K0JIN)
# Builds and runs the desktop keyer/decoder tests.
# ./test/run.sh [seconds]: keying time for each row of the random Iambic B test (default 300).
set -e
cd "$(dirname "$0")/.."
out="${TMPDIR:-/tmp}/cw_desktop_test"
g++ -std=c++17 -O1 -Wall -Wextra -I firmware/main \
  test/desktop_test.cpp firmware/main/keyer.cpp firmware/main/decoder.cpp \
  firmware/main/morse.cpp firmware/main/player.cpp firmware/main/tutor.cpp firmware/main/selftest.cpp firmware/main/randkey.cpp \
  -o "$out"
"$out" "$@"
