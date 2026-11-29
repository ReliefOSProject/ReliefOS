#!/bin/bash
# Package the verified kernel release without replacing another installed release.
set -euo pipefail
export LC_ALL=C
source_root=$1
output=$2
stage=$output/arch-kernel/stage
builddir=$output/arch-kernel/build
packages=$output/packages/arch
tool=$output/host/bin/reliefos-kernel-tools

mkdir -p -- "$builddir" "$packages"
"$tool" arch-kernel-stage "$output/kernel-install" "$stage"
shopt -s nullglob
releases=("$stage"/usr/lib/modules/*)
if (( ${#releases[@]} != 1 )) || [[ ! -d ${releases[0]} || -L ${releases[0]} ]]; then
    echo 'reliefos-kernel: expected one verified release directory' >&2
    exit 1
fi
release=${releases[0]##*/}
abi=$(<"${releases[0]}/module.abi")
if [[ ! ${release,,} =~ ^[a-z0-9][a-z0-9._+-]*$ || ! $abi =~ ^[0-9a-f]{64}$ ]]; then
    echo 'reliefos-kernel: invalid release or ABI' >&2
    exit 1
fi
pending=$(mktemp -d "$packages/.reliefos-kernel.XXXXXXXX")
trap 'rm -rf -- "$pending"' EXIT
export RELIEFOS_KERNEL_RELEASE=$release RELIEFOS_KERNEL_ABI=$abi RELIEFOS_KERNEL_STAGE=$stage
makepkg --dir "$source_root/packages/arch/reliefos-kernel" --nocolor --nosign \
    BUILDDIR="$builddir" SRCDEST="$builddir" PKGDEST="$pending"
archives=("$pending"/reliefos-kernel-*.pkg.tar.zst)
if (( ${#archives[@]} != 1 )); then
    echo 'reliefos-kernel: expected exactly one package archive' >&2
    exit 1
fi
archive=${archives[0]}
expected=reliefos-kernel-${release,,}-${abi}
[[ $(pacman -Qp -- "$archive") == "$expected 1-1" ]] || {
    echo 'reliefos-kernel: package metadata disagrees with the verified release' >&2
    exit 1
}
mkdir -p "$pending/check"
bsdtar -xf "$archive" -C "$pending/check"
diff -qr -- "$stage/usr" "$pending/check/usr" || {
    echo 'reliefos-kernel: package payload differs from the verified stage' >&2
    exit 1
}
target=$packages/${archive##*/}
if [[ -e $target || -L $target ]]; then
    if [[ ! -f $target || -L $target ]] || ! cmp -s -- "$archive" "$target"; then
        echo 'reliefos-kernel: existing package with the same identity has different contents' >&2
        exit 1
    fi
else
    mv -- "$archive" "$target"
fi
printf '%s\n' "${target##*/}" > "$pending/current"
mv -fT -- "$pending/current" "$packages/reliefos-kernel-current"
printf 'reliefos-kernel package: %s\n' "$target"
