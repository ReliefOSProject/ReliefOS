#!/bin/bash
# Build desktop packages and Xorg drivers against the build root's SDK.
set -euo pipefail
operation=$1
source_root=$2
output=$3
jobs=$4
downloads=$output/downloads/desktop
builddir=$output/arch-desktop
packages=$output/packages/arch
recipes=$source_root/packages/arch
driver_packages=(xf86-video-fbdev xf86-input-evdev xf86-input-libinput)
source_packages=(reliefos-st "${driver_packages[@]}")
mkdir -p -- "$downloads" "$builddir"

if [[ $operation == fetch ]]; then
    for package in "${source_packages[@]}"; do
        makepkg --dir "$recipes/$package" --nocolor --verifysource \
            BUILDDIR="$builddir" SRCDEST="$downloads" PKGDEST="$builddir"
    done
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
# The SDK image supplies build dependencies. pacman checks the matching runtime
# server dependency when installing these packages into the guest.
for package in "${driver_packages[@]}"; do
    "${makepkg[@]}" --nodeps --dir "$recipes/$package"
done
# Only package() runs for the policy package. Its dependencies are installed
# by pacman in the guest, not in the offline build environment.
"${makepkg[@]}" --dir "$recipes/reliefos-desktop" --nodeps

shopt -s nullglob
archives=()
for package in reliefos-st:x86_64 xf86-video-fbdev:x86_64 xf86-input-evdev:x86_64 xf86-input-libinput:x86_64 reliefos-desktop:any; do
    name=${package%:*}
    arch=${package#*:}
    candidates=("$pending/$name"-*-"$arch".pkg.tar.zst)
    if (( ${#candidates[@]} != 1 )); then
        printf 'arch-desktop: expected one %s package\n' "$name" >&2
        exit 1
    fi
    archives+=("${candidates[0]##*/}")
done
for archive in "${archives[@]}"; do
    mv -fT -- "$pending/$archive" "$packages/$archive"
    printf 'arch-desktop: %s\n' "$packages/$archive"
done
for archive in "$packages"/reliefos-st-*-x86_64.pkg.tar.zst{,.sig} \
    "$packages"/xf86-video-fbdev-*-x86_64.pkg.tar.zst{,.sig} \
    "$packages"/xf86-input-evdev-*-x86_64.pkg.tar.zst{,.sig} \
    "$packages"/xf86-input-libinput-*-x86_64.pkg.tar.zst{,.sig} \
    "$packages"/reliefos-desktop-*-any.pkg.tar.zst{,.sig}; do
    case " ${archives[*]} " in
        *" ${archive##*/} "*) ;;
        *) rm -f -- "$archive" ;;
    esac
done
