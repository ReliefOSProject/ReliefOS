#!/bin/bash
# Package the installed ReliefOS boot utilities.
set -euo pipefail
source_root=$1
output=$2
builddir=$output/arch-boot
packages=$output/packages/arch
mkdir -p -- "$builddir" "$packages"
pending=$(mktemp -d "$packages/.reliefos-boot.XXXXXXXX")
trap 'rm -rf -- "$pending"' EXIT

export RELIEFOS_SOURCE_ROOT=$source_root
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$source_root" show -s --format=%ct HEAD)}
makepkg --dir "$source_root/packages/arch/reliefos-boot" --nocolor --nosign --nodeps \
    BUILDDIR="$builddir" SRCDEST="$builddir" PKGDEST="$pending"

shopt -s nullglob
archives=("$pending"/reliefos-boot-*-any.pkg.tar.zst)
if (( ${#archives[@]} != 1 )); then
    echo 'reliefos-boot: expected one architecture-independent package' >&2
    exit 1
fi
archive=${archives[0]}
expected=1.${RELIEFOS_KERNEL_PACKAGE_SEQUENCE:?missing package sequence}-1
[[ $(pacman -Qp -- "$archive") == "reliefos-boot $expected" ]] || {
    echo 'reliefos-boot: package metadata disagrees with the sequence' >&2
    exit 1
}
for entry in reliefos-mkinitramfs reliefos-boot-preflight; do
    bsdtar -xOf "$archive" "usr/bin/$entry" > "$pending/entry"
    cmp -- "$source_root/packages/arch/reliefos-boot/$entry" "$pending/entry"
done
target=$packages/${archive##*/}
if [[ -e $target || -L $target ]]; then
    if [[ ! -f $target || -L $target ]] || ! cmp -s -- "$archive" "$target"; then
        echo 'reliefos-boot: existing package with the same identity has different contents' >&2
        exit 1
    fi
else
    mv -- "$archive" "$target"
fi
printf '%s\n' "${target##*/}" > "$pending/current"
mv -fT -- "$pending/current" "$packages/reliefos-boot-current"
printf 'reliefos-boot package: %s\n' "$target"
