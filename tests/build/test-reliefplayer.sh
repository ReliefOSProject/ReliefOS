#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-$src/out/tmp}/reliefplayer-tests.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
fixture=${PLAYER_MP3_FIXTURE:-$work/tone.mp3}
if [ -z "${PLAYER_MP3_FIXTURE:-}" ]; then
    ffmpeg -v error -nostdin -f lavfi -i sine=frequency=440:sample_rate=32000:duration=0.5 \
        -ac 1 -c:a libmp3lame -b:a 32k "$fixture"
fi
${HOSTCXX:-c++} -std=c++17 -O2 -Wall -Wextra -Werror -nostdinc++ -fno-exceptions -fno-rtti \
    ${PLAYER_TEST_FLAGS:-} "$src/tests/host/test_reliefplayer.cpp" \
    "$src/userland/apps/reliefplayer/decoder.cpp" "$src/userland/apps/reliefplayer/pcm.cpp" \
    "$src/userland/apps/reliefplayer/media.cpp" \
    -I"$src/third_party/minimp3" $(pkg-config --cflags --libs libavformat libavcodec libavutil libswresample libswscale) -lm -o "$work/verify"
"$work/verify" "$work" "$fixture"
