#!/bin/bash
# Stage a small, dependency-complete initramfs using the guest's dracut tools.
set -euo pipefail
source_root=$1 root=$2 early=$3
stage=/run/reliefos-live-initramfs
mkdir -p "$root$stage"/{usr/bin,usr/lib,etc/reliefos,dev,proc,sys,run,sysroot}
for entry in bin:usr/bin sbin:usr/bin lib:usr/lib lib64:usr/lib usr/sbin:bin usr/lib64:lib; do
    ln -s "${entry#*:}" "$root$stage/${entry%:*}"
done
chroot "$root" /usr/lib/dracut/dracut-install -D "$stage" -l -a \
    /usr/bin/bash /usr/bin/mount /usr/bin/umount /usr/bin/mountpoint /usr/bin/blkid \
    /usr/bin/tar /usr/bin/zstd /usr/bin/mkdir /usr/bin/install /usr/bin/sleep /usr/bin/timeout /usr/bin/cmp \
    /usr/bin/pv /usr/bin/stat /usr/bin/mkfifo /usr/bin/mktemp /usr/bin/rm /usr/bin/rmdir \
    /usr/bin/tee /usr/bin/lsblk /usr/bin/dmesg /usr/bin/grep /usr/bin/tail \
    /usr/bin/uname /usr/bin/switch_root /usr/bin/squashfuse_ll /usr/lib/libgcc_s.so.1 \
    /usr/libexec/reliefos/ventoy-media /usr/bin/modprobe
# Preserve modular storage/FUSE configurations without copying kernel binaries
# or debug symbols. Built-in device drivers also run before early userspace,
# so they need the same firmware as the installed system's dracut archive.
release=$(< "$root/usr/lib/reliefos/kernel/current-release")
modules=$root/usr/lib/modules/$release
install_optional_items=
# shellcheck source=/dev/null
source "$root/usr/lib/dracut/dracut.conf.d/40-reliefos-early-firmware.conf"
read -r -a firmware_files <<< "$install_optional_items"
chroot "$root" /usr/lib/dracut/dracut-install -D "$stage" -l -a -o "${firmware_files[@]}"
if grep -Fxq CONFIG_IWL9000=y "$modules/config"; then
    firmware=$root$stage/usr/lib/firmware/iwlwifi-9000-pu-b0-jf-b0-46.ucode
    [[ -s $firmware || -s $firmware.zst ]] || {
        printf 'arch-live-initramfs: missing early Intel AC 9462 firmware\n' >&2
        exit 1
    }
fi
while IFS= read -r -d '' file; do
    relative=${file#"$root/"}
    install -Dm644 "$file" "$root$stage/$relative"
done < <(find "$modules" -type f \( \
    -name '*.ko' -o -name '*.ko.zst' -o -name '*.ko.xz' -o -name '*.ko.gz' -o \
    -name 'modules.*' \) -print0)
# Use the packaged initrd helper for the theme, renderers, fonts and libraries.
# Keep upstream keyboard-data selection, including XKB data for current Plymouth.
# The early framebuffer uses VT input. Systemd units stay in the live root.
chroot "$root" /usr/bin/env \
    PLYMOUTH_THEME_NAME=reliefos PLYMOUTH_POLICYDIR=/usr/share/reliefos/plymouth \
    SYSTEMD_UNIT_DIR=/dev/null /usr/lib/plymouth/plymouth-populate-initrd \
    --targetdir "$stage"
# This daemon starts only with /dev/fb0. In Plymouth's non-udev mode a
# failed DRM probe otherwise leaves its device path set for the fbdev plugin.
rm -f -- "$root$stage/usr/lib/plymouth/renderers/drm.so"
mv -- "$root$stage/usr/share/reliefos/plymouth/plymouthd.defaults" \
    "$root$stage/usr/share/plymouth/plymouthd.defaults"
# Resolve installed symlinks against the archive, including the selected font.
# shellcheck disable=SC2016
chroot "$root$stage" /usr/bin/bash -c '
    for file do
        [[ -s $file ]] || {
            printf "arch-live-initramfs: missing early Plymouth file %s\n" "$file" >&2
            exit 1
        }
    done
' bash /usr/bin/{plymouth,plymouthd} /usr/lib/plymouth/{script,label-freetype,renderers/frame-buffer}.so \
    /usr/share/fonts/Plymouth-monospace.ttf /usr/share/plymouth/themes/reliefos/{reliefos.script,logo.png,progress.png} \
    /usr/share/X11/xkb/rules/evdev /usr/share/X11/xkb/symbols/us
install -m755 "$source_root/system/installer/live-init" "$root$stage/init"
install -Dm755 "$source_root/system/installer/installer-session" \
    "$root$stage/usr/libexec/reliefos/installer-session"
install -m644 "$root/etc/reliefos/live-image" "$root$stage/etc/reliefos/live-image"
# Identify the early root using the standard initrd contract. Plymouth uses
# this to preserve its daemon across systemd's root-filesystem transition.
install -m644 "$root/etc/os-release" "$root$stage/etc/initrd-release"
ln -s initrd-release "$root$stage/etc/os-release"
printf 'root:x:0:0:root:/root:/bin/bash\n' > "$root$stage/etc/passwd"
printf 'root:x:0:\n' > "$root$stage/etc/group"
ln -s /proc/mounts "$root$stage/etc/mtab"
mv -- "$root$stage" "$early"
