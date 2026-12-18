#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/ooxml-package-tests.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
ooxml_flags=$(pkg-config --cflags libarchive libxml-2.0)
ooxml_libs=$(pkg-config --libs libarchive libxml-2.0)
${HOSTCXX:-c++} -std=c++17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
    -fno-exceptions -fno-rtti -fsanitize=address,undefined -fno-sanitize-recover=all -g \
    $ooxml_flags "$src/tests/host/test_ooxml_package.cpp" \
    "$src/userland/apps/shared/ooxml_package.cpp" $ooxml_libs -o "$work/package"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 "$work/package"
