#!/bin/bash
# Build the desktop policy and st packages without guest-only build dependencies.
set -euo pipefail
operation=$1
source_root=$2
output=$3
jobs=$4
downloads=$output/downloads/desktop
builddir=$output/arch-desktop
packages=$output/packages/arch
recipes=$source_root/packages/arch
mkdir -p -- "$downloads" "$builddir"

if [[ $operation == fetch ]]; then
    makepkg --dir "$recipes/reliefos-st" --nocolor --verifysource \
        BUILDDIR="$builddir" SRCDEST="$downloads" PKGDEST="$builddir"
    exit
fi
[[ $operation == build ]] || { printf 'arch-desktop: unknown operation %s\n' "$operation" >&2; exit 2; }

mkdir -p -- "$packages"
pending=$(mktemp -d "$packages/.arch-desktop.XXXXXXXX")
trap 'rm -rf -- "$pending"' EXIT
export RELIEFOS_SOURCE_ROOT=$source_root
export MAKEFLAGS="-j$jobs"
makepkg=(makepkg --nocolor --nosign --cleanbuild
    BUILDDIR="$builddir" SRCDEST="$downloads" PKGDEST="$pending")
"${makepkg[@]}" --dir "$recipes/reliefos-st"
# Only package() runs for the policy package. Its dependencies are installed
# by pacman in the guest, not in the offline build environment.
"${makepkg[@]}" --dir "$recipes/reliefos-desktop" --nodeps

shopt -s nullglob
term=("$pending"/reliefos-st-*-x86_64.pkg.tar.zst)
desktop=("$pending"/reliefos-desktop-*-any.pkg.tar.zst)
if (( ${#term[@]} != 1 || ${#desktop[@]} != 1 )); then
    printf 'arch-desktop: expected one terminal and one desktop package\n' >&2
    exit 1
fi
for archive in "${term[0]}" "${desktop[0]}"; do
    mv -fT -- "$archive" "$packages/${archive##*/}"
    printf 'arch-desktop: %s\n' "$packages/${archive##*/}"
done
for archive in "$packages"/reliefos-st-*-x86_64.pkg.tar.zst{,.sig} \
    "$packages"/reliefos-desktop-*-any.pkg.tar.zst{,.sig}; do
    case ${archive##*/} in
        "${term[0]##*/}"|"${desktop[0]##*/}") ;;
        *) rm -f -- "$archive" ;;
    esac
done
