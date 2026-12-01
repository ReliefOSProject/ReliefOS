#!/bin/bash
# Shared by the offline Arch rootfs assembler and the online installer.

# Acknowledge only the work completed by this fresh root's offline package
# transaction. Otherwise leave the normal first-boot conditions in place.
reliefos_mark_systemd_updated() {
    local root=$1 alpm_log=$2 transaction_log=$3 hook path local_hwdb
    [[ -s $alpm_log && -s $transaction_log ]] || return 0
    if grep -Eq '^error:' "$transaction_log"; then return 0; fi
    for hook in 11-glibc-ldconfig.hook 20-systemd-sysusers.hook \
        25-systemd-catalog.hook 25-systemd-hwdb.hook; do
        grep -Fq "[ALPM] running '$hook'" "$alpm_log" || return 0
    done
    for path in etc/ld.so.cache etc/passwd etc/group usr/lib/udev/hwdb.bin \
        var/lib/systemd/catalog/database; do
        [[ -s $root/$path ]] || return 0
    done
    [[ ! -e $root/etc/udev/hwdb.bin && ! -L $root/etc/udev/hwdb.bin ]] || return 0
    if [[ -d $root/etc/udev/hwdb.d ]]; then
        local_hwdb=$(find "$root/etc/udev/hwdb.d/." -mindepth 1 -maxdepth 1 -print -quit) || return 0
        [[ -z $local_hwdb ]] || return 0
    fi

    # Use systemd's own stamp format and /usr's mtime; pacman can still
    # re-arm ConditionNeedsUpdate on a later package update.
    chroot "$root" /usr/lib/systemd/systemd-update-done || return
    [[ -s $root/etc/.updated && -s $root/var/.updated ]] || return 1
    printf '[arch-systemd] offline package caches are current\n'
}
