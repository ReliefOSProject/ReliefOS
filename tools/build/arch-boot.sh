#!/bin/bash
# Package the installed ReliefOS boot utilities.
set -euo pipefail
source_root=$1
output=$2
profile=$3
jobs=$4
builddir=$output/arch-boot
packages=$output/packages/arch
runtime_build=$output/arch-package/kbuild
mkdir -p -- "$builddir" "$packages"
runtime_pointer=$packages/libreliefos-current
[[ -f $runtime_pointer && ! -L $runtime_pointer ]] || { echo 'reliefos-boot: missing runtime package pointer' >&2; exit 1; }
mapfile -t runtime_packages < "$runtime_pointer"
runtime_pattern='^libreliefos-([0-9][A-Za-z0-9._+]*)-([0-9]+(\.[0-9]+)?)-x86_64\.pkg\.tar\.zst$'
[[ ${#runtime_packages[@]} == 1 && ${runtime_packages[0]} =~ $runtime_pattern ]] || {
    echo 'reliefos-boot: invalid runtime package pointer' >&2
    exit 1
}
runtime=$packages/${runtime_packages[0]}
runtime_version=${BASH_REMATCH[1]}-${BASH_REMATCH[2]}
[[ -f $runtime && ! -L $runtime && $(pacman -Qp -- "$runtime") == "libreliefos $runtime_version" ]] || {
    echo 'reliefos-boot: invalid runtime package' >&2
    exit 1
}
pending=$(mktemp -d "$packages/.reliefos-boot.XXXXXXXX")
trap 'rm -rf -- "$pending"' EXIT

export RELIEFOS_SOURCE_ROOT=$source_root RELIEFOS_GLIBC_BUILD_ROOT=$runtime_build/glibc
export RELIEFOS_GLIBC_RUNTIME_VERSION=$runtime_version
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$source_root" show -s --format=%ct HEAD)}
make -C "$source_root" --no-print-directory -j"$jobs" O="$runtime_build" ARCH=x86_64 \
    PROFILE="$profile" glibc-boot
bsdtar -xOf "$runtime" usr/lib/libreliefos.so.2 > "$pending/runtime.so"
cmp -- "$RELIEFOS_GLIBC_BUILD_ROOT/lib/libreliefos.so.2" "$pending/runtime.so" || {
    echo 'reliefos-boot: packaged runtime differs from the build runtime' >&2
    exit 1
}
makepkg --dir "$source_root/packages/arch/reliefos-boot" --nocolor --nosign --nodeps \
    BUILDDIR="$builddir" SRCDEST="$builddir" PKGDEST="$pending"

shopt -s nullglob
archives=("$pending"/reliefos-boot-*-x86_64.pkg.tar.zst)
if (( ${#archives[@]} != 1 )); then
    echo 'reliefos-boot: expected one x86_64 package' >&2
    exit 1
fi
archive=${archives[0]}
sequence=${RELIEFOS_KERNEL_PACKAGE_SEQUENCE:?missing package sequence}
archive_pattern='^reliefos-boot-(1\.'$sequence'-[1-9][0-9]*(\.[0-9]+)?)-x86_64\.pkg\.tar\.zst$'
[[ ${archive##*/} =~ $archive_pattern &&
   $(pacman -Qp -- "$archive") == "reliefos-boot ${BASH_REMATCH[1]}" ]] || {
    echo 'reliefos-boot: package metadata disagrees with the sequence' >&2
    exit 1
}
for entry in reliefos-mkinitramfs reliefos-mkbundle reliefos-boot-preflight reliefos-boot-update reliefos-kernel-prune; do
    bsdtar -xOf "$archive" "usr/bin/$entry" > "$pending/entry"
    cmp -- "$source_root/packages/arch/reliefos-boot/$entry" "$pending/entry"
done
bsdtar -xOf "$archive" usr/lib/dracut/dracut.conf.d/40-reliefos-early-firmware.conf > "$pending/firmware.conf"
cmp -- "$source_root/packages/arch/reliefos-boot/40-reliefos-early-firmware.conf" "$pending/firmware.conf"
bsdtar -xOf "$archive" usr/share/libalpm/hooks/90-reliefos-boot-update.hook > "$pending/hook"
cmp -- "$source_root/packages/arch/reliefos-boot/90-reliefos-boot-update.hook" "$pending/hook"
bsdtar -xOf "$archive" usr/lib/systemd/system/reliefos-boot-confirm.service > "$pending/service"
cmp -- "$source_root/packages/arch/reliefos-boot/reliefos-boot-confirm.service" "$pending/service"
bsdtar -xOf "$archive" usr/libexec/reliefos/kernel-bundle > "$pending/kernel-bundle"
cmp -- "$RELIEFOS_GLIBC_BUILD_ROOT/bin/kernel-bundle" "$pending/kernel-bundle"
TMPDIR="$builddir" bash "$source_root/tests/integration/arch-boot-package.sh" \
    "$archive" "$RELIEFOS_GLIBC_BUILD_ROOT/lib" "$runtime_version"
target=$packages/${archive##*/}
if [[ -e $target || -L $target ]]; then
    if [[ ! -f $target || -L $target ]] || ! cmp -s -- "$archive" "$target"; then
        echo 'reliefos-boot: existing package with the same identity has different contents' >&2
        exit 1
    fi
else
    mv -- "$archive" "$target"
fi
printf '%s\n' "${target##*/}" > "$pending/current"
mv -fT -- "$pending/current" "$packages/reliefos-boot-current"
printf 'reliefos-boot package: %s\n' "$target"
