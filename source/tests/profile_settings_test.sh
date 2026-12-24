#!/bin/bash
# Builds and runs profile_settings_test against the real profile_settings.cpp. From source/tests/:  ./profile_settings_test.sh
set -e
cd "$(dirname "$0")"
OUT=${TMPDIR:-/tmp}/profile_settings_test_$$
mkdir -p "$OUT"
trap 'rm -rf "$OUT"' EXIT
g++ -std=c++17 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror -isystem /home/delmanel/source/json/include -I.. \
    -o "$OUT/test" profile_settings_test.cpp ../profile_settings.cpp
"$OUT/test" "$OUT/work"
