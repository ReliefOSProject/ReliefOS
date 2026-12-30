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
"$tool" arch-kernel-stage "$output/kernel-install" "$stage" "$(command -v modinfo)" "$(command -v depmod)"
shopt -s nullglob
releases=("$stage"/usr/lib/modules/*)
if (( ${#releases[@]} != 1 )) || [[ ! -d ${releases[0]} || -L ${releases[0]} ]]; then
    echo 'reliefos-kernel: expected one verified release directory' >&2
    exit 1
fi
release=${releases[0]##*/}
abi=$(<"${releases[0]}/module.abi")
sequence=${RELIEFOS_KERNEL_PACKAGE_SEQUENCE:?missing kernel package sequence}
if [[ ! ${release,,} =~ ^[a-z0-9][a-z0-9._+-]*$ || ! $abi =~ ^[0-9a-f]{64}$ ]]; then
    echo 'reliefos-kernel: invalid release or ABI' >&2
    exit 1
fi
[[ $sequence =~ ^[1-9][0-9]*$ ]] || { echo 'reliefos-kernel: invalid package sequence' >&2; exit 1; }
pending=$(mktemp -d "$packages/.reliefos-kernel.XXXXXXXX")
trap 'rm -rf -- "$pending"' EXIT
export RELIEFOS_KERNEL_RELEASE=$release RELIEFOS_KERNEL_ABI=$abi RELIEFOS_KERNEL_STAGE=$stage
mkdir -p -- "$pending/payload" "$pending/update"
SOURCE_DATE_EPOCH=${KERNEL_SOURCE_DATE_EPOCH:?missing kernel build epoch} \
makepkg --dir "$source_root/packages/arch/reliefos-kernel" --nocolor --nosign \
    BUILDDIR="$builddir" SRCDEST="$builddir" PKGDEST="$pending/payload"
archives=("$pending/payload"/reliefos-kernel-*.pkg.tar.zst)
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
export RELIEFOS_KERNEL_PACKAGE_SEQUENCE=$sequence RELIEFOS_KERNEL_DEPENDENCY="$expected=1-1"
makepkg --dir "$source_root/packages/arch/reliefos-kernel-update" --nocolor --nosign --nodeps \
    BUILDDIR="$builddir" SRCDEST="$builddir" PKGDEST="$pending/update"
updates=("$pending/update"/reliefos-kernel-*.pkg.tar.zst)
if (( ${#updates[@]} != 1 )); then
    echo 'reliefos-kernel: expected exactly one update package' >&2
    exit 1
fi
update=${updates[0]}
[[ $(pacman -Qp -- "$update") == "reliefos-kernel 1.$sequence-1" ]] || {
    echo 'reliefos-kernel: update package metadata disagrees with the sequence' >&2
    exit 1
}
metadata=$(bsdtar -xOf "$update" .PKGINFO)
[[ $(grep '^depend = ' <<< "$metadata") == "depend = $expected=1-1" ]] || {
    echo 'reliefos-kernel: update package does not depend on the verified kernel' >&2
    exit 1
}
bsdtar -xOf "$update" usr/lib/reliefos/kernel/current-release > "$pending/current-release"
printf '%s\n' "$release" > "$pending/expected-release"
cmp -- "$pending/expected-release" "$pending/current-release" || {
    echo 'reliefos-kernel: update package release does not match the verified kernel' >&2
    exit 1
}

python3 "$source_root/tools/check_licenses.py" "$archive" "$update"
for file in "$archive" "$update"; do
    target=$packages/${file##*/}
    if [[ -e $target || -L $target ]]; then
        if [[ ! -f $target || -L $target ]] || ! cmp -s -- "$file" "$target"; then
            echo 'reliefos-kernel: existing package with the same identity has different contents' >&2
            exit 1
        fi
    fi
done
for file in "$archive" "$update"; do
    target=$packages/${file##*/}
    if [[ ! -e $target ]]; then mv -- "$file" "$target"; fi
done
printf '%s\n%s\n' "${archive##*/}" "${update##*/}" > "$pending/current"
mv -fT -- "$pending/current" "$packages/reliefos-kernel-current"
printf 'reliefos-kernel packages: %s %s\n' "${archive##*/}" "${update##*/}"
