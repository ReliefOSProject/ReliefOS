#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
if ! command -v pkg-config >/dev/null 2>&1 || ! pkg-config --exists pangocairo libpng ||
    ! command -v fltk-config >/dev/null 2>&1 || ! command -v xvfb-run >/dev/null 2>&1 ||
    ! command -v pdfinfo >/dev/null 2>&1 || ! command -v pdftotext >/dev/null 2>&1; then
    printf 'SKIP - ReliefPPT print tests need FLTK, Pango/Cairo, libpng, Xvfb and Poppler utilities\n'
    exit 0
fi
export LANG=C.UTF-8 LANGUAGE=C LC_ALL=C.UTF-8
work=$(mktemp -d "${TMPDIR:-/tmp}/reliefppt-print-tests.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
pango_flags=$(pkg-config --cflags pangocairo libpng libarchive libxml-2.0)
pango_libs=$(pkg-config --libs pangocairo libpng libarchive libxml-2.0)
fltk_flags=$(fltk-config --cxxflags)
fltk_libs=$(fltk-config --use-images --ldflags)
${HOSTCXX:-c++} -std=c++17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
    -fno-exceptions -fno-rtti -fsanitize=address,undefined -fno-sanitize-recover=all -g \
    -I"$src/include" -I"$src/userland/apps/reliefppt" $pango_flags $fltk_flags \
    "$src/tests/host/test_reliefppt_print.cpp" \
    "$src/userland/apps/reliefppt/model.cpp" "$src/userland/apps/reliefppt/document.cpp" \
    "$src/userland/apps/reliefppt/pptx.cpp" "$src/userland/apps/shared/ooxml_package.cpp" \
    "$src/userland/apps/reliefppt/geometry.cpp" "$src/userland/apps/reliefppt/render.cpp" \
    "$src/userland/apps/reliefppt/print.cpp" $pango_libs $fltk_libs -lm -o "$work/test"
# Fontconfig and Xft retain process-wide font caches.
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 xvfb-run -a "$work/test" "$work"
while read -r layout pages; do
    pdfinfo "$work/layout-$layout.pdf" > "$work/info"
    grep -Eq "^Pages:[[:space:]]+$pages$" "$work/info"
done < "$work/pages.txt"
pdftotext "$work/layout-1.pdf" "$work/notes.txt"
awk '
    /^Line [0-9]+$/ {
        if ($2 != ++line_count) exit 1
    }
    /^Final note marker$/ { ++final_markers }
    END { if (line_count != 120 || final_markers != 1) exit 1 }
' "$work/notes.txt"
grep -F 'Final note marker' "$work/notes.txt"
if grep -Fq 'This hidden note must stay absent' "$work/notes.txt"; then exit 1; fi
printf 'ReliefPPT slide, notes, handout and hidden-slide printing passed\n'
