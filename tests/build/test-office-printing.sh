#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
if ! command -v pkg-config >/dev/null 2>&1 || ! pkg-config --exists cairo; then
    printf 'SKIP - Office printing tests need Cairo development files\n'
    exit 0
fi
work=$(mktemp -d "${TMPDIR:-/tmp}/office-print-tests.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cairo_flags=$(pkg-config --cflags cairo)
cairo_libs=$(pkg-config --libs cairo)
${HOSTCXX:-c++} -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -fno-sanitize-recover=all -g \
    -I"$src/userland/apps/shared" $cairo_flags \
    "$src/tests/host/test_office_print_render.cpp" \
    "$src/userland/apps/shared/print_render.cpp" $cairo_libs -o "$work/render"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 "$work/render" "$work/output.pdf"
if command -v pdfinfo >/dev/null 2>&1; then
    pdfinfo "$work/output.pdf" > "$work/info"
    grep -Eq '^Pages:[[:space:]]+2$' "$work/info"
    grep -Eq '^Page size:[[:space:]]+360 x 500 pts' "$work/info"
fi
if command -v cups-config >/dev/null 2>&1; then
    cups_flags=$(cups-config --cflags)
    cups_libs=$(cups-config --libs)
    ${HOSTCXX:-c++} -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
        -fsanitize=address,undefined -fno-sanitize-recover=all -g \
        -I"$src/userland/apps/shared" $cairo_flags $cups_flags \
        "$src/tests/host/test_office_print_cups.cpp" \
        "$src/userland/apps/shared/print_cups.cpp" \
        "$src/userland/apps/shared/print_render.cpp" \
        $cairo_libs $cups_libs -pthread -o "$work/cups"
    # libcups retains process/thread-local caches until process termination.
    ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 "$work/cups"
    if [ -n "${OFFICE_PRINT_TEST_URI:-}" ]; then
        DBUS_SYSTEM_BUS_ADDRESS="unix:path=$work/unavailable-dbus.sock" \
            ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 "$work/cups" --discovery-only
    fi
    CUPS_SERVER="$work/unavailable.sock" ASAN_OPTIONS=detect_leaks=0 \
        UBSAN_OPTIONS=halt_on_error=1 "$work/cups" --offline
else
    printf 'SKIP - Office CUPS tests need libcups development files\n'
fi
