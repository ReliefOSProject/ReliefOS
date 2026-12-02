#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
${HOSTCC:-cc} -std=c11 -D_GNU_SOURCE -O1 -g -Wall -Wextra -Werror \
    -ffunction-sections -fdata-sections -Wl,--gc-sections,--wrap=posix_spawnp \
    -I"$src/include" -idirafter "$src/kernel/reliefnt/include/uapi" \
    -idirafter "$src/userland/runtime/include" \
    "$src/tests/host/test_x11_terminal_launch.c" "$src/userland/runtime/src/desktop_entry.c" \
    "$src/userland/runtime/src/launch.c" -o "$work/launch"
"$work/launch" "$src/packages/arch/reliefos-desktop/org.reliefos.St.desktop"
printf 'ok - terminal desktop entry launched with GIO, literal argv and bounded argument count\n'
