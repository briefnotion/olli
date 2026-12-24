#!/bin/bash
# Installs the Piper voice engine for olli (tts_piper.h) into ~/olli_files/models/piper, or into the folder given as the
# first argument. Nothing is installed system-wide. It needs python3 with venv, curl, and about 400 MB of disk.
#
#   piper-tts 1.9.2   by "The Home Assistant Authors" (Open Home Foundation), GPL-3.0-or-later  https://pypi.org/project/piper-tts/
#   voices            from huggingface.co/rhasspy/piper-voices (marked MIT; single voices can carry their own license)
#
# Afterwards turn it on for a profile by adding this to <profile>/settings.json and restarting olli:
#   "tts": { "piper": { "engine": "piper", "voice": "en_GB-alan-medium" } }
# A second voice: ./install_piper.sh <folder> en_US-ryan-high  (the name is language_REGION-voice-quality, see the voices repo)
set -e
DIR="${1:-$HOME/olli_files/models/piper}"
VOICE="${2:-en_GB-alan-medium}"
PIPER_VERSION=1.9.2

case "$VOICE" in
    *[!A-Za-z0-9_-]*|"") echo "voice name must be letters, digits, _ and - only (like en_GB-alan-medium)"; exit 1 ;;
esac
# en_GB-alan-medium -> en/en_GB/alan/medium/en_GB-alan-medium
LANG_REGION="${VOICE%%-*}"; REST="${VOICE#*-}"; NAME="${REST%%-*}"; QUALITY="${REST#*-}"; LANG_SHORT="${LANG_REGION%%_*}"
URL="https://huggingface.co/rhasspy/piper-voices/resolve/main/$LANG_SHORT/$LANG_REGION/$NAME/$QUALITY/$VOICE"

mkdir -p "$DIR/voices"
if [ ! -x "$DIR/venv/bin/python" ]; then
    echo "making the Python environment in $DIR/venv ..."
    python3 -m venv "$DIR/venv"
fi
if ! "$DIR/venv/bin/pip" show piper-tts 2>/dev/null | grep -q "^Version: $PIPER_VERSION"; then
    echo "installing piper-tts $PIPER_VERSION (wheel files only) ..."
    "$DIR/venv/bin/pip" install --quiet --only-binary=:all: "piper-tts==$PIPER_VERSION"
fi
for ext in onnx onnx.json; do
    if [ ! -s "$DIR/voices/$VOICE.$ext" ]; then
        echo "downloading $VOICE.$ext ..."
        curl -sSL -f -m 600 -o "$DIR/voices/$VOICE.$ext.part" "$URL.$ext"
        mv "$DIR/voices/$VOICE.$ext.part" "$DIR/voices/$VOICE.$ext"
    fi
done
echo "checking ..."
"$DIR/venv/bin/python" -m piper -m "$DIR/voices/$VOICE.onnx" -f "${TMPDIR:-/tmp}/piper_check_$$.wav" -- "Piper is installed." >/dev/null 2>&1 \
    && echo "ok: Piper made a sound file with $VOICE" || { echo "FAILED: Piper did not run"; exit 1; }
rm -f "${TMPDIR:-/tmp}/piper_check_$$.wav"
echo "installed in $DIR"
