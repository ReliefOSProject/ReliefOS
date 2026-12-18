#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
if ! command -v pkg-config >/dev/null 2>&1 || ! pkg-config --exists pangocairo ||
    ! command -v pdfinfo >/dev/null 2>&1 || ! command -v pdftotext >/dev/null 2>&1; then
    printf 'SKIP - ReliefWord PDF export tests need Pango/Cairo development files and Poppler utilities\n'
    exit 0
fi
export LANG=C.UTF-8 LANGUAGE=C LC_ALL=C.UTF-8
work=$(mktemp -d "${TMPDIR:-$src/out/tmp}/reliefword-pdf-tests.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM

pango_flags=$(pkg-config --cflags pangocairo libarchive libxml-2.0)
pango_libs=$(pkg-config --libs pangocairo libarchive libxml-2.0)
${HOSTCXX:-c++} -std=c++17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
    -fno-exceptions -fno-rtti -fsanitize=address,undefined -fno-sanitize-recover=all -g \
    -I"$src/userland/apps/reliefword" $pango_flags \
    "$src/tests/host/test_reliefword_pdf.cpp" \
    "$src/userland/apps/reliefword/document.cpp" "$src/userland/apps/reliefword/layout.cpp" \
    "$src/userland/apps/reliefword/docx.cpp" "$src/userland/apps/shared/ooxml_package.cpp" \
    "$src/userland/apps/reliefword/model.cpp" "$src/userland/apps/reliefword/pdf.cpp" \
    "$src/userland/apps/reliefword/embedded.cpp" \
    "$src/userland/apps/reliefword/print.cpp" \
    $pango_libs -lm -o "$work/test"
# Fontconfig retains process-wide font caches after the renderer is destroyed.
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 "$work/test" "$work"
pdfinfo "$work/all.pdf" > "$work/info"
grep -Eq '^Title:[[:space:]]+ReliefWord 中文说明$' "$work/info"
grep -Eq '^Author:[[:space:]]+ReliefOS$' "$work/info"
grep -Eq '^Pages:[[:space:]]+2$' "$work/info"
grep -Eq '^Page size:[[:space:]]+360 x 500 pts' "$work/info"
pdftotext "$work/all.pdf" "$work/all.txt"
grep -F 'Hello Café 中文' "$work/all.txt"
grep -F '• Bullet item' "$work/all.txt"
grep -F 'Footer 1' "$work/all.txt"
grep -F 'Header 2' "$work/all.txt"
pdftotext -layout "$work/all.pdf" "$work/positions.txt"
grep -E 'Left +Right' "$work/positions.txt"
grep -E 'Justified +text +with +enough +words' "$work/positions.txt"
pdfinfo "$work/subset.pdf" | grep -Eq '^Pages:[[:space:]]+1$'
pdftotext "$work/subset.pdf" "$work/subset.txt"
grep -F 'Header 2' "$work/subset.txt"
grep -F 'Second page' "$work/subset.txt"
if grep -Fq 'Hello' "$work/subset.txt"; then exit 1; fi
pdfinfo "$work/empty.pdf" | grep -Eq '^Pages:[[:space:]]+1$'
pdftotext "$work/print.pdf" "$work/print.txt"
grep -F 'Header 2' "$work/print.txt"
grep -F 'Second page' "$work/print.txt"
if grep -Fq 'Hello' "$work/print.txt"; then exit 1; fi
pdftotext -layout "$work/objects.pdf" "$work/objects.txt"
grep -E 'Invoice +Total' "$work/objects.txt"
if command -v pdfimages >/dev/null 2>&1; then
    pdfimages -list "$work/objects.pdf" | grep -E 'image +24 +12 '
fi
printf 'ReliefWord PDF export tests passed\n'
