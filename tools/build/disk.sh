#!/bin/sh
# Rootless GPT/FAT/ext4 disk composition through upstream format tools.
set -eu
[ "$#" = 8 ] || { echo 'usage: disk ESP ROOT_EXT4 OUTPUT_RAW OUTPUT_VMDK EPOCH BIOS_MODULES GRUB_MKIMAGE GRUB_BIOS_SETUP' >&2; exit 2; }
esp=$1 root=$2 raw=$3 vmdk=$4 epoch=$5
bios=$6 mkimage=$7 setup=$8
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
export SOURCE_DATE_EPOCH=$epoch TZ=UTC LC_ALL=C
root_uuid=$(sh "$src/tools/build/image-identity.sh" root)
esp_uuid=$(sh "$src/tools/build/image-identity.sh" esp)
bios_uuid=$(sh "$src/tools/build/image-identity.sh" bios)
disk_uuid=$(sh "$src/tools/build/image-identity.sh" disk)
[ "$raw" != "$vmdk" ] || { echo 'raw and VMDK outputs must differ' >&2; exit 2; }
[ ! "$raw" -ef "$vmdk" ] || { echo 'raw and VMDK outputs alias one file' >&2; exit 2; }
[ -f "$root" ] && [ -s "$root" ] || { echo 'root input must be a nonempty regular image' >&2; exit 1; }
root_bytes=$(stat -c %s "$root")
[ "$((root_bytes % 512))" = 0 ] || { echo 'root image must contain whole sectors' >&2; exit 1; }
for output in "$raw" "$vmdk"; do
    [ ! "$root" -ef "$output" ] || { echo 'output aliases the root input' >&2; exit 1; }
    [ ! -L "$output" ] && { [ ! -e "$output" ] || [ -f "$output" ]; } || {
        echo "refusing unsafe image output: $output" >&2; exit 1;
    }
done
for name in boot.img diskboot.img kernel.img lzma_decompress.img moddep.lst; do
    [ -s "$bios/$name" ] || { echo "missing BIOS input: $name" >&2; exit 1; }
done
[ -x "$mkimage" ] && [ -x "$setup" ] || { echo 'missing locked BIOS tools' >&2; exit 1; }
mkdir -p "$(dirname "$raw")" "$(dirname "$vmdk")"
[ "$(stat -c %d "$(dirname "$raw")")" = "$(stat -c %d "$(dirname "$vmdk")")" ] || {
    echo 'image pair publication requires one filesystem' >&2; exit 1;
}
work=$(mktemp -d "$raw.work.XXXXXX")
raw_saved=0 vmdk_saved=0 raw_published=0 vmdk_published=0 committed=0
cleanup() {
    result=$?
    trap - EXIT HUP INT TERM
    if [ "$committed" = 0 ]; then
        if [ "$raw_published" = 1 ]; then
            if [ "$raw_saved" = 1 ]; then mv -f "$work/old.raw" "$raw" || echo 'failed to restore previous raw image' >&2
            else rm -f "$raw"; fi
        fi
        if [ "$vmdk_published" = 1 ]; then
            if [ "$vmdk_saved" = 1 ]; then mv -f "$work/old.vmdk" "$vmdk" || echo 'failed to restore previous VMDK' >&2
            else rm -f "$vmdk"; fi
        fi
    fi
    rm -rf "$work"
    exit "$result"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
cp -a "$esp" "$work/esp"
mkdir -p "$work/esp/reliefos/config"
printf 'set reliefos_root=PARTUUID=%s\n' "$root_uuid" > "$work/esp/reliefos/config/root.cfg"
if [ "${RELIEFOS_DISK_DIRECT_ROOT:-0}" = 1 ]; then
    printf 'set reliefos_direct_root=1\n' >> "$work/esp/reliefos/config/root.cfg"
fi
printf 'version=1\nbios=1\nuefi=1\n' > "$work/esp/reliefos/config/bootloaders.conf"
marker=reliefos/config/esp-$esp_uuid.marker
printf 'ReliefOS ESP identity\n' > "$work/esp/$marker"
cat > "$work/bios.cfg" <<CONFIG
# GRUB executes embedded config with its simple rescue parser.
set root=
search --no-floppy --file /$marker --set=root
set prefix=(\$root)/grub
configfile (\$root)/grub/grub.cfg
CONFIG
find "$work/esp" -exec touch -h -d "@$epoch" {} +
esp_bytes=$(du -sb "$work/esp" | cut -f1)
esp_entries=$(find "$work/esp" -print | wc -l)
# Reserve the pre-transaction minimum for a further kernel update, plus FAT
# tables, cluster rounding and GRUB's generated core image. Keep a 512 MiB
# minimum so the initial installation can retain an older boot generation.
esp_mib=$(( (esp_bytes + esp_bytes / 50 + esp_entries * 2048 + 167772160 + 33554431) / 33554432 * 32 ))
[ "$esp_mib" -ge 512 ] || esp_mib=512
root_sectors=$((root_bytes / 512))
esp_sectors=$((esp_mib * 2048))
root_start=$((4096 + esp_sectors))
total_sectors=$((root_start + root_sectors + 2048))
minimum=${IMAGE_MIN_MIB:-0}
case $minimum in ''|*[!0-9]*) echo 'IMAGE_MIN_MIB must be an integer' >&2; exit 2;; esac
if [ "$((minimum * 2048))" -gt "$total_sectors" ]; then total_sectors=$((minimum * 2048)); fi
truncate -s "$((total_sectors * 512))" "$work/disk.raw"
sfdisk "$work/disk.raw" <<TABLE
label: gpt
label-id: $disk_uuid
unit: sectors

start=2048,size=2048,type=21686148-6449-6E6F-744E-656564454649,uuid=$bios_uuid,name=RELIEFOS_BIOS
start=4096,size=$esp_sectors,type=U,uuid=$esp_uuid,name=RELIEFOS_ESP
start=$root_start,size=$root_sectors,type=L,uuid=$root_uuid,name=RELIEFOS_ROOT
TABLE
truncate -s "${esp_mib}M" "$work/esp.fat"
mkfs.fat --invariant -F 32 -s 2 -n RELIEFOS "$work/esp.fat"
for entry in "$work/esp"/*; do mcopy -s -m -i "$work/esp.fat" "$entry" ::/; done
# These partition ranges in the new disk are still zero, so skip zero blocks.
dd if="$work/esp.fat" of="$work/disk.raw" bs=1M seek=$((4096 * 512)) oflag=seek_bytes \
    conv=sparse,notrunc status=none
dd if="$root" of="$work/disk.raw" bs=1M seek=$((root_start * 512)) oflag=seek_bytes \
    conv=sparse,notrunc status=none
cp "$bios/boot.img" "$work/boot.img"
"$mkimage" -d "$bios" -O i386-pc -p /grub -c "$work/bios.cfg" \
    -o "$work/core.img" $(cat "$src/boot/grub/bios-modules.list")
printf '(hd0) %s\n' "$work/disk.raw" > "$work/device.map"
"$setup" -s --root-device=hd0,gpt2 -d "$work" -m "$work/device.map" "$work/disk.raw"
# Keep GRUB's generated core input beside its mode record, as grub-install
# does. The executable raw copy also carries embedding and RS metadata.
touch -d "@$epoch" "$work/core.img"
mcopy -o -m -i "$work/esp.fat" "$work/core.img" ::/grub/i386-pc/core.img
esp_free=$(mdir -i "$work/esp.fat" :: | awk '/bytes free/ {gsub(/[^0-9]/, ""); print}')
case $esp_free in ''|*[!0-9]*) echo 'cannot determine ESP free space' >&2; exit 1;; esac
[ "$esp_free" -ge 134217728 ] || { echo 'ESP does not have the kernel upgrade reserve' >&2; exit 1; }
# Overwrite the original FAT contents, including blocks that became zero.
dd if="$work/esp.fat" of="$work/disk.raw" bs=1M seek=$((4096 * 512)) oflag=seek_bytes \
    conv=notrunc status=none
sfdisk --verify "$work/disk.raw"
qemu-img convert -f raw -O vmdk "$work/disk.raw" "$work/disk.vmdk"
qemu-img check -f vmdk "$work/disk.vmdk"
# Two POSIX renames cannot be power-failure atomic. Retain old inodes so
# ordinary publication errors/signals restore the prior complete pair.
if [ -e "$raw" ]; then ln "$raw" "$work/old.raw"; raw_saved=1; fi
if [ -e "$vmdk" ]; then ln "$vmdk" "$work/old.vmdk"; vmdk_saved=1; fi
raw_published=1
mv "$work/disk.raw" "$raw"
vmdk_published=1
mv "$work/disk.vmdk" "$vmdk"
committed=1
