#!/bin/bash
# Package the vendor identity without replacing any Arch filesystem files.
set -euo pipefail
source_root=$1
output=$2
builddir=$output/arch-filesystem
packages=$output/packages/arch
mkdir -p -- "$builddir" "$packages"
pending=$(mktemp -d "$packages/.reliefos-filesystem.XXXXXXXX")
trap 'rm -rf -- "$pending"' EXIT

export RELIEFOS_SOURCE_ROOT=$source_root
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$source_root" show -s --format=%ct HEAD)}
makepkg --dir "$source_root/packages/arch/reliefos-filesystem" --nocolor --nosign \
    BUILDDIR="$builddir" SRCDEST="$builddir" PKGDEST="$pending"

shopt -s nullglob
archives=("$pending"/reliefos-filesystem-*-any.pkg.tar.zst)
if (( ${#archives[@]} != 1 )); then
    echo 'reliefos-filesystem: expected one architecture-independent package' >&2
    exit 1
fi
mv -fT -- "${archives[0]}" "$packages/${archives[0]##*/}"
printf 'reliefos-filesystem package: %s/%s\n' "$packages" "${archives[0]##*/}"
