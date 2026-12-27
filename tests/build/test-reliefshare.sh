#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-$src/out/tmp}/reliefshare-test.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${HOSTCXX:-c++} -std=c++17 -O1 -g -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$src/tools/tests/reliefshare_server.cpp" \
    "$src/userland/apps/reliefshare/server.cpp" "$src/userland/apps/reliefshare/web.cpp" \
    $(pkg-config --cflags --libs libmicrohttpd) -pthread -o "$work/server"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
    python3 "$src/tools/tests/reliefshare_test.py" "$work/server" "$work"
