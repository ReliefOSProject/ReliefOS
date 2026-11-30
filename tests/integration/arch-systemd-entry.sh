#!/bin/bash
# Start the normal system and run the test copied from the disposable disk.
set -euo pipefail
exec > /dev/console 2>&1
trap 'printf "[arch-test] failed line=%s status=%s\n" "$LINENO" "$?"' ERR

if [[ ${1-} != copied ]]; then
    systemctl start graphical.target
    systemctl is-active graphical.target
    mkdir -p /run/arch-fixture
    cp -a /run/archcheck/. /run/arch-fixture/
    exec bash /run/arch-fixture/entry.sh copied
fi

# The running script now lives on tmpfs, allowing the VirtIO module to unload.
umount /run/archcheck
action=
for argument in $(</proc/cmdline); do
    case $argument in
        reliefos.test=*) action=${argument#reliefos.test=} ;;
    esac
done
case $action in
    systemd) exec bash /run/arch-fixture/check.sh ;;
    upgrade|new|previous|unconfirmed|fallback)
        exec bash /run/arch-fixture/upgrade.sh "$action" ;;
    *) printf '[arch-test] failed unknown action=%s\n' "$action"; exit 1 ;;
esac
