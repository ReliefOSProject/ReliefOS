#!/bin/sh
# Exercise the public targets without downloading packages or creating outputs.
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(mktemp -d)
trap 'rm -rf "$w"' EXIT HUP INT TERM
make -s -C "$src" O="$w/help-output" help > "$w/help"
grep -Fq 'glibc, pacman and systemd' "$w/help"
[ ! -e "$w/help-output" ]
for goal in doctor fetch fetch-check build all installer image-vmdk rootfs rpr-testing sdk release; do
    make -sn -C "$src" O="$w/out" "$goal" > "$w/plan"
    grep -Fq '/tools/build/arch-root.sh' "$w/plan"
    [ ! -e "$w/out" ]
done
