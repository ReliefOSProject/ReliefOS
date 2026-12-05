#!/bin/sh
# Assemble shared boot files, the EFI application and the BIOS module inputs.
set -eu
[ "$#" = 9 ] || { echo 'usage: boot-stage SRC EFI_MODULES BIOS_MODULES KERNEL INITRAMFS FONT DISPLAY STAGE EPOCH' >&2; exit 2; }
src=$1 modules=$2 bios=$3 kernel=$4 initramfs=$5 font=$6 display=$7 stage=$8 epoch=$9
export SOURCE_DATE_EPOCH=$epoch TZ=UTC LC_ALL=C
for name in $(cat "$src/boot/grub/bios-modules.list"); do
    [ -s "$bios/$name.mod" ] || { echo "missing required GRUB BIOS input: $name.mod" >&2; exit 1; }
done
for name in boot.img diskboot.img cdboot.img kernel.img moddep.lst; do
    [ -s "$bios/$name" ] || { echo "missing required GRUB BIOS input: $name" >&2; exit 1; }
done
mkdir -p "$(dirname "$stage")"
work=$(mktemp -d "$stage.new.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
mkdir -p "$work/EFI/BOOT" "$work/grub/fonts" "$work/grub/theme" \
    "$work/reliefos/config" "$work/grub/i386-pc"
"${GRUB_MKSTANDALONE:-grub-mkstandalone}" -d "$modules" -O x86_64-efi -o "$work/EFI/BOOT/BOOTX64.EFI" \
 --modules='part_gpt part_msdos ext2 chain ntfs linux gzio reboot search_fs_uuid search_label fat iso9660 multiboot2 normal cmp search search_fs_file regexp configfile echo serial terminal video video_bochs video_cirrus efi_gop all_video font gfxterm gfxmenu png hashsum gcry_sha256 crypto loadenv test' \
 "boot/grub/grub.cfg=$src/boot/grub/embedded.cfg"
printf 'set prefix=($root)/grub\nconfigfile $prefix/grub.cfg\n' > "$work/EFI/BOOT/grub.cfg"
: "${RELIEFOS_KERNEL_TOOLS:?set RELIEFOS_KERNEL_TOOLS to the native Kbuild host tool}"
: "${RELIEFOS_BOOT_ENV:?set RELIEFOS_BOOT_ENV to the verified boot pair manifest}"
"$RELIEFOS_KERNEL_TOOLS" boot-payload "$RELIEFOS_BOOT_ENV" "$kernel" "$initramfs" "$work"
cp "$font" "$work/grub/fonts/unicode.pf2"
cp "$display" "$work/reliefos/config/display.conf"
cp "$src/boot/grub/grub.cfg" "$work/grub/grub.cfg"
cp "$src/boot/grub/kernel-slots.cfg" "$work/grub/kernel-slots.cfg"
cp "$src/boot/grub/other-systems.cfg" "$work/grub/other-systems.cfg"
cp "$src/boot/grub/theme/theme.txt" "$work/grub/theme/theme.txt"
cp "$src/boot/grub/theme/background.png" "$work/grub/theme/background.png"
cp -a "$bios/." "$work/grub/i386-pc/"
find "$work" -exec touch -h -d "@$epoch" {} +
# The private stage is owned by this rule; a previous stage is retained until
# the complete replacement is available.
if [ -d "$stage.previous" ] && [ ! -e "$stage" ]; then mv "$stage.previous" "$stage"; fi
rm -rf "$stage.previous"
if [ -e "$stage" ]; then mv "$stage" "$stage.previous"; fi
mv "$work" "$stage"
rm -rf "$stage.previous"
