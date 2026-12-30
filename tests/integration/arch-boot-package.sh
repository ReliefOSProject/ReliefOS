#!/bin/bash
# Exercise the boot package's installed glibc executable with the built runtime.
set -euo pipefail

package=$(realpath -e -- "$1")
runtime=$(realpath -e -- "$2")
runtime_version=${3:?expected installed runtime version}
work=$(mktemp -d "${TMPDIR:-/tmp}/reliefos-boot-package.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT

bsdtar -xOf "$package" .PKGINFO | grep -Fxq 'arch = x86_64' || {
    echo 'reliefos-boot: package does not identify the x86_64 executable' >&2
    exit 1
}
bsdtar -xOf "$package" .PKGINFO | grep -Fxq "depend = libreliefos>=$runtime_version" || {
    echo 'reliefos-boot: package does not require its matching runtime version' >&2
    exit 1
}
bsdtar -xOf "$package" .PKGINFO | grep -Fxq 'depend = diffutils' || {
    echo 'reliefos-boot: package does not require diffutils for bundle verification' >&2
    exit 1
}
bsdtar -xOf "$package" .PKGINFO | grep -Fxq 'depend = systemd' || {
    echo 'reliefos-boot: package does not require systemd for boot confirmation' >&2
    exit 1
}
bsdtar -xf "$package" -C "$work"
bundle=$work/usr/libexec/reliefos/kernel-bundle
[[ -f $bundle && -x $bundle && ! -L $bundle ]] || {
    echo 'reliefos-boot: packaged kernel-bundle executable is missing' >&2
    exit 1
}
[[ -L $work/usr/bin/reliefos-kernel-bundle && $(readlink "$work/usr/bin/reliefos-kernel-bundle") == ../libexec/reliefos/kernel-bundle ]]
[[ -x $work/usr/bin/reliefos-mkbundle && ! -L $work/usr/bin/reliefos-mkbundle ]]
cmp -- "$work/usr/lib/dracut/dracut.conf.d/40-reliefos-early-firmware.conf" \
    "$(dirname -- "${BASH_SOURCE[0]}")/../../packages/arch/reliefos-boot/40-reliefos-early-firmware.conf"
cmp -- "$work/usr/lib/reliefos/initramfs/59-reliefos-block-state.rules" \
    "$(dirname -- "${BASH_SOURCE[0]}")/../../packages/arch/reliefos-boot/59-reliefos-block-state.rules"
[[ -x $work/usr/bin/reliefos-boot-preflight && ! -L $work/usr/bin/reliefos-boot-preflight ]]
[[ -x $work/usr/bin/reliefos-boot-update && ! -L $work/usr/bin/reliefos-boot-update ]]
[[ -x $work/usr/bin/reliefos-kernel-prune && ! -L $work/usr/bin/reliefos-kernel-prune ]]
[[ -s $work/usr/share/libalpm/hooks/60-reliefos-boot-preflight.hook ]]
cmp -- "$work/usr/share/libalpm/hooks/60-reliefos-boot-preflight.hook" \
    "$(dirname -- "${BASH_SOURCE[0]}")/../../packages/arch/reliefos-boot/60-reliefos-boot-preflight.hook"
[[ -s $work/usr/share/libalpm/hooks/90-reliefos-boot-update.hook ]]
[[ -s $work/usr/lib/systemd/system/reliefos-boot-confirm.service ]]
[[ -x $work/usr/libexec/reliefos/modules-load-prepare && ! -L $work/usr/libexec/reliefos/modules-load-prepare ]]
cmp -- "$work/usr/libexec/reliefos/modules-load-prepare" \
    "$(dirname -- "${BASH_SOURCE[0]}")/../../packages/arch/reliefos-boot/reliefos-modules-load-prepare"
cmp -- "$work/usr/lib/systemd/system/systemd-modules-load.service.d/10-reliefos-platform.conf" \
    "$(dirname -- "${BASH_SOURCE[0]}")/../../packages/arch/reliefos-boot/systemd-modules-load-reliefos.conf"
cmp -- "$work/usr/lib/systemd/system/systemd-vconsole-setup.service.d/10-reliefos-platform.conf" \
    "$(dirname -- "${BASH_SOURCE[0]}")/../../packages/arch/reliefos-boot/systemd-vconsole-setup-reliefos.conf"
readelf -l "$bundle" > "$work/program-headers"
grep -Eq 'Requesting program interpreter: /lib64/ld-linux-x86-64\.so\.2' "$work/program-headers"
readelf -d "$bundle" > "$work/dynamic"
grep -Eq '\(NEEDED\).*\[libreliefos\.so\.2\]' "$work/dynamic"
grep -Eq '\(NEEDED\).*\[libc\.so\.6\]' "$work/dynamic"
if grep -Eq 'RPATH|RUNPATH|\(NEEDED\).*(musl|mimalloc)' "$work/dynamic"; then
    echo 'unexpected boot executable loader dependency or search path' >&2
    exit 1
fi

set +e
LD_LIBRARY_PATH="$runtime" "$bundle" --inspect "$work" 5.3.4 > "$work/out" 2> "$work/error"
result=$?
set -e
[[ $result == 1 ]] && grep -Fq 'kernel-bundle: --inspect:' "$work/error"
set +e
LD_LIBRARY_PATH="$runtime" "$bundle" --restore-all / > "$work/out" 2> "$work/error"
result=$?
set -e
[[ $result == 77 ]] && grep -Fq 'refusing mutations of a non-ReliefNT host root' "$work/error"

if (( $# == 5 )); then
    LD_LIBRARY_PATH="$runtime" "$bundle" --inspect "$4" "$5" > "$work/identity"
    grep -Fxq "kernel_release=$5" "$work/identity"
fi
printf 'reliefos-boot: packaged glibc bundle executable verified\n'
