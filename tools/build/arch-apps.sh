#!/bin/bash
# Build and publish the checkout's graphical applications inside the Arch root.
set -euo pipefail
source_root=$1
output=$2
profile=$3
jobs=$4
sequence=${RELIEFOS_KERNEL_PACKAGE_SEQUENCE:?missing package sequence}
[[ $sequence =~ ^[1-9][0-9]*$ ]] || { echo 'reliefos-apps: invalid package sequence' >&2; exit 1; }
builddir=$output/arch-package
packages=$output/packages/arch
mkdir -p "$builddir" "$packages"
pending=$(mktemp -d "$packages/.reliefos-apps.XXXXXXXX")
trap 'rm -rf -- "$pending"' EXIT

export RELIEFOS_SOURCE_ROOT=$source_root RELIEFOS_PACKAGE_PROFILE=$profile
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$source_root" show -s --format=%ct HEAD)}
makepkg --dir "$source_root/packages/arch/reliefos-apps" --nocolor --nosign --nodeps \
    BUILDDIR="$builddir" SRCDEST="$builddir" PKGDEST="$pending" MAKEFLAGS="-j$jobs"

version=$(sed -n 's/^release_version=//p' "$source_root/configs/build-version")
expected=$version-1.$sequence
apps=(calc fileman osver installer packages imageview minesweeper paint relieftodo
      reliefcapture reliefclipboard reliefexcel reliefppt reliefword)
for app in "${apps[@]}"; do
    name=reliefos-$app
    archive=$pending/$name-$expected-x86_64.pkg.tar.zst
    [[ -f $archive && $(pacman -Qp -- "$archive") == "$name $expected" ]] || {
        printf 'reliefos-apps: missing or invalid %s package\n' "$name" >&2
        exit 1
    }
    target=$packages/${archive##*/}
    if [[ -e $target || -L $target ]]; then
        if [[ ! -f $target || -L $target ]] || ! cmp -s -- "$archive" "$target"; then
            printf 'reliefos-apps: existing %s package has different contents\n' "$name" >&2
            exit 1
        fi
    else
        mv -- "$archive" "$target"
    fi
    printf '%s\n' "${target##*/}" > "$pending/$name-current"
done
for app in "${apps[@]}"; do
    mv -fT -- "$pending/reliefos-$app-current" "$packages/reliefos-$app-current"
done
printf 'reliefos-apps: published %s application packages\n' "${#apps[@]}"
