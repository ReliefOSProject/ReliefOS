#!/bin/bash
# Preserve Arch package metadata while assembling a BIOS/UEFI disk offline.
set -euo pipefail
source_root=$1
output=$2
uid=$3
gid=$4
export LC_ALL=C TZ=UTC
epoch=${SOURCE_DATE_EPOCH:?missing reproducible build epoch}
fail() { printf 'arch-image: %s\n' "$*" >&2; exit 1; }
artifacts=$output/images
[[ ! -L $artifacts ]] || fail 'refusing a symlinked image directory'
mkdir -p -- "$artifacts"
chown -- "$uid:$gid" "$artifacts"
work=$(mktemp -d "$artifacts/.arch-image.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
root=$work/root
mkdir -- "$root"
tar --zstd --numeric-owner --same-owner --same-permissions --acls --xattrs --xattrs-include='*' \
    -xf /rootfs.tar.zst -C "$root"
current=$root/usr/lib/reliefos/kernel/current-release
[[ -s $current && ! -L $current ]] || fail 'rootfs has no installed kernel release'
release=$(<"$current")
[[ $release =~ ^[a-zA-Z0-9][a-zA-Z0-9._+-]*$ ]] || fail 'invalid installed kernel release'
shopt -s nullglob
bundles=("$root/.reliefos/kernel-bundles/$release/"*)
[[ ${#bundles[@]} == 1 && -d ${bundles[0]} && ! -L ${bundles[0]} ]] ||
    fail 'rootfs needs one persistent kernel bundle; rebuild with arch-rootfs'
bundle=${bundles[0]}
[[ ${bundle##*/} =~ ^[0-9a-f]{64}$ ]] || fail 'invalid persistent bundle identity'
version=usr/lib/reliefos/kernel/$release
(cd -- "$bundle" && sha256sum --strict -c "$version/SHA256SUMS") || fail 'kernel bundle verification failed'
cmp -- "$current" "$bundle/usr/lib/reliefos/kernel/current-release" || fail 'kernel release mismatch'

export RELIEFOS_KERNEL_TOOLS=$output/host/bin/reliefos-kernel-tools
export RELIEFOS_BOOT_ENV=$bundle/$version/boot.env
export GRUB_MKSTANDALONE=$output/grub-efi/bin/grub-mkstandalone
sh "$source_root/tools/build/boot-stage.sh" "$source_root" \
    "$output/grub-efi/lib/grub/x86_64-efi" "$output/grub-host/lib/grub/i386-pc" \
    "$bundle/$version/kernel.sys" "$bundle/$version/initramfs.cpio" \
    /usr/share/grub/unicode.pf2 "$source_root/system/config/display.conf" "$work/esp" "$epoch"

root_uuid=$(sh "$source_root/tools/build/image-identity.sh" root)
esp_uuid=$(sh "$source_root/tools/build/image-identity.sh" esp)
mkdir -p -- "$root/boot"
cat > "$root/etc/fstab" <<FSTAB
PARTUUID=$root_uuid / ext4 defaults 0 1
PARTUUID=$esp_uuid /boot vfat defaults,umask=0077 0 2
FSTAB
chmod 644 -- "$root/etc/fstab"
count=$(find "$root" -printf '%i\n' | sort -u | wc -l)
bytes=$(du -sb -- "$root" | cut -f1)
# Keep room for a complete following kernel transaction and package downloads.
# Round upward to a whole 32 MiB unit before converting to MiB.
# shellcheck disable=SC2017
mib=$(( (bytes + count * 8192 + 1073741824 + 33554431) / 33554432 * 32 ))
inodes=$((count * 2))
(( inodes >= 8192 )) || inodes=8192
truncate -s "${mib}M" "$work/root.ext4"
# mke2fs copies uid/gid, modes, links and xattrs directly from the private root.
# Package mtimes survive; the fake epoch affects new filesystem metadata only.
E2FSPROGS_FAKE_TIME=$epoch mke2fs -q -t ext4 -F -b 4096 -I 256 \
    -O none,filetype,extents,dir_index,metadata_csum,64bit,flex_bg,has_journal,large_file,huge_file,extra_isize \
    -m 0 -E "root_owner=0:0,hash_seed=$root_uuid" -U "$root_uuid" -N "$inodes" \
    -d "$root" "$work/root.ext4"
e2fsck -f -n "$work/root.ext4"
RELIEFOS_DISK_DIRECT_ROOT=1 sh "$source_root/tools/build/disk.sh" "$work/esp" "$work/root.ext4" \
    "$artifacts/reliefos.raw" "$artifacts/reliefos.vmdk" "$epoch" \
    "$output/grub-host/lib/grub/i386-pc" "$output/grub-host/bin/grub-mkimage" "$output/grub-host/bin/grub-bios-setup"
chown -- "$uid:$gid" "$artifacts" "$artifacts/reliefos.raw" "$artifacts/reliefos.vmdk"
printf 'arch-image: %s\n' "$artifacts/reliefos.raw" "$artifacts/reliefos.vmdk"
