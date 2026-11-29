#!/bin/bash
# Verify installation of the generated kernel package in a disposable pacman root.
set -euo pipefail

stage=$(realpath -e -- "$1")
package=$(realpath -e -- "$2")
work=$(mktemp -d "${TMPDIR:-/tmp}/reliefos-kernel-package.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT

shopt -s nullglob
releases=("$stage"/usr/lib/modules/*)
[[ ${#releases[@]} == 1 && -d ${releases[0]} ]]
release=${releases[0]##*/}
abi=$(<"${releases[0]}/module.abi")
name=reliefos-kernel-${release,,}-${abi}
[[ $(pacman -Qp -- "$package") == "$name 1-1" ]]

mkdir -p "$work/root/var/lib/pacman"
printf '[options]\nArchitecture = x86_64\nSigLevel = Never\n' > "$work/pacman.conf"
pacman_options=(--root "$work/root" --dbpath "$work/root/var/lib/pacman"
                --config "$work/pacman.conf" --noconfirm)
pacman "${pacman_options[@]}" -U -- "$package"
pacman "${pacman_options[@]}" -Qkk -- "$name"
diff -qr -- "$stage/usr" "$work/root/usr"
printf 'reliefos-kernel: pacman installation matches the verified stage\n'
