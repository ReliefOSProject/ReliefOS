#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
check() {
    [[ -r /etc/reliefos/live-image ]] || return 1
    require_binaries squashfuse_ll pv tar zstd || return 1
    return 255
}

depends() {
    echo "dracut-systemd systemd-initrd"
}

installkernel() {
    hostonly='' instmods -o xhci_pci ehci_pci uhci_hcd ohci_pci ahci nvme \
        virtio_pci virtio_blk mmc_block isofs vfat exfat fuse
}

install() {
    inst_multiple bash mount umount mountpoint blkid pv tar zstd mkdir sleep cmp \
        stat timeout mktemp mkfifo rm rmdir tee lsblk dmesg grep tail uname \
        squashfuse_ll /usr/lib/libgcc_s.so.1 \
        /usr/libexec/reliefos/ventoy-media /usr/libexec/reliefos/installer-session
    inst_simple /etc/reliefos/live-image
    inst_script "$moddir/live-root" /usr/libexec/reliefos/live-root
    inst_simple "$moddir/reliefos-live-root.service" "$systemdsystemunitdir/reliefos-live-root.service"
    $SYSTEMCTL -q --root "$initdir" add-requires initrd-root-fs.target reliefos-live-root.service
}
