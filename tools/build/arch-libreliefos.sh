#!/bin/bash
# Run inside the read-only Arch root. Signing belongs to RPR publication.
set -euo pipefail
source_root=$1
output=$2
profile=$3
jobs=$4
sequence=${RELIEFOS_KERNEL_PACKAGE_SEQUENCE:?missing package sequence}
[[ $sequence =~ ^[1-9][0-9]*$ ]] || { echo 'libreliefos: invalid package sequence' >&2; exit 1; }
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
archive=${archives[0]}
version=$(sed -n 's/^release_version=//p' "$source_root/configs/build-version")
expected=$version-1.$sequence
[[ $(pacman -Qp -- "$archive") == "libreliefos $expected" &&
   ${archive##*/} == "libreliefos-$expected-x86_64.pkg.tar.zst" ]] || {
    echo 'libreliefos: package metadata disagrees with its version and sequence' >&2
    exit 1
}
bash "$source_root/tests/integration/arch-runtime-package.sh" "$archive" "$builddir"
python3 "$source_root/tools/check_licenses.py" "$archive"
target=$packages/${archive##*/}
if [[ -e $target || -L $target ]]; then
    if [[ ! -f $target || -L $target ]] || ! cmp -s -- "$archive" "$target"; then
        echo 'libreliefos: existing package with the same identity has different contents' >&2
        exit 1
    fi
else
    mv -- "$archive" "$target"
fi
printf '%s\n' "${target##*/}" > "$pending/current"
mv -fT -- "$pending/current" "$packages/libreliefos-current"
printf 'libreliefos package: %s\n' "$target"
