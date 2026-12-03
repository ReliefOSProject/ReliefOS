#!/bin/bash
# Exercise the signed package transaction and retained boots in a private guest.
set -euo pipefail
export LC_ALL=C
exec > /dev/console 2>&1
action=$1
trap 'printf "[arch-upgrade] failed action=%s line=%s status=%s\n" "$action" "$LINENO" "$?"' ERR
# shellcheck source=/dev/null
source /run/arch-fixture/config.sh
: "${old_release:?}" "${new_release:?}" "${fingerprint:?}" "${repo_url:?}"

[[ $(readlink /proc/1/exe) == /usr/lib/systemd/systemd ]]
[[ $(findmnt -n -o FSTYPE --mountpoint /) == ext4 ]]
[[ $(findmnt -n -o FSTYPE --mountpoint /boot) == vfat ]]
systemctl is-active multi-user.target systemd-udevd.service systemd-networkd.service

check_installed_releases() {
    local release abi
    for release in "$old_release" "$new_release"; do
        abi=$(<"/usr/lib/modules/$release/module.abi")
        pacman -Q "reliefos-kernel-${release,,}-$abi"
        [[ $(pacman -Qoq "/usr/lib/modules/$release/kernel.sys") == "reliefos-kernel-${release,,}-$abi" ]]
    done
    [[ $(</usr/lib/reliefos/kernel/current-release) == "$new_release" ]]
}

case $action in
    upgrade)
        bash /run/arch-fixture/check.sh
        [[ $(uname -r) == "$old_release" ]]
        bash /run/arch-fixture/trust.sh /run/arch-fixture/public.gpg "$fingerprint" /run/upgrade-gnupg
        # Pacman hooks start their own queries using the system keyring.
        pacman-key --gpgdir /run/upgrade-gnupg --export "$fingerprint" > /run/upgrade-key.gpg
        pacman-key --add /run/upgrade-key.gpg
        pacman-key --lsign-key "$fingerprint"
        cat > /run/upgrade-pacman.conf <<CONF
[options]
Architecture = x86_64
SigLevel = Required TrustedOnly
LocalFileSigLevel = Required TrustedOnly
CheckSpace

[rpr]
Server = $repo_url
SigLevel = Required TrustedOnly
CONF
        # Capture the active command throughout a slow guest transaction.
        (
            while sleep 60; do
                printf '[arch-upgrade] transaction process snapshot\n'
                ps -eo pid,ppid,stat,wchan,comm,args || :
            done
        ) &
        diagnostic_pid=$!
        # The install can already have an rpr.db from a different URL.
        # Fetch this disposable repository's database and signature together.
        pacman --config /run/upgrade-pacman.conf \
            --noconfirm -Syyu 2>&1 | tee /run/upgrade-transaction.log
        kill "$diagnostic_pid" 2>/dev/null || :
        wait "$diagnostic_pid" 2>/dev/null || :
        ! grep -q '^error:' /run/upgrade-transaction.log
        [[ $(uname -r) == "$old_release" ]]
        check_installed_releases
        reliefos-boot-update --status / | tee /run/upgrade-status
        grep -Fxq state=complete /run/upgrade-status
        grep -Fxq "release=$new_release" /run/upgrade-status
        reliefos-kernel-bundle --prune-status / /boot | tee /run/upgrade-identities
        grep -Fxq "confirmed_release=$old_release" /run/upgrade-identities
        grep -Fxq "installed_release=$new_release" /run/upgrade-identities
        ;;
    new)
        [[ $(uname -r) == "$new_release" ]]
        bash /run/arch-fixture/check.sh
        check_installed_releases
        module=/usr/lib/modules/$new_release/kernel/drivers/storage/virtio_blk/virtio_blk.ko
        [[ -f $module ]]
        modinfo "$module"
        modprobe -r virtio_blk
        ! grep -q '^virtio_blk ' /proc/modules
        [[ ! -e /dev/vda ]]
        modprobe virtio_blk
        grep '^virtio_blk ' /proc/modules
        [[ -b /dev/vda ]]
        mkdir -p /run/modulecheck
        mount -t vfat -o ro /dev/vda /run/modulecheck
        cmp /run/arch-fixture/config.sh /run/modulecheck/config.sh
        umount /run/modulecheck
        printf '[arch-upgrade] module unload/load and block I/O passed\n'
        ;;
    previous|fallback)
        [[ $(uname -r) == "$old_release" ]]
        check_installed_releases
        reliefos-kernel-bundle --prune-status / /boot | tee /run/upgrade-identities
        grep -Fxq "running_release=$old_release" /run/upgrade-identities
        if [[ $action == fallback ]]; then
            grep -Fxq "confirmed_release=$old_release" /run/upgrade-identities
        else
            grep -Fxq "confirmed_release=$new_release" /run/upgrade-identities
        fi
        ;;
    unconfirmed)
        [[ $(uname -r) == "$new_release" ]]
        [[ $(systemctl show reliefos-boot-confirm.service -p LoadState --value) == masked ]]
        check_installed_releases
        reliefos-kernel-bundle --prune-status / /boot | tee /run/upgrade-identities
        grep -Fxq "confirmed_release=$old_release" /run/upgrade-identities
        for health in /boot/reliefos/state/kernel-?.health; do
            if grep -aFxq reliefos_boot_confirmed=0 "$health"; then
                grep -aFxq reliefos_boot_remaining=0 "$health"
                consumed=1
            fi
        done
        [[ ${consumed-0} == 1 ]]
        ;;
    *) printf 'unknown upgrade phase %s\n' "$action" >&2; exit 2 ;;
esac
sync
printf '[arch-upgrade] action=%s complete failures=0 release=%s\n' "$action" "$(uname -r)"
