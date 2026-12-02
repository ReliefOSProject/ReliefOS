#!/bin/bash
# Package the vendor identity and wired network defaults.
set -euo pipefail
source_root=$1
output=$2
builddir=$output/arch-filesystem
packages=$output/packages/arch
mkdir -p -- "$builddir" "$packages"
pending=$(mktemp -d "$packages/.reliefos-filesystem.XXXXXXXX")
trap 'rm -rf -- "$pending"' EXIT

export RELIEFOS_SOURCE_ROOT=$source_root
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git -c core.commitGraph=false -C "$source_root" show -s --format=%ct HEAD)}
# The recipe only stages files; pacman resolves its runtime dependencies in the guest.
makepkg --dir "$source_root/packages/arch/reliefos-filesystem" --nocolor --nosign --nodeps \
    BUILDDIR="$builddir" SRCDEST="$builddir" PKGDEST="$pending"

shopt -s nullglob
archives=("$pending"/reliefos-filesystem-*-any.pkg.tar.zst)
if (( ${#archives[@]} != 1 )); then
    echo 'reliefos-filesystem: expected one architecture-independent package' >&2
    exit 1
fi
# Stage on the publication filesystem so rename replaces a complete archive.
# A failed makepkg or rename leaves all previously published bytes intact.
published=$packages/${archives[0]##*/}
mv -fT -- "${archives[0]}" "$published"
# Only a successfully published archive invalidates old packages and signatures.
stale=("$packages"/reliefos-filesystem-*-any.pkg.tar.zst
       "$packages"/reliefos-filesystem-*-any.pkg.tar.zst.sig)
for archive in "${stale[@]}"; do
    if [[ $archive != "$published" ]]; then
        rm -f -- "$archive"
    fi
done
printf 'reliefos-filesystem package: %s/%s\n' "$packages" "${archives[0]##*/}"
