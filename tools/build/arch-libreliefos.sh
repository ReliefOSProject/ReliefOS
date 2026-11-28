#!/bin/bash
# Run inside the read-only Arch root. Signing belongs to RPR publication.
set -euo pipefail
source_root=$1
output=$2
profile=$3
jobs=$4
builddir=$output/arch-package
packages=$output/packages/arch
mkdir -p "$builddir" "$packages"
pending=$(mktemp -d "$packages/.libreliefos.XXXXXXXX")
trap 'rm -rf -- "$pending"' EXIT

export RELIEFOS_SOURCE_ROOT=$source_root RELIEFOS_PACKAGE_PROFILE=$profile
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$source_root" show -s --format=%ct HEAD)}
makepkg --dir "$source_root/packages/arch/libreliefos" --nocolor --nosign \
    BUILDDIR="$builddir" SRCDEST="$builddir" PKGDEST="$pending" MAKEFLAGS="-j$jobs"

shopt -s nullglob
archives=("$pending"/libreliefos-*.pkg.tar.zst)
if [[ ${#archives[@]} != 1 ]]; then
    printf 'libreliefos: expected exactly one .pkg.tar.zst archive\n' >&2
    exit 1
fi
bash "$source_root/tests/integration/arch-runtime-package.sh" "${archives[0]}" "$builddir"
mv -f -- "${archives[0]}" "$packages/"
printf 'libreliefos package: %s/%s\n' "$packages" "${archives[0]##*/}"
