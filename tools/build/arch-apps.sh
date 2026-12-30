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

# Verify and unpack only the required files from the pinned Nuked OPL3
# source. Keep an immutable extraction per input digest for incremental builds.
lock=$source_root/configs/application-sources.lock.json
cache=$output/downloads/application-sources
deps=$output/host/bin/reliefos-deps
sh "$source_root/tools/build/fetch.sh" --deps "$deps" --lock "$lock" --cache "$cache" --verify-only
get() { "$deps" --lock "$lock" --id nuked-opl3 --print "$1"; }
url=$(get url)
digest=$(get sha256)
directory=$(get directory)
mkdir -p -- "$builddir/inputs"
opl=$builddir/inputs/opl3-$digest
if [[ ! -f $opl/opl3.c || ! -f $opl/opl3.h || ! -f $opl/LICENSE ]]; then
    extraction=$(mktemp -d "$builddir/inputs/.opl3.XXXXXXXX")
    trap 'rm -rf -- "$pending" "$extraction"' EXIT
    tar -xf "$cache/${url##*/}" --directory "$extraction" --strip-components=1 \
        --no-same-owner --no-same-permissions "$directory/opl3.c" "$directory/opl3.h" "$directory/LICENSE"
    for file in opl3.c opl3.h LICENSE; do
        [[ -s $extraction/$file && -f $extraction/$file && ! -L $extraction/$file ]] || exit 2
    done
    for file in opl3.c opl3.h LICENSE; do
        install -Dm644 -- "$extraction/$file" "$opl/$file"
    done
fi
export RELIEFOS_OPL3_DIR=$opl
# The split package extracts these verified source tarballs without networking.
for input in novnc websockify; do
    archive=$("$deps" --lock "$lock" --id "$input" --print url)
    case $input in
        novnc) export RELIEFOS_NOVNC_ARCHIVE=$cache/${archive##*/} ;;
        websockify) export RELIEFOS_WEBSOCKIFY_ARCHIVE=$cache/${archive##*/} ;;
    esac
done
export RELIEFOS_SOURCE_ROOT=$source_root RELIEFOS_PACKAGE_PROFILE=$profile
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$source_root" show -s --format=%ct HEAD)}
makepkg --dir "$source_root/packages/arch/reliefos-apps" --nocolor --nosign --nodeps \
    BUILDDIR="$builddir" SRCDEST="$builddir" PKGDEST="$pending" MAKEFLAGS="-j$jobs"

version=$(sed -n 's/^release_version=//p' "$source_root/configs/build-version")
expected=$version-1.$sequence
# shellcheck source=/dev/null
source "$source_root/tools/build/arch-guest-packages.sh"
reliefos_application_packages || exit 2
for name in "${application_packages[@]}"; do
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
for name in "${application_packages[@]}"; do
    mv -fT -- "$pending/$name-current" "$packages/$name-current"
done
printf 'reliefos-apps: published %s application packages\n' "${#application_packages[@]}"
