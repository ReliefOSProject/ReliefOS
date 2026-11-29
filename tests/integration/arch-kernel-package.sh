#!/bin/bash
# Verify installation of the generated kernel package in a disposable pacman root.
set -euo pipefail

stage=$(realpath -e -- "$1")
package=$(realpath -e -- "$2")
update_package=$(realpath -e -- "$3")
work=$(mktemp -d "${TMPDIR:-/tmp}/reliefos-kernel-package.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT

shopt -s nullglob
releases=("$stage"/usr/lib/modules/*)
[[ ${#releases[@]} == 1 && -d ${releases[0]} ]]
release=${releases[0]##*/}
abi=$(<"${releases[0]}/module.abi")
for index in modules.dep modules.dep.bin modules.alias modules.alias.bin modules.symbols modules.symbols.bin; do
    test -f "${releases[0]}/$index"
done
test -f "${releases[0]}/modules-load.d/reliefnt-platform.conf"
name=reliefos-kernel-${release,,}-${abi}
[[ $(pacman -Qp -- "$package") == "$name 1-1" ]]
update=$(pacman -Qp -- "$update_package")
[[ $update == 'reliefos-kernel '* ]]
[[ $(vercmp "${update#reliefos-kernel }" 0-1) == 1 ]]
bsdtar -xOf "$update_package" .PKGINFO > "$work/update.info"
[[ $(grep -c '^depend = ' "$work/update.info") == 1 ]]
grep -Fxq "depend = $name=1-1" "$work/update.info"
bsdtar -xOf "$update_package" usr/lib/reliefos/kernel/current-release > "$work/current-release"
printf '%s\n' "$release" > "$work/expected-release"
cmp -- "$work/expected-release" "$work/current-release"

# A prior kernel remains installed when pacman updates the fixed-name package.
mkdir -p "$work/previous/usr/lib/modules/previous" "$work/previous-meta"
printf 'previous kernel\n' > "$work/previous/usr/lib/modules/previous/kernel.sys"
cat > "$work/previous/.PKGINFO" <<'PKG'
pkgname = reliefos-kernel-previous
pkgbase = reliefos-kernel-previous
pkgver = 1-1
arch = x86_64
size = 16
PKG
cat > "$work/previous-meta/.PKGINFO" <<'PKG'
pkgname = reliefos-kernel
pkgbase = reliefos-kernel
pkgver = 0-1
arch = x86_64
size = 0
depend = reliefos-kernel-previous=1-1
PKG
tar -czf "$work/previous.pkg.tar.gz" -C "$work/previous" .PKGINFO usr
tar -czf "$work/previous-meta.pkg.tar.gz" -C "$work/previous-meta" .PKGINFO

mkdir -p "$work/root/var/lib/pacman"
printf '[options]\nArchitecture = x86_64\nSigLevel = Never\n' > "$work/pacman.conf"
pacman_options=(--root "$work/root" --dbpath "$work/root/var/lib/pacman"
                --config "$work/pacman.conf" --noconfirm)
pacman "${pacman_options[@]}" -U -- "$work/previous.pkg.tar.gz" "$work/previous-meta.pkg.tar.gz"
pacman "${pacman_options[@]}" -U -- "$package" "$update_package"
pacman "${pacman_options[@]}" -Qkk -- "$name"
[[ $(pacman "${pacman_options[@]}" -Q reliefos-kernel) == "$update" ]]
pacman "${pacman_options[@]}" -Q reliefos-kernel-previous
test -s "$work/root/usr/lib/modules/previous/kernel.sys"
cmp -- "$work/expected-release" "$work/root/usr/lib/reliefos/kernel/current-release"
[[ $(pacman "${pacman_options[@]}" -Qoq -- "$work/root/usr/lib/reliefos/kernel/current-release") == reliefos-kernel ]]
diff -qr -- "${releases[0]}" "$work/root/usr/lib/modules/$release"
printf 'reliefos-kernel: pacman updated the fixed package and retained the previous kernel\n'
