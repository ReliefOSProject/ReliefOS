#!/usr/bin/env bash
# Check the products from the public Arch build entry and their package consumers.
set -euo pipefail

root=$(realpath -e -- "${1:?Arch build output required}")

fail() {
  printf 'Arch package check: %s\n' "$*" >&2
  exit 1
}

require_file() {
  [[ -s $root/$1 ]] || fail "missing or empty $1"
}

require_file generated/system/rntImage
require_file generated/system/kernel.debug
require_file kernel-install/install.bundle.json
# arch-build validates the archive and its consumer before publishing it here.
shopt -s nullglob
for package in paru reliefos-filesystem reliefos-st reliefos-desktop xf86-video-fbdev xf86-input-evdev xf86-input-libinput; do
  archives=("$root"/packages/arch/"$package"-*.pkg.tar.zst)
  [[ ${#archives[@]} == 1 ]] || fail "expected one $package archive, found ${#archives[@]}"
  [[ -s ${archives[0]} ]] || fail "empty $package archive"
done
require_file packages/arch/libreliefos-current
runtime_package=$(<"$root"/packages/arch/libreliefos-current)
[[ $runtime_package =~ ^libreliefos-[0-9][A-Za-z0-9._+]*-1\.[1-9][0-9]*-x86_64\.pkg\.tar\.zst$ ]] ||
  fail 'invalid libreliefos-current entry'
require_file "packages/arch/$runtime_package"
require_file packages/arch/reliefos-boot-current
boot_package=$(<"$root"/packages/arch/reliefos-boot-current)
[[ $boot_package =~ ^reliefos-boot-1\.[1-9][0-9]*-[1-9][0-9]*(\.[0-9]+)?-x86_64\.pkg\.tar\.zst$ ]] ||
  fail 'invalid reliefos-boot-current entry'
require_file "packages/arch/$boot_package"
require_file packages/arch/reliefos-kernel-current
mapfile -t kernel_packages < "$root"/packages/arch/reliefos-kernel-current
[[ ${#kernel_packages[@]} == 2 ]] || fail 'expected two reliefos-kernel-current entries'
kernel_package=${kernel_packages[0]}
kernel_update=${kernel_packages[1]}
[[ $kernel_package =~ ^reliefos-kernel-[a-z0-9._+-]+-1-1-x86_64\.pkg\.tar\.zst$ &&
   $kernel_update =~ ^reliefos-kernel-1\.[1-9][0-9]*-1-x86_64\.pkg\.tar\.zst$ ]] ||
  fail 'invalid reliefos-kernel-current entries'
require_file "packages/arch/$kernel_package"
require_file "packages/arch/$kernel_update"
recipe_id=$(sha256sum tools/build/arch-root.Dockerfile)
image=reliefos-arch-build:${recipe_id%% *}
docker run --rm --pull=never --platform=linux/amd64 --read-only --network none \
  --cap-drop=ALL --security-opt=no-new-privileges \
  --tmpfs /tmp:rw,exec,nosuid,nodev,mode=1777 \
  --mount "type=bind,src=$root/arch-kernel/stage,dst=/stage,readonly" \
  --mount "type=bind,src=$root/packages/arch/$kernel_package,dst=/package.pkg.tar.zst,readonly" \
  --mount "type=bind,src=$root/packages/arch/$kernel_update,dst=/update.pkg.tar.zst,readonly" \
  --mount "type=bind,src=$PWD/tests/integration/arch-kernel-package.sh,dst=/check.sh,readonly" \
  "$image" bash /check.sh /stage /package.pkg.tar.zst /update.pkg.tar.zst
docker run --rm --pull=never --platform=linux/amd64 --read-only --network none \
  --cap-drop=ALL --cap-add=SYS_CHROOT --cap-add=CHOWN --cap-add=FOWNER --cap-add=DAC_OVERRIDE \
  --security-opt=no-new-privileges --tmpfs /tmp:rw,exec,nosuid,nodev,mode=1777 \
  --mount "type=bind,src=$root/packages/arch/$boot_package,dst=/package.pkg.tar.zst,readonly" \
  --mount "type=bind,src=$PWD/tests/integration/arch-boot-hook.sh,dst=/check.sh,readonly" \
  "$image" bash /check.sh /package.pkg.tar.zst
