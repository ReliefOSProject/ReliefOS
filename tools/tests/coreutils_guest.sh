#!/bin/bash
# Exercise file/locale semantics through the deployed GNU tools.
set -euo pipefail
export LC_ALL=C.UTF-8
pacman -Q coreutils
pacman -Qo /usr/bin/ls /usr/bin/cp /usr/bin/sort /usr/bin/stat
ls --version | sed -n '1p' | grep -F 'GNU coreutils'
fixture=$(mktemp -d)
trap 'rm -rf -- "$fixture"' EXIT
printf 'beta\nalpha\nalpha\n' > "$fixture/input"
printf 'alpha\nbeta\n' > "$fixture/expected"
sort -u -- "$fixture/input" > "$fixture/actual"
cmp -- "$fixture/actual" "$fixture/expected"
cp -- "$fixture/actual" "$fixture/结果"
test "$(stat -c %s -- "$fixture/结果")" -eq 11
ln -- "$fixture/结果" "$fixture/hardlink"
test "$(stat -c %i -- "$fixture/结果")" = "$(stat -c %i -- "$fixture/hardlink")"
sha256sum "$fixture/结果" | (cd "$fixture" && sha256sum --check -)
printf '[coreutils] GNU command and package checks complete\n'
