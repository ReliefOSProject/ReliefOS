#!/bin/sh
# Dual El Torito live/installer ISO; upstream tools own all disk formats.
set -eu
. "$(CDPATH= cd -- "$(dirname "$0")/../../scripts" && pwd)/logging.sh"
layout=fat
if [ "${1:-}" = --cpio ]; then layout=cpio; shift; fi
[ "$#" = 10 ] || [ "$#" = 11 ] || {
    echo 'usage: iso [--cpio] SRC EFI_MODULES ESP ROOT CONFIG OUTPUT EPOCH VOLUME BIOS_MODULES GRUB_MKIMAGE [INSTALLER_PAYLOAD]' >&2
    exit 2
}
src=$1 modules=$2 esp=$3 root=$4 config=$5 output=$6 epoch=$7 volume=$8
bios=$9 mkimage=${10}
payload=${11:-}
export SOURCE_DATE_EPOCH=$epoch TZ=UTC LC_ALL=C
[ ! -L "$output" ] && { [ ! -e "$output" ] || [ -f "$output" ]; } || {
    echo "refusing unsafe ISO output: $output" >&2; exit 1;
}
mkdir -p "$(dirname "$output")"
work=$(mktemp -d "$output.work.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cp -a "$esp" "$work/tree"
mkdir -p "$work/tree/install" "$work/tree/boot/grub" "$work/efi/EFI/BOOT"
case $volume in RELIEFOSLIVE|RELIEFOSINST) ;; *) echo 'unsupported ISO identity' >&2; exit 2 ;; esac
if [ -n "$payload" ]; then
    [ "$layout" = fat ] && [ "$volume" = RELIEFOSINST ] && [ -s "$payload" ] || {
        echo 'installer payload is only valid for an installer ISO and must be non-empty' >&2
        exit 2
    }
fi
marker=reliefos-$volume.marker
sed "s/@RELIEFOS_ISO_MARKER@/$marker/g" "$src/boot/grub/installer_embedded.cfg" > "$work/embedded.cfg"
"${GRUB_MKSTANDALONE:-grub-mkstandalone}" -d "$modules" -O x86_64-efi -o "$work/efi/EFI/BOOT/BOOTX64.EFI" \
 --modules='part_gpt part_msdos ext2 chain ntfs linux gzio reboot search_fs_uuid search_label fat iso9660 multiboot2 normal cmp search search_fs_file configfile echo serial terminal video video_bochs video_cirrus efi_gop all_video font gfxterm gfxmenu' \
 "boot/grub/grub.cfg=$work/embedded.cfg"
"$mkimage" -O i386-pc-eltorito -d "$bios" -p /grub \
    -c "$work/embedded.cfg" -o "$work/tree/boot/grub/bios.img" \
    $(cat "$src/boot/grub/bios-modules.list")
cp "$work/efi/EFI/BOOT/BOOTX64.EFI" "$work/tree/EFI/BOOT/BOOTX64.EFI"
if [ "$layout" = cpio ]; then
    ln "$root" "$work/tree/install/initramfs.cpio" || cp "$root" "$work/tree/install/initramfs.cpio"
else
    cp "$root" "$work/tree/install/root.fat"
fi
if [ -n "$payload" ]; then cp "$payload" "$work/tree/install/payload.squashfs"; fi
cp "$config" "$work/tree/grub/grub.cfg"
printf 'ReliefOS %s volume\n' "$volume" > "$work/tree/$marker"
find "$work/efi" "$work/tree" -exec touch -h -d "@$epoch" {} +
size=$(( ($(stat -c %s "$work/efi/EFI/BOOT/BOOTX64.EFI") + 1048575) / 1048576 + 8 ))
[ "$size" -ge 16 ] || size=16
truncate -s "${size}M" "$work/tree/boot/efiboot.img"
mkfs.fat --invariant -F 16 -n RELIEFOS "$work/tree/boot/efiboot.img"
mcopy -s -m -i "$work/tree/boot/efiboot.img" "$work/efi/EFI" ::/
touch -d "@$epoch" "$work/tree/boot/efiboot.img"
reliefos_log ISO "$output"
sh "$src/tools/build/run-logged.sh" --tag XORRISO "${output%.iso}.xorriso.log" \
 xorriso -as mkisofs -iso-level 3 -R -J -V "$volume" \
 -uid 0 -gid 0 --set_all_file_dates "$(date -u -d "@$epoch" +%Y%m%d%H%M%S)00" \
 --modification-date="$(date -u -d "@$epoch" +%Y%m%d%H%M%S)00" \
 -b boot/grub/bios.img -c boot/grub/boot.cat -no-emul-boot -boot-load-size 4 \
 -boot-info-table --grub2-boot-info -eltorito-alt-boot \
 -e boot/efiboot.img -no-emul-boot -o "$work/output.iso" "$work/tree"
mv "$work/output.iso" "$output"
