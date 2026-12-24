#!/bin/bash
# Builds and runs tts_piper_test against the real tts_piper.cpp with a fake piper. From source/tests/:  ./tts_piper_test.sh
set -e
cd "$(dirname "$0")"
OUT=${TMPDIR:-/tmp}/tts_piper_test_$$
mkdir -p "$OUT"
trap 'rm -rf "$OUT"' EXIT
g++ -std=c++17 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror -isystem /home/delmanel/source/json/include -I.. \
    -o "$OUT/test" tts_piper_test.cpp ../tts_piper.cpp ../profile_settings.cpp ../tts_sentences.cpp -lpthread
"$OUT/test" "$OUT/work"
