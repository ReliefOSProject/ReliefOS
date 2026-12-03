#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
. "$src/tests/build/reliefmath-font.sh"
work=$(mktemp -d "${TMPDIR:-/tmp}/reliefmath-backend.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
mkdir -p "$work/fonts" "$work/images"
ln -sf "$src/resources/reliefmath/STIXTwoMath-Regular.otf" "$work/fonts/STIXTwoMath-Regular.otf"
text_font=$(reliefmath_text_font)
ln -sf "$text_font" "$work/fonts/NotoSansCJK-Regular.ttc"
sources=
for file in "$src"/userland/apps/reliefmath/worker/*.cpp; do
    case $file in */main.cpp) continue;; esac
    sources="$sources $file"
done
${HOSTCXX:-c++} -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -fno-sanitize-recover=all -g \
    -iquote "$src/userland/apps/reliefmath" $(pkg-config --cflags cairo freetype2) \
    "$src/tools/tests/reliefmath_backend_probe.cpp" \
    "$src/userland/apps/reliefmath/model.cpp" "$src/userland/apps/reliefmath/render_types.cpp" \
    $sources $(pkg-config --libs cairo freetype2) -o "$work/probe"
"$work/probe" "$work/fonts" "$work/images"
