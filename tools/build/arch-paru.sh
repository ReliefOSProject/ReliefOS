#!/bin/bash
# Run inside the Arch root, with downloads permitted only during arch-fetch.
set -euo pipefail
operation=$1
source_root=$2
output=$3
jobs=$4
downloads=$output/downloads/paru
builddir=$output/arch-paru
recipe=$source_root/packages/arch/paru
export CARGO_HOME=$downloads/cargo CARGO_TARGET_DIR=$builddir/target CARGO_BUILD_JOBS=$jobs
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$source_root" show -s --format=%ct HEAD)}
mkdir -p -- "$downloads" "$builddir"
makepkg=(makepkg --dir "$recipe" --nocolor --nosign --cleanbuild
    BUILDDIR="$builddir" SRCDEST="$downloads")

case $operation in
    fetch)
        "${makepkg[@]}" --nobuild
        exit
        ;;
    build) export CARGO_NET_OFFLINE=true ;;
    *) printf 'paru: unknown operation %s\n' "$operation" >&2; exit 2 ;;
esac

packages=$output/packages/arch
mkdir -p -- "$packages"
pending=$(mktemp -d "$packages/.paru.XXXXXXXX")
trap 'rm -rf -- "$pending"' EXIT
"${makepkg[@]}" PKGDEST="$pending"

shopt -s nullglob
archives=("$pending"/paru-*-x86_64.pkg.tar.zst)
if (( ${#archives[@]} != 1 )); then
    echo 'paru: expected one x86_64 package' >&2
    exit 1
fi
archive=${archives[0]}
pacman -Qp -- "$archive"
alpm=$(pkg-config --modversion libalpm)
bsdtar -xOf "$archive" .PKGINFO > "$pending/pkginfo"
grep -Fxq "depend = libalpm.so=${alpm%%.*}-64" "$pending/pkginfo"
bsdtar -xOf "$archive" usr/bin/paru > "$pending/paru"
chmod 755 "$pending/paru"
"$pending/paru" --version | grep -E '^paru v.+ - libalpm v[0-9]'
published=$packages/${archive##*/}
mv -fT -- "$archive" "$published"
for stale in "$packages"/paru-*-x86_64.pkg.tar.zst{,.sig}; do
    [[ $stale == "$published" ]] || rm -f -- "$stale"
done
printf 'paru package: %s\n' "$published"
