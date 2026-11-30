#!/bin/bash
# Run inside the disposable disk guest after dracut has switched to ext4.
set -euo pipefail
export LC_ALL=C
exec > /dev/console 2>&1
trap 'printf "[arch-systemd] failed line=%s status=%s\n" "$LINENO" "$?"' ERR

[[ $(readlink /proc/1/exe) == /usr/lib/systemd/systemd ]]
[[ $(findmnt -n -o FSTYPE --mountpoint /) == ext4 ]]
[[ $(findmnt -n -o FSTYPE --mountpoint /boot) == vfat ]]
[[ -d /run/initramfs && ! -e /etc/initrd-release ]]
printf '[arch-systemd] real root=%s boot=%s release=%s\n' \
    "$(findmnt -n -o SOURCE --mountpoint /)" "$(findmnt -n -o SOURCE --mountpoint /boot)" "$(uname -r)"

systemctl is-active multi-user.target systemd-journald.service systemd-udevd.service \
    systemd-logind.service systemd-networkd.service systemd-resolved.service dbus.service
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
