#!/bin/bash
# Builds and runs stringthings_test against the real stringthings.cpp. From source/tests/:  ./stringthings_test.sh
set -e
cd "$(dirname "$0")"
OUT=${TMPDIR:-/tmp}/stringthings_test_$$
mkdir -p "$OUT"
trap 'rm -rf "$OUT"' EXIT
g++ -std=c++17 -Wall -Wextra -I.. -o "$OUT/test" stringthings_test.cpp ../stringthings.cpp
"$OUT/test"
