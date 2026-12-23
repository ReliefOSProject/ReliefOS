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
    /usr/bin/tar /usr/bin/zstd /usr/bin/mkdir /usr/bin/sleep /usr/bin/cmp \
    /usr/bin/tee /usr/bin/lsblk /usr/bin/dmesg /usr/bin/grep /usr/bin/tail \
    /usr/bin/uname /usr/bin/switch_root /usr/bin/squashfuse_ll /usr/lib/libgcc_s.so.1 \
    /usr/libexec/reliefos/ventoy-media /usr/bin/modprobe
# Preserve modular storage/FUSE configurations without copying kernel binaries,
# debug symbols or firmware that is unnecessary for finding the live medium.
release=$(< "$root/usr/lib/reliefos/kernel/current-release")
modules=$root/usr/lib/modules/$release
while IFS= read -r -d '' file; do
    relative=${file#"$root/"}
    install -Dm644 "$file" "$root$stage/$relative"
done < <(find "$modules" -type f \( \
    -name '*.ko' -o -name '*.ko.zst' -o -name '*.ko.xz' -o -name '*.ko.gz' -o \
    -name 'modules.*' \) -print0)
install -m755 "$source_root/system/installer/live-init" "$root$stage/init"
install -Dm755 "$source_root/system/installer/installer-session" \
    "$root$stage/usr/libexec/reliefos/installer-session"
install -m644 "$root/etc/reliefos/live-image" "$root$stage/etc/reliefos/live-image"
printf 'root:x:0:0:root:/root:/bin/bash\n' > "$root$stage/etc/passwd"
printf 'root:x:0:\n' > "$root$stage/etc/group"
ln -s /proc/mounts "$root$stage/etc/mtab"
mv -- "$root$stage" "$early"
