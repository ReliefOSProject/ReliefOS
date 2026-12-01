#!/bin/bash
# Run inside the disposable guest once its real ext4 root is active.
set -euo pipefail
export LC_ALL=C
exec > /dev/console 2>&1
report_failure() {
    local line=$1 status=$2 logfile
    trap - ERR
    printf '[arch-systemd] collecting diagnostics line=%s status=%s\n' "$line" "$status"
    systemctl --no-pager --full status xdm.service || true
    journalctl -b -u xdm.service --no-pager -n 40 || true
    for logfile in /var/log/reliefos-xdm/xdm.log /var/log/Xorg.0.log; do
        if [[ -r $logfile ]]; then
            printf '[arch-systemd] diagnostic %s\n' "$logfile"
            tail -120 "$logfile"
        fi
    done
    printf '[arch-systemd] failed line=%s status=%s\n' "$line" "$status"
    exit "$status"
}
trap 'report_failure "$LINENO" "$?"' ERR

[[ $(readlink /proc/1/exe) == /usr/lib/systemd/systemd ]]
[[ $(findmnt -n -o FSTYPE --mountpoint /) == ext4 ]]
[[ $(findmnt -n -o FSTYPE --mountpoint /boot) == vfat ]]
[[ ! -e /etc/initrd-release ]]
case " $(</proc/cmdline) " in
    *' reliefos.direct_root=1 '*) ;;
    *) [[ -d /run/initramfs ]] ;;
esac
printf '[arch-systemd] real root=%s boot=%s release=%s\n' \
    "$(findmnt -n -o SOURCE --mountpoint /)" "$(findmnt -n -o SOURCE --mountpoint /boot)" "$(uname -r)"

systemctl is-active multi-user.target systemd-journald.service systemd-udevd.service \
    systemd-logind.service systemd-networkd.service systemd-resolved.service dbus.service
if [[ -e /etc/systemd/system/display-manager.service ]]; then
    systemctl is-active xdm.service
    [[ -S /tmp/.X11-unix/X0 ]]
fi
[[ $(systemctl show reliefos-boot-confirm.service -p Result --value) == success ]]
[[ $(systemctl show reliefos-boot-confirm.service -p ExecMainStatus --value) == 0 ]]
[[ $(systemctl show reliefos-boot-confirm.service -p ExecMainStartTimestampMonotonic --value) != 0 ]]
status=$(reliefos-kernel-bundle --prune-status / /boot)
printf '%s\n' "$status"
grep -Fxq "running_release=$(uname -r)" <<< "$status"
grep -Fxq "confirmed_release=$(uname -r)" <<< "$status"
pacman -Q glibc pacman systemd dracut reliefos-kernel reliefos-boot paru
[[ $(readlink /bin) == usr/bin && $(readlink /lib) == usr/lib ]]
getconf GNU_LIBC_VERSION
printf '[arch-systemd] report complete failures=0\n'
