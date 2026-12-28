#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
src=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
mkdir -p "$src/out/tmp"
work=$(mktemp -d "${TMPDIR:-$src/out/tmp}/reliefmind-test.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT HUP INT TERM
app="$src/userland/apps/reliefmind"
"${HOSTCXX:-c++}" -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -I"$app" "$src/tests/host/test_reliefmind.cpp" \
    "$app/assessment.cpp" "$app/questionnaires.cpp" "$app/history.cpp" \
    -lsqlite3 -o "$work/check"
"$work/check" "$work/state"
bash -euc '
    source "$1/tools/build/arch-guest-packages.sh"
    for profile in icewm xfce; do
        reliefos_guest_packages "$profile"
        [[ " ${guest_packages[*]} " == *" rpr/reliefos-reliefmind "* ]]
    done
    for profile in installer console; do
        reliefos_guest_packages "$profile"
        [[ " ${guest_packages[*]} " != *" rpr/reliefos-reliefmind "* ]]
    done
' bash "$src"
if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate "$app/reliefmind.desktop"
fi
printf '%s\n' 'PASS ReliefMind scoring, private history and installed desktop profiles'
