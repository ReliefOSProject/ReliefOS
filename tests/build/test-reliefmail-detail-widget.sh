#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
tmp_root=${TMPDIR:-$src/out/tmp}
mkdir -p "$tmp_root"
work=$(mktemp -d "$tmp_root/reliefmail-detail-widget.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
widget_source=${RELIEFMAIL_WIDGET_SOURCE:-$src/userland/apps/reliefmail/ui_widgets.cpp}

${HOSTCXX:-c++} -std=c++17 -fno-exceptions -fno-rtti -O1 -Wall -Wextra -Werror \
    -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE \
    -I"$src/userland/apps/reliefmail" -I"$src/userland/apps" -I"$src/include" \
    -idirafter "$src/userland/runtime/include" -idirafter "$src/kernel/reliefnt/include/uapi" \
    $(fltk-config --cxxflags) \
    "$src/tests/host/test_reliefmail_detail_widget.cpp" "$widget_source" \
    "$src/userland/apps/reliefmail/model.cpp" \
    $(fltk-config --ldflags) -lX11 -o "$work/reliefmail-detail-widget"
FLTK_BACKEND=x11 xvfb-run -a "$work/reliefmail-detail-widget"
