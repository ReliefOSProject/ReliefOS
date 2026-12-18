#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/reliefexcel-tests.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
ooxml_flags=$(pkg-config --cflags libarchive libxml-2.0)
ooxml_libs=$(pkg-config --libs libarchive libxml-2.0)
for unit in model edit formula document main; do
    if [ ! -f "$src/userland/apps/reliefexcel/$unit.cpp" ]; then
        printf 'FAIL - ReliefExcel %s implementation is missing\n' "$unit" >&2
        exit 1
    fi
done
for suite in storage model formula document chart pivot xlsx; do
    ${HOSTCXX:-c++} -std=c++17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
        -fno-exceptions -fno-rtti -fsanitize=address,undefined -fno-sanitize-recover=all -g \
        -I"$src/userland/apps/reliefexcel" $ooxml_flags \
        "$src/tests/host/test_reliefexcel_$suite.cpp" \
        "$src/userland/apps/reliefexcel/model.cpp" \
        "$src/userland/apps/reliefexcel/chart_data.cpp" \
        "$src/userland/apps/reliefexcel/pivot_data.cpp" \
        "$src/userland/apps/reliefexcel/edit.cpp" \
        "$src/userland/apps/reliefexcel/formula.cpp" \
        "$src/userland/apps/reliefexcel/document.cpp" \
        "$src/userland/apps/reliefexcel/xlsx.cpp" \
        "$src/userland/apps/shared/ooxml_package.cpp" $ooxml_libs -lm -o "$work/$suite"
    ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 "$work/$suite" "$work"
done
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists pangocairo &&
    command -v pdftotext >/dev/null 2>&1; then
    pango_flags=$(pkg-config --cflags pangocairo)
    pango_libs=$(pkg-config --libs pangocairo)
    ${HOSTCXX:-c++} -std=c++17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
        -fno-exceptions -fno-rtti -fsanitize=address,undefined -fno-sanitize-recover=all -g \
        -I"$src/userland/apps/reliefexcel" $pango_flags $ooxml_flags \
        "$src/tests/host/test_reliefexcel_print.cpp" \
        "$src/userland/apps/reliefexcel/model.cpp" \
        "$src/userland/apps/reliefexcel/document.cpp" \
        "$src/userland/apps/reliefexcel/xlsx.cpp" \
        "$src/userland/apps/shared/ooxml_package.cpp" \
        "$src/userland/apps/reliefexcel/chart_data.cpp" \
        "$src/userland/apps/reliefexcel/pivot_data.cpp" \
        "$src/userland/apps/reliefexcel/edit.cpp" \
        "$src/userland/apps/reliefexcel/formula.cpp" \
        "$src/userland/apps/reliefexcel/print.cpp" $pango_libs $ooxml_libs -lm -o "$work/print"
    # Fontconfig keeps process-wide caches after the page renderer is destroyed.
    ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 "$work/print" "$work"
    pdftotext -layout "$work/printed-sheet.pdf" "$work/printed-sheet.txt"
    test "$(grep -c 'Column A' "$work/printed-sheet.txt")" -eq 2
    grep -Eq 'Keep +7 +Print café' "$work/printed-sheet.txt"
    if grep -Fq 'Deleted' "$work/printed-sheet.txt"; then exit 1; fi
else
    printf 'SKIP - ReliefExcel print tests need Pango/Cairo and pdftotext\n'
fi
printf 'ReliefExcel host suites passed\n'
