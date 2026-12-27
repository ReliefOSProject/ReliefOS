#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-$src/out/tmp}/reliefplayer-session.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
ffmpeg -v error -nostdin -f lavfi -i sine=frequency=440:sample_rate=32000:duration=0.5 \
    -ac 1 -c:a libmp3lame -b:a 32k "$work/tone.mp3"
${HOSTCXX:-c++} -std=c++17 -O2 -Wall -Wextra -Werror -nostdinc++ -fno-exceptions -fno-rtti \
    "$src/tests/host/test_reliefplayer_session.cpp" \
    "$src/userland/apps/reliefplayer/decoder.cpp" "$src/userland/apps/reliefplayer/pcm.cpp" \
    "$src/userland/apps/reliefplayer/worker.cpp" "$src/userland/apps/reliefplayer/session.cpp" \
    "$src/userland/apps/reliefplayer/media.cpp" \
    -I"$src/third_party/minimp3" $(pkg-config --cflags --libs libavformat libavcodec libavutil libswresample libswscale) -lm -o "$work/verify"
"$work/verify" "$work/tone.mp3"
${HOSTCXX:-c++} -std=c++17 -O2 -Wall -Wextra -Werror -nostdinc++ -fno-exceptions -fno-rtti \
    "$src/tests/host/test_reliefplayer_drain.cpp" \
    "$src/userland/apps/reliefplayer/decoder.cpp" "$src/userland/apps/reliefplayer/pcm.cpp" \
    "$src/userland/apps/reliefplayer/worker.cpp" "$src/userland/apps/reliefplayer/session.cpp" \
    "$src/userland/apps/reliefplayer/media.cpp" \
    -I"$src/third_party/minimp3" $(pkg-config --cflags --libs libavformat libavcodec libavutil libswresample libswscale) -lm -Wl,--wrap=open,--wrap=close,--wrap=write,--wrap=ioctl -o "$work/drain"
"$work/drain" "$work/drain.wav"
