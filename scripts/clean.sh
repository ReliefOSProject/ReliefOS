#!/bin/sh
# Remove only known, regenerable build products from an owned output.
set -eu
target=${O:?missing output directory}
src=${SRC:?missing source directory}
keep=${KEEP_CONFIG:-1}
refuse() { printf 'clean: %s\n' "$*" >&2; exit 1; }

resolved=$(realpath -ms -- "$target") || refuse 'cannot resolve O'
[ "$(realpath -m -- "$target")" = "$resolved" ] || refuse 'O contains a symlink'
case $src/ in "$resolved/"*|"$resolved"/*) refuse 'O contains the checkout' ;; esac
[ "$resolved" != / ] || refuse 'O is the filesystem root'
[ -e "$resolved" ] || exit 0
[ -d "$resolved" ] || refuse 'O is not a directory'
exec 9< "$resolved"
flock -n 9 || refuse 'O is in use by the Arch build'

arch="$resolved/.reliefos-arch-root"
native="$resolved/.reliefos-out"
found=0
for marker in "$arch" "$native"; do
    [ ! -L "$marker" ] || refuse 'symlinked ownership marker'
    [ -e "$marker" ] || continue
    [ -f "$marker" ] || refuse 'invalid ownership marker'
    case $marker in
        "$arch") expected="reliefos-arch-root version=1 root=$src" ;;
        "$native") expected="reliefos-build-out version=1 root=$src" ;;
    esac
    # Native Kbuild inside this owned Arch root sees the same source bind path
    # as the host, and records the same checkout in its marker.
    [ "$(cat "$marker")" = "$expected" ] || refuse 'O belongs to another checkout'
    found=1
done
[ "$found" = 1 ] || refuse 'O has no ReliefOS ownership marker'
if [ -f "$native" ]; then
    RELIEFOS_BUILD_OWNER= sh "$src/scripts/build-lock.sh" acquire "$resolved/.build-lock" "$resolved" >/dev/null ||
        refuse 'O is in use by a native build'
fi

# Preserve downloads, signed RPR generations (including their package archives),
# and unfamiliar files. Do not remove the ownership or lock infrastructure.
products='arch-boot arch-desktop arch-filesystem arch-kernel arch-package arch-paru arch-rootfs
Documentation generated glibc grub-efi grub-host host images include kernel-export kernel-install
kernel-tests logs meta pages scripts tests third-party tools userland'
if [ "$keep" = 0 ]; then
    products="$products reliefnt config .config .config.old"
fi
printf 'clean: %s (keep config=%s)\n' "$resolved" "$keep"
for entry in $products; do
    if [ -e "$resolved/$entry" ] || [ -L "$resolved/$entry" ]; then
        rm -rf -- "$resolved/$entry"
    fi
done
printf '%s\n' 'clean: downloads, packages and signed RPR snapshots were preserved'
