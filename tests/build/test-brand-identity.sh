#!/bin/sh
# Check the installed system identity and the published filesystem ABI.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd -P)
tmp_root=${TMPDIR:-$root/out/tmp}
mkdir -p "$tmp_root"
work=$(mktemp -d "$tmp_root/reliefos-brand.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM

bash -s -- "$root" "$work" <<'BASH'
set -euo pipefail
root=$1
work=$2
export RELIEFOS_SOURCE_ROOT=$root
pkgdir=$work/package
startdir=$root/packages/arch/reliefos-filesystem
srcdir=$startdir
mkdir -p "$pkgdir"
source "$startdir/PKGBUILD"
package
release=$pkgdir/usr/lib/reliefos/os-release
[[ $(readlink "$pkgdir/etc/os-release") == ../usr/lib/reliefos/os-release ]]
grep -qx 'NAME="ReliefOS"' "$release"
grep -qx 'PRETTY_NAME="ReliefOS"' "$release"
grep -qx 'ID=reliefos' "$release"
grep -qx 'ID_LIKE=arch' "$release"
grep -qx "VERSION_ID=$pkgver" "$release"
[[ " ${depends[*]} " == *' filesystem '* ]]
[[ " ${depends[*]} " == *' systemd '* ]]
test -f "$pkgdir/usr/lib/systemd/network/89-reliefos-wired.network"
test -f "$pkgdir/usr/share/licenses/$pkgname/LICENSE"
BASH

layout=$root/include/reliefos/layout.h
rootfs=$root/kernel/reliefnt/include/uapi/reliefos/rootfs.h
grep -Fq 'RELIEFOS_PATH_GLIBC_INTERP "/lib64/ld-linux-x86-64.so.2"' "$layout"
grep -Fq 'X("/bin", "usr/bin")' "$rootfs"
grep -Fq 'X("/lib", "usr/lib")' "$rootfs"
grep -Fq 'X("/usr/sbin", "bin")' "$rootfs"
grep -Fq 'menuentry "ReliefOS"' "$root/boot/grub/grub.cfg"
grep -Fq 'menuentry "Install ReliefOS"' "$root/boot/grub/arch-installer.cfg"
test -f "$root/packages/arch/reliefos-apps/PKGBUILD"
test -f "$root/packages/arch/reliefos-boot/PKGBUILD"
printf 'ReliefOS identity, merged-usr layout and package entry points passed\n'
