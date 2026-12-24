#!/bin/bash
# Builds and runs tts_google_test against the real tts_google.cpp with a stub server. From source/tests/:  ./tts_google_test.sh
set -e
cd "$(dirname "$0")"
OUT=${TMPDIR:-/tmp}/tts_google_test_$$
mkdir -p "$OUT"
g++ -std=c++17 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror -isystem /home/delmanel/source/json/include -I.. \
    -o "$OUT/test" tts_google_test.cpp ../tts_google.cpp ../profile_settings.cpp ../tts_sentences.cpp -lcurl -lpthread
PORT=$((20000 + RANDOM % 20000))
python3 tts_google_stub.py $PORT "$OUT/control" "$OUT/stub.log" &
STUB=$!
trap 'kill $STUB 2>/dev/null; rm -rf "$OUT"' EXIT
sleep 0.5
"$OUT/test" $PORT "$OUT/control" "$OUT/stub.log" "$OUT/work"
